/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MPVVIDEOITEM_H
#define MPVVIDEOITEM_H

#include <QElapsedTimer>
#include <QQuickFramebufferObject>
#include <QTimer>
#include <QUrl>

#include <memory>

struct mpv_handle;

class MpvVideoItem : public QQuickFramebufferObject
{
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    // How RTSP sources are fetched: "tcp", "udp", "http" or "lavf" (mpv's
    // --rtsp-transport). Ignored for non-RTSP sources. Applies on next load.
    Q_PROPERTY(QString rtspTransport READ rtspTransport WRITE setRtspTransport NOTIFY rtspTransportChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(bool hasVideo READ hasVideo NOTIFY hasVideoChanged)
    Q_PROPERTY(bool hasError READ hasError NOTIFY errorChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorChanged)
    // True from the moment the stream is lost until the picture is back. The
    // item retries on its own, waiting longer after each failed attempt.
    Q_PROPERTY(bool reconnecting READ reconnecting NOTIFY reconnectingChanged)
    // A live camera stream (the default) has no end: losing it, or reaching
    // an "end", reconnects. A recording (live: false) ends with endReached.
    Q_PROPERTY(bool live READ live WRITE setLive NOTIFY liveChanged)
    Q_PROPERTY(bool paused READ paused WRITE setPaused NOTIFY pausedChanged)
    // Seconds played since the source was loaded.
    Q_PROPERTY(double position READ position NOTIFY positionChanged)
    // Display size of the video (aspect corrected, before videoRotation); 0
    // while unknown.
    Q_PROPERTY(int videoWidth READ videoWidth NOTIFY videoSizeChanged)
    Q_PROPERTY(int videoHeight READ videoHeight NOTIFY videoSizeChanged)
    // Rendered by mpv itself, so a zoomed picture keeps the camera's full
    // resolution: clockwise rotation in degrees (multiple of 90), zoom factor
    // (1 = fit) and pan in fractions of the zoomed video's size.
    Q_PROPERTY(int videoRotation READ videoRotation WRITE setVideoRotation NOTIFY videoTransformChanged)
    Q_PROPERTY(double videoZoom READ videoZoom WRITE setVideoZoom NOTIFY videoTransformChanged)
    Q_PROPERTY(double videoPanX READ videoPanX WRITE setVideoPanX NOTIFY videoTransformChanged)
    Q_PROPERTY(double videoPanY READ videoPanY WRITE setVideoPanY NOTIFY videoTransformChanged)

public:
    explicit MpvVideoItem(QQuickItem* parent = nullptr);
    ~MpvVideoItem() override;

    Renderer* createRenderer() const override;

    QUrl source() const { return m_source; }
    void setSource(const QUrl& source);
    bool muted() const { return m_muted; }
    void setMuted(bool muted);
    QString rtspTransport() const { return m_rtspTransport; }
    void setRtspTransport(const QString& transport);
    bool playing() const { return m_playing; }
    bool hasVideo() const { return m_hasVideo; }
    bool hasError() const { return !m_errorString.isEmpty(); }
    QString errorString() const { return m_errorString; }
    bool reconnecting() const { return m_reconnecting; }
    bool live() const { return m_live; }
    void setLive(bool live);
    bool paused() const { return m_paused; }
    void setPaused(bool paused);
    double position() const { return qMax(0.0, m_lastPlaybackTime); }
    int videoWidth() const { return m_videoWidth; }
    int videoHeight() const { return m_videoHeight; }
    int videoRotation() const { return m_videoRotation; }
    void setVideoRotation(int degrees);
    double videoZoom() const { return m_videoZoom; }
    void setVideoZoom(double zoom);
    double videoPanX() const { return m_videoPanX; }
    void setVideoPanX(double pan);
    double videoPanY() const { return m_videoPanY; }
    void setVideoPanY(double pan);
    // Shared so the render thread's MpvRenderer, which Qt may destroy after
    // this item, keeps the core alive until it has freed its render context.
    std::shared_ptr<mpv_handle> sharedHandle() const { return m_mpvOwner; }

    Q_INVOKABLE void play();
    Q_INVOKABLE void stop();

signals:
    void sourceChanged();
    void mutedChanged();
    void rtspTransportChanged();
    void playingChanged();
    void hasVideoChanged();
    void errorChanged();
    void reconnectingChanged();
    void liveChanged();
    void pausedChanged();
    void positionChanged();
    void videoSizeChanged();
    void videoTransformChanged();
    // A recording (live: false) played to its end.
    void endReached();

private slots:
    void processMpvEvents();

private:
    static void wakeup(void* context);
    void loadSource();
    void startLoad();
    bool tryTcpFallback();
    bool isRtspSource() const;
    void setPlaying(bool playing);
    void setHasVideo(bool hasVideo);
    void setError(const QString& error);
    void setReconnecting(bool reconnecting);
    void scheduleRetry();
    void retryLoad();
    void checkStalled();

    std::shared_ptr<mpv_handle> m_mpvOwner;
    mpv_handle* m_mpv = nullptr;
    QUrl m_source;
    bool m_muted = true;
    QString m_rtspTransport = QStringLiteral("tcp");
    // Transport of the current load: the requested one, or "tcp" after a
    // fallback when the requested one produced no picture.
    QString m_activeTransport = QStringLiteral("tcp");
    bool m_fallbackTried = false;
    qint64 m_currentEntryId = -1;
    QTimer m_connectTimer;
    // Automatic reconnection: m_wantPlaying is whether play() is in effect
    // (cleared by stop()), m_retryAttempt picks the next back-off delay.
    bool m_wantPlaying = false;
    bool m_reconnecting = false;
    bool m_live = true;
    bool m_paused = false;
    int m_videoWidth = 0;
    int m_videoHeight = 0;
    int m_videoRotation = 0;
    double m_videoZoom = 1.0;
    double m_videoPanX = 0.0;
    double m_videoPanY = 0.0;
    int m_retryAttempt = 0;
    QTimer m_retryTimer;
    // Detects a stream that stays open but stops delivering frames: the
    // playback clock (observed, never polled) must keep moving.
    QTimer m_stallTimer;
    double m_lastPlaybackTime = -1;
    QElapsedTimer m_lastProgress;
    bool m_playing = false;
    bool m_hasVideo = false;
    QString m_errorString;
};

#endif // MPVVIDEOITEM_H
