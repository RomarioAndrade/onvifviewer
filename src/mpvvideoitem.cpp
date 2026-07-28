/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#include "mpvvideoitem.h"

#include <QMetaObject>
#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QQuickWindow>

#include <mpv/client.h>
#include <mpv/render_gl.h>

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
        : m_item(item)
    {
        if (!m_item->handle()) {
            return;
        }
        mpv_opengl_init_params glInit {
            getProcAddress,
            nullptr
        };
        mpv_render_param params[] {
            { MPV_RENDER_PARAM_API_TYPE, const_cast<char*>(MPV_RENDER_API_TYPE_OPENGL) },
            { MPV_RENDER_PARAM_OPENGL_INIT_PARAMS, &glInit },
            { MPV_RENDER_PARAM_INVALID, nullptr }
        };
        if (mpv_render_context_create(&m_renderContext, m_item->handle(), params) >= 0) {
            mpv_render_context_set_update_callback(
                m_renderContext,
                [](void* context) {
                    auto* renderer = static_cast<MpvRenderer*>(context);
                    QMetaObject::invokeMethod(
                        renderer->m_item,
                        [item = renderer->m_item]() { item->update(); },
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
    MpvVideoItem* m_item;
    mpv_render_context* m_renderContext = nullptr;
};

} // namespace

MpvVideoItem::MpvVideoItem(QQuickItem* parent)
    : QQuickFramebufferObject(parent),
      m_mpv(mpv_create())
{
    if (!m_mpv) {
        setError(QStringLiteral("Could not create the mpv player"));
        return;
    }

    mpv_set_option_string(m_mpv, "vo", "libmpv");
    mpv_set_option_string(m_mpv, "profile", "low-latency");
    mpv_set_option_string(m_mpv, "cache", "no");
    mpv_set_option_string(m_mpv, "audio", "no");
    mpv_set_option_string(m_mpv, "hwdec", "auto-safe");
    mpv_set_option_string(m_mpv, "demuxer-lavf-probe-info", "nostreams");
    mpv_set_option_string(m_mpv, "demuxer-lavf-analyzeduration", "0");
    mpv_set_option_string(m_mpv, "terminal", "no");

    const int result = mpv_initialize(m_mpv);
    if (result < 0) {
        setError(QString::fromUtf8(mpv_error_string(result)));
        mpv_terminate_destroy(m_mpv);
        m_mpv = nullptr;
        return;
    }

    mpv_observe_property(m_mpv, 1, "core-idle", MPV_FORMAT_FLAG);
    mpv_observe_property(m_mpv, 2, "video-params/w", MPV_FORMAT_INT64);
    mpv_set_wakeup_callback(m_mpv, &MpvVideoItem::wakeup, this);
}

MpvVideoItem::~MpvVideoItem()
{
    if (m_mpv) {
        mpv_set_wakeup_callback(m_mpv, nullptr, nullptr);
        mpv_terminate_destroy(m_mpv);
    }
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
    emit mutedChanged();
}

void MpvVideoItem::play()
{
    if (!m_mpv || m_source.isEmpty()) {
        return;
    }
    if (!m_playing) {
        loadSource();
    } else {
        int pause = 0;
        mpv_set_property(m_mpv, "pause", MPV_FORMAT_FLAG, &pause);
    }
}

void MpvVideoItem::stop()
{
    if (!m_mpv) {
        return;
    }
    const char* command[] { "stop", nullptr };
    mpv_command_async(m_mpv, 0, command);
    setPlaying(false);
    setHasVideo(false);
}

void MpvVideoItem::loadSource()
{
    setError(QString());
    setHasVideo(false);
    const QByteArray url = m_source.toString(QUrl::FullyEncoded).toUtf8();
    const char* command[] { "loadfile", url.constData(), "replace", nullptr };
    const int result = mpv_command_async(m_mpv, 0, command);
    if (result < 0) {
        setError(QString::fromUtf8(mpv_error_string(result)));
    }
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
            } else if (change->data && qstrcmp(change->name, "video-params/w") == 0) {
                setHasVideo(*static_cast<qint64*>(change->data) > 0);
            }
        } else if (event->event_id == MPV_EVENT_END_FILE) {
            auto* end = static_cast<mpv_event_end_file*>(event->data);
            setPlaying(false);
            setHasVideo(false);
            if (end->reason == MPV_END_FILE_REASON_ERROR) {
                setError(QString::fromUtf8(mpv_error_string(end->error)));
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
