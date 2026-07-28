/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

#ifndef MPVVIDEOITEM_H
#define MPVVIDEOITEM_H

#include <QQuickFramebufferObject>
#include <QUrl>

struct mpv_handle;

class MpvVideoItem : public QQuickFramebufferObject
{
    Q_OBJECT
    Q_PROPERTY(QUrl source READ source WRITE setSource NOTIFY sourceChanged)
    Q_PROPERTY(bool muted READ muted WRITE setMuted NOTIFY mutedChanged)
    Q_PROPERTY(bool playing READ playing NOTIFY playingChanged)
    Q_PROPERTY(bool hasVideo READ hasVideo NOTIFY hasVideoChanged)
    Q_PROPERTY(bool hasError READ hasError NOTIFY errorChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorChanged)

public:
    explicit MpvVideoItem(QQuickItem* parent = nullptr);
    ~MpvVideoItem() override;

    Renderer* createRenderer() const override;

    QUrl source() const { return m_source; }
    void setSource(const QUrl& source);
    bool muted() const { return m_muted; }
    void setMuted(bool muted);
    bool playing() const { return m_playing; }
    bool hasVideo() const { return m_hasVideo; }
    bool hasError() const { return !m_errorString.isEmpty(); }
    QString errorString() const { return m_errorString; }
    mpv_handle* handle() const { return m_mpv; }

    Q_INVOKABLE void play();
    Q_INVOKABLE void stop();

signals:
    void sourceChanged();
    void mutedChanged();
    void playingChanged();
    void hasVideoChanged();
    void errorChanged();

private slots:
    void processMpvEvents();

private:
    static void wakeup(void* context);
    void loadSource();
    void setPlaying(bool playing);
    void setHasVideo(bool hasVideo);
    void setError(const QString& error);

    mpv_handle* m_mpv = nullptr;
    QUrl m_source;
    bool m_muted = true;
    bool m_playing = false;
    bool m_hasVideo = false;
    QString m_errorString;
};

#endif // MPVVIDEOITEM_H
