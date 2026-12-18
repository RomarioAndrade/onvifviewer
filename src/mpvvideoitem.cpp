/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mpvvideoitem.h"

#include <QMetaObject>
#include <QOpenGLContext>
#include <QCoreApplication>
#include <QGuiApplication>
#include <QOpenGLFramebufferObject>
#include <QPointer>
#include <QQuickWindow>

#include <cmath>
#include <iterator>

#include <mpv/client.h>
#include <mpv/render_gl.h>

#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#include <qguiapplication_platform.h>
#endif

namespace {

void* getProcAddress(void*, const char* name)
{
    QOpenGLContext* context = QOpenGLContext::currentContext();
    return context
        ? reinterpret_cast<void*>(context->getProcAddress(QByteArray(name)))
        : nullptr;
}

class MpvRenderer final : public QQuickFramebufferObject::Renderer
{
public:
    explicit MpvRenderer(MpvVideoItem* item)
        : m_item(item),
          m_mpv(item->sharedHandle())
    {
        if (!m_mpv) {
            return;
        }
        mpv_opengl_init_params glInit {
            getProcAddress,
            nullptr
        };
        mpv_render_param params[] {
            { MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL) },
            { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit },
            { MPV_RENDER_PARAM_INVALID, nullptr },
            { MPV_RENDER_PARAM_INVALID, nullptr }
        };
        // Without the native display mpv cannot share VAAPI surfaces with
        // Qt's GL context and falls back to "vaapi-copy", which reads every
        // decoded frame back into RAM and re-uploads it as a texture.
#if QT_VERSION >= QT_VERSION_CHECK(6, 5, 0)
#if QT_CONFIG(wayland)
        if (auto* wayland = qGuiApp->nativeInterface<QNativeInterface::QWaylandApplication>()) {
            params[2] = { MPV_RENDER_PARAM_WL_DISPLAY, wayland->display() };
        }
#endif
#if QT_CONFIG(xcb)
        if (params[2].type == MPV_RENDER_PARAM_INVALID) {
            if (auto* x11 = qGuiApp->nativeInterface<QNativeInterface::QX11Application>()) {
                params[2] = { MPV_RENDER_PARAM_X11_DISPLAY, x11->display() };
            }
        }
#endif
#endif
        if (mpv_render_context_create(&m_renderContext, m_mpv.get(), params) >= 0) {
            mpv_render_context_set_update_callback(
                m_renderContext,
                [](void* context) {
                    // Called on an mpv thread. The item may be gone by the time
                    // the queued call runs, so check it on the GUI thread.
                    auto* renderer = static_cast<MpvRenderer*>(context);
                    QMetaObject::invokeMethod(
                        QCoreApplication::instance(),
                        [item = renderer->m_item]() {
                            if (item) {
                                item->update();
                            }
                        },
                        Qt::QueuedConnection);
                },
                this);
        }
    }

    ~MpvRenderer() override
    {
        if (m_renderContext) {
            mpv_render_context_set_update_callback(m_renderContext, nullptr, nullptr);
            mpv_render_context_free(m_renderContext);
        }
        // Releasing m_mpv after the render context is freed: libmpv aborts if
        // the core is destroyed while a render context still exists.
    }

    QOpenGLFramebufferObject* createFramebufferObject(const QSize& size) override
    {
        QOpenGLFramebufferObjectFormat format;
        format.setAttachment(QOpenGLFramebufferObject::CombinedDepthStencil);
        return new QOpenGLFramebufferObject(size, format);
    }

    void render() override
    {
        if (!m_renderContext) {
            return;
        }
        const QSize size = framebufferObject()->size();
        mpv_opengl_fbo fbo {
            static_cast<int>(framebufferObject()->handle()),
            size.width(),
            size.height(),
            0
        };
        // QQuickFramebufferObject already presents the OpenGL framebuffer with
        // the orientation expected by QML. Asking libmpv to flip it again
        // makes Sofia/XMEye video appear upside down.
        int flipY = 0;
        mpv_render_param params[] {
            { MPV_RENDER_PARAM_OPENGL_FBO, &fbo },
            { MPV_RENDER_PARAM_FLIP_Y, &flipY },
            { MPV_RENDER_PARAM_INVALID, nullptr }
        };
        mpv_render_context_render(m_renderContext, params);
    }

private:
    QPointer<MpvVideoItem> m_item;
    std::shared_ptr<mpv_handle> m_mpv;
    mpv_render_context* m_renderContext = nullptr;
};

// Waits before each reconnection attempt after the stream was lost; the last
// one repeats for as long as the camera stays away.
constexpr int kRetryDelaysMs[] { 2000, 5000, 10000, 20000, 30000 };
// A picture that stops moving for this long counts as a lost stream, even if
// the connection itself never reports an error.
constexpr int kStallCheckMs = 5000;
constexpr int kStallLimitMs = 15000;

} // namespace

MpvVideoItem::MpvVideoItem(QQuickItem* parent)
    : QQuickFramebufferObject(parent),
      m_mpvOwner(mpv_create(), [](mpv_handle* mpv) {
          if (mpv) {
              mpv_terminate_destroy(mpv);
          }
      }),
      m_mpv(m_mpvOwner.get())
{
    // Some cameras accept the RTSP-over-HTTP or UDP setup and then never send
    // a frame (XMeye firmware has no HTTP tunnelling at all). Give the
    // requested transport this long to show a picture before retrying TCP.
    m_connectTimer.setSingleShot(true);
    m_connectTimer.setInterval(8000);
    connect(&m_connectTimer, &QTimer::timeout, this, [this]() { tryTcpFallback(); });

    m_retryTimer.setSingleShot(true);
    connect(&m_retryTimer, &QTimer::timeout, this, &MpvVideoItem::retryLoad);
    m_stallTimer.setInterval(kStallCheckMs);
    connect(&m_stallTimer, &QTimer::timeout, this, &MpvVideoItem::checkStalled);

    if (!m_mpv) {
        m_mpvOwner.reset();
        setError(QStringLiteral("Could not create the mpv player"));
        return;
    }

    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "profile", "low-latency");
    mpv_set_option_string(m_mpv, "cache", "no");
    // Audio is selected only while unmuted (see setMuted), so a muted preview
    // never opens an audio device or lets the audio clock delay the video.
    mpv_set_option_string(m_mpv, "audio", "no");
    // Fetch RTSP over TCP by default. Qt Multimedia's FFmpeg backend always
    // sets up RTP over UDP, where any packet loss corrupts the decoder's
    // reference frames and the picture smears into grey/green blocks.
    mpv_set_option_string(m_mpv, "rtsp-transport", "tcp");
    mpv_set_option_string(m_mpv, "hwdec", "auto-safe");
    mpv_set_option_string(m_mpv, "demuxer-lavf-probe-info", "nostreams");
    mpv_set_option_string(m_mpv, "demuxer-lavf-analyzeduration", "0");
    mpv_set_option_string(m_mpv, "terminal", "no");
    // Fail a dead connection in seconds rather than mpv's default minute, so
    // the error (and the snapshot fallback above it) shows up promptly.
    mpv_set_option_string(m_mpv, "network-timeout", "10");

    const int result = mpv_initialize(m_mpv);
    if (result < 0) {
        setError(QString::fromUtf8(mpv_error_string(result)));
        m_mpvOwner.reset();
        m_mpv = nullptr;
        return;
    }

    mpv_observe_property(m_mpv, 1, "core-idle", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 2, "video-params/w", MPV_FORMAT_INT64);
    // Logged so it is clear whether a stream is decoded on the GPU ("vaapi",
    // "nvdec", "d3d11va", ...) or in software ("no"), which dominates CPU use.
    mpv_observe_property(m_mpv, 3, "hwdec-current", MPV_FORMAT_STRING);
    // Observed rather than read on demand: a synchronous mpv call from the
    // GUI thread can block on the core, which itself waits for the frame to
    // be rendered, and with Qt's basic render loop that is the same thread.
    mpv_observe_property(m_mpv, 4, "playback-time", MPV_FORMAT_DOUBLE);
    mpv_observe_property(m_mpv, 5, "video-params/dw", MPV_FORMAT_INT64);
    mpv_observe_property(m_mpv, 6, "video-params/dh", MPV_FORMAT_INT64);
    mpv_set_wakeup_callback(m_mpv, &MpvVideoItem::wakeup, this);
}

MpvVideoItem::~MpvVideoItem()
{
    if (m_mpv) {
        mpv_set_wakeup_callback(m_mpv, nullptr, nullptr);
        // The renderer may outlive this item and still hold the core; stop
        // the stream now so it does not keep streaming until then.
        const char* command[] { "stop", nullptr };
        mpv_command(m_mpv, command);
    }
    // Terminates the core here, or once the renderer drops its reference.
    m_mpvOwner.reset();
}

QQuickFramebufferObject::Renderer* MpvVideoItem::createRenderer() const
{
    return new MpvRenderer(const_cast<MpvVideoItem*>(this));
}

void MpvVideoItem::setSource(const QUrl& source)
{
    if (source == m_source) {
        return;
    }
    m_source = source;
    emit sourceChanged();
    // A new source starts with a fresh back-off.
    m_retryTimer.stop();
    m_retryAttempt = 0;
    setReconnecting(false);
    if (isVisible() && !m_source.isEmpty()) {
        loadSource();
    } else if (m_source.isEmpty()) {
        stop();
    }
}

void MpvVideoItem::setMuted(bool muted)
{
    if (muted == m_muted) {
        return;
    }
    m_muted = muted;
    if (m_mpv) {
        mpv_set_property_string(m_mpv, "aid", m_muted ? "no" : "auto");
    }
    emit mutedChanged();
}

void MpvVideoItem::setRtspTransport(const QString& transport)
{
    const QString value = transport.isEmpty() ? QStringLiteral("tcp") : transport;
    if (value == m_rtspTransport) {
        return;
    }
    m_rtspTransport = value;
    emit rtspTransportChanged();
    // A running RTSP session keeps its transport, so reconnect to apply it.
    if (m_playing && isVisible() && !m_source.isEmpty()) {
        loadSource();
    }
}

void MpvVideoItem::setLive(bool live)
{
    if (live != m_live) {
        m_live = live;
        emit liveChanged();
    }
}

void MpvVideoItem::setPaused(bool paused)
{
    if (paused == m_paused) {
        return;
    }
    m_paused = paused;
    if (m_mpv) {
        int flag = paused ? 1 : 0;
        mpv_set_property_async(m_mpv, 0, "pause", MPV_FORMAT_FLAG, &flag);
    }
    // The clock stands still while paused; that is no stall.
    m_lastProgress.start();
    emit pausedChanged();
}

void MpvVideoItem::setVideoRotation(int degrees)
{
    const int normalized = ((degrees / 90) % 4 + 4) % 4 * 90;
    if (normalized == m_videoRotation) {
        return;
    }
    m_videoRotation = normalized;
    if (m_mpv) {
        int64_t value = normalized;
        mpv_set_property_async(m_mpv, 0, "video-rotate", MPV_FORMAT_INT64, &value);
    }
    emit videoTransformChanged();
}

void MpvVideoItem::setVideoZoom(double zoom)
{
    zoom = qMax(zoom, 0.01);
    if (qFuzzyCompare(zoom, m_videoZoom)) {
        return;
    }
    m_videoZoom = zoom;
    if (m_mpv) {
        // mpv's video-zoom is a power of two: 0 fits, 1 doubles.
        double value = std::log2(zoom);
        mpv_set_property_async(m_mpv, 0, "video-zoom", MPV_FORMAT_DOUBLE, &value);
    }
    emit videoTransformChanged();
}

void MpvVideoItem::setVideoPanX(double pan)
{
    if (qFuzzyCompare(pan + 1, m_videoPanX + 1)) {
        return;
    }
    m_videoPanX = pan;
    if (m_mpv) {
        mpv_set_property_async(m_mpv, 0, "video-pan-x", MPV_FORMAT_DOUBLE, &pan);
    }
    emit videoTransformChanged();
}

void MpvVideoItem::setVideoPanY(double pan)
{
    if (qFuzzyCompare(pan + 1, m_videoPanY + 1)) {
        return;
    }
    m_videoPanY = pan;
    if (m_mpv) {
        mpv_set_property_async(m_mpv, 0, "video-pan-y", MPV_FORMAT_DOUBLE, &pan);
    }
    emit videoTransformChanged();
}

void MpvVideoItem::play()
{
    if (!m_mpv || m_source.isEmpty()) {
        return;
    }
    m_wantPlaying = true;
    setPaused(false);
    if (!m_playing) {
        loadSource();
    }
}

void MpvVideoItem::stop()
{
    m_wantPlaying = false;
    m_retryTimer.stop();
    m_stallTimer.stop();
    m_retryAttempt = 0;
    setReconnecting(false);
    if (!m_mpv) {
        return;
    }
    m_connectTimer.stop();
    const char* command[] { "stop", nullptr };
    mpv_command_async(m_mpv, 0, command);
    setPlaying(false);
    setHasVideo(false);
}

void MpvVideoItem::loadSource()
{
    m_wantPlaying = true;
    m_retryTimer.stop();
    m_activeTransport = m_rtspTransport;
    m_fallbackTried = false;
    startLoad();
}

void MpvVideoItem::startLoad()
{
    if (!m_mpv) {
        return;
    }
    setError(QString());
    setHasVideo(false);
    if (m_lastPlaybackTime != -1) {
        m_lastPlaybackTime = -1;
        emit positionChanged();
    }
    mpv_set_property_string(m_mpv, "rtsp-transport", m_activeTransport.toUtf8().constData());
    const QByteArray url = m_source.toString(QUrl::FullyEncoded).toUtf8();
    const char* command[] { "loadfile", url.constData(), "replace", nullptr };
    const int result = mpv_command_async(m_mpv, 0, command);
    if (result < 0) {
        m_connectTimer.stop();
        setError(QString::fromUtf8(mpv_error_string(result)));
        return;
    }
    if (isRtspSource() && m_activeTransport != QLatin1String("tcp")) {
        m_connectTimer.start();
    } else {
        m_connectTimer.stop();
    }
}

// Retries the current RTSP source over TCP, which every ONVIF camera must
// support, once per load. Returns whether a retry was started.
bool MpvVideoItem::tryTcpFallback()
{
    m_connectTimer.stop();
    if (m_fallbackTried || m_hasVideo || !isRtspSource()
        || m_activeTransport == QLatin1String("tcp") || !isVisible()) {
        return false;
    }
    m_fallbackTried = true;
    qWarning("mpv: no picture from %s over RTSP transport \"%s\"; retrying over TCP",
             qPrintable(m_source.host()), qPrintable(m_activeTransport));
    m_activeTransport = QStringLiteral("tcp");
    startLoad();
    return true;
}

bool MpvVideoItem::isRtspSource() const
{
    return m_source.scheme().compare(QLatin1String("rtsp"), Qt::CaseInsensitive) == 0;
}

void MpvVideoItem::wakeup(void* context)
{
    auto* item = static_cast<MpvVideoItem*>(context);
    QMetaObject::invokeMethod(item, &MpvVideoItem::processMpvEvents, Qt::QueuedConnection);
}

void MpvVideoItem::processMpvEvents()
{
    if (!m_mpv) {
        return;
    }
    while (true) {
        mpv_event* event = mpv_wait_event(m_mpv, 0);
        if (event->event_id == MPV_EVENT_NONE) {
            break;
        }
        if (event->event_id == MPV_EVENT_PROPERTY_CHANGE) {
            auto* change = static_cast<mpv_event_property*>(event->data);
            if (change->data && qstrcmp(change->name, "core-idle") == 0) {
                const bool idle = *static_cast<int*>(change->data) != 0;
                setPlaying(!idle);
            } else if (change->data && qstrcmp(change->name, "playback-time") == 0) {
                const double position = *static_cast<double*>(change->data);
                if (position != m_lastPlaybackTime) {
                    m_lastPlaybackTime = position;
                    m_lastProgress.start();
                    emit positionChanged();
                }
            } else if (qstrcmp(change->name, "video-params/dw") == 0
                       || qstrcmp(change->name, "video-params/dh") == 0) {
                const int value = change->data ? int(*static_cast<int64_t*>(change->data)) : 0;
                int& target = qstrcmp(change->name, "video-params/dw") == 0 ? m_videoWidth : m_videoHeight;
                if (target != value) {
                    target = value;
                    emit videoSizeChanged();
                }
            } else if (change->data && qstrcmp(change->name, "video-params/w") == 0) {
                setHasVideo(*static_cast<qint64*>(change->data) > 0);
            } else if (change->data && qstrcmp(change->name, "hwdec-current") == 0) {
                const char* hwdec = *static_cast<char**>(change->data);
                char* codec = mpv_get_property_string(m_mpv, "video-codec");
                qInfo("mpv: %s decoding %s with hwdec \"%s\"",
                      qPrintable(m_source.host()), codec ? codec : "?", hwdec);
                mpv_free(codec);
            }
        } else if (event->event_id == MPV_EVENT_START_FILE) {
            m_currentEntryId = static_cast<mpv_event_start_file*>(event->data)->playlist_entry_id;
            // Whatever the replaced load reported no longer applies.
            setError(QString());
        } else if (event->event_id == MPV_EVENT_END_FILE) {
            auto* end = static_cast<mpv_event_end_file*>(event->data);
            // A replaced load (e.g. the abandoned attempt before a TCP retry)
            // ends after its successor started; it must not touch the state.
            if (end->playlist_entry_id != m_currentEntryId) {
                continue;
            }
            setPlaying(false);
            setHasVideo(false);
            if (end->reason == MPV_END_FILE_REASON_ERROR && tryTcpFallback()) {
                continue;
            }
            if (end->reason == MPV_END_FILE_REASON_ERROR) {
                setError(QString::fromUtf8(mpv_error_string(end->error)));
            }
            if (!m_live) {
                if (end->reason == MPV_END_FILE_REASON_EOF) {
                    m_wantPlaying = false;
                    emit endReached();
                }
                continue;
            }
            // A live camera stream has no natural end: both an error and an
            // "end of file" mean the connection went away.
            if (end->reason == MPV_END_FILE_REASON_ERROR || end->reason == MPV_END_FILE_REASON_EOF) {
                scheduleRetry();
            }
        }
    }
}

void MpvVideoItem::setPlaying(bool playing)
{
    if (m_playing != playing) {
        m_playing = playing;
        emit playingChanged();
    }
}

void MpvVideoItem::setHasVideo(bool hasVideo)
{
    if (hasVideo) {
        m_connectTimer.stop();
        // The picture is back: the next loss starts the back-off over.
        m_retryAttempt = 0;
        setReconnecting(false);
        m_lastProgress.start();
        m_stallTimer.start();
    } else {
        m_stallTimer.stop();
    }
    if (m_hasVideo != hasVideo) {
        m_hasVideo = hasVideo;
        emit hasVideoChanged();
    }
}

void MpvVideoItem::setError(const QString& error)
{
    if (m_errorString != error) {
        m_errorString = error;
        emit errorChanged();
    }
}

void MpvVideoItem::setReconnecting(bool reconnecting)
{
    if (m_reconnecting != reconnecting) {
        m_reconnecting = reconnecting;
        emit reconnectingChanged();
    }
}

// Called when the stream was lost: try again later, waiting longer after each
// failed attempt, while the item is still meant to play and is on screen.
void MpvVideoItem::scheduleRetry()
{
    if (!m_mpv || !m_wantPlaying || m_source.isEmpty() || !isVisible()) {
        return;
    }
    if (!m_live) {
        // Reloading a recording would start it over; let the page decide.
        if (m_errorString.isEmpty()) {
            setError(QStringLiteral("The stream stopped"));
        }
        return;
    }
    constexpr int count = int(std::size(kRetryDelaysMs));
    const int delay = kRetryDelaysMs[qMin(m_retryAttempt, count - 1)];
    ++m_retryAttempt;
    qInfo("mpv: lost the stream from %s; reconnecting in %d s (attempt %d)",
          qPrintable(m_source.host()), delay / 1000, m_retryAttempt);
    setReconnecting(true);
    m_retryTimer.start(delay);
}

void MpvVideoItem::retryLoad()
{
    if (!m_mpv || !m_wantPlaying || m_source.isEmpty() || !isVisible()) {
        setReconnecting(false);
        return;
    }
    // Keep the transport that worked before; a UDP/HTTP one may still fall
    // back to TCP once more if it shows no picture.
    m_fallbackTried = false;
    startLoad();
}

// mpv's network timeout covers a connection that goes silent, but not every
// demuxer honours it (RTSP over UDP just waits); watch the playback clock as
// well (updated from mpv's property events, see processMpvEvents).
void MpvVideoItem::checkStalled()
{
    if (!m_mpv || !m_hasVideo) {
        m_stallTimer.stop();
        return;
    }
    if (m_paused) {
        return;
    }
    const qint64 stalledMs = m_lastProgress.isValid() ? m_lastProgress.elapsed() : 0;
    if (stalledMs < kStallLimitMs) {
        return;
    }
    qWarning("mpv: the picture from %s has not moved for %d s; reconnecting",
             qPrintable(m_source.host()), int(stalledMs / 1000));
    m_stallTimer.stop();
    m_connectTimer.stop();
    // Stopping ends the load with reason "stop", which schedules nothing.
    const char* command[] { "stop", nullptr };
    mpv_command_async(m_mpv, 0, command);
    setPlaying(false);
    setHasVideo(false);
    scheduleRetry();
}
