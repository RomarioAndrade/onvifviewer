/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */
#ifndef SDCARDPLAYBACK_H
#define SDCARDPLAYBACK_H

#include <QDateTime>
#include <QHash>
#include <QObject>
#include <QPointer>
#include <QUrl>

#include <functional>

class OnvifDevice;
class OnvifReplayProxy;
class OnvifReplayService;

// Resolves (and caches) the replay URI of a recording on a camera's SD card.
// Requests for the same device share one service; replies are matched to the
// recording they were for.
class SdCardReplayUriResolver : public QObject
{
    Q_OBJECT
public:
    using Callback = std::function<void(const QUrl& uri, const QString& errorString)>;

    explicit SdCardReplayUriResolver(QObject* parent = nullptr);
    // Calls `done` with the URI, or with an empty URI and an error. `context`
    // going away cancels the call.
    void resolve(OnvifDevice* device, const QString& recordingToken, QObject* context, Callback done);

private:
    struct Pending {
        QPointer<QObject> context;
        Callback done;
    };
    void connectService(OnvifReplayService* service);
    void finish(OnvifReplayService* service, const QString& token, const QUrl& uri, const QString& error);

    // Keyed by service and recording token; a reconnect makes a new service.
    QHash<OnvifReplayService*, QHash<QString, QUrl>> m_cache;
    QHash<OnvifReplayService*, QHash<QString, QList<Pending>>> m_pending;
};

// Plays a recording from a camera's SD card from a chosen moment: resolves
// its replay URI, then serves it through a local OnvifReplayProxy. `url` is
// what the player opens; each play() makes a new one, so the player reloads.
class SdCardPlayback : public QObject
{
    Q_OBJECT
    Q_PROPERTY(OnvifDevice* device READ device WRITE setDevice NOTIFY deviceChanged)
    Q_PROPERTY(QString recordingToken READ recordingToken WRITE setRecordingToken NOTIFY recordingTokenChanged)
    Q_PROPERTY(QUrl url READ url NOTIFY urlChanged)
    // Where the current url starts playing (local time).
    Q_PROPERTY(QDateTime startTime READ startTime NOTIFY urlChanged)
    Q_PROPERTY(bool loading READ loading NOTIFY loadingChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorStringChanged)

public:
    explicit SdCardPlayback(QObject* parent = nullptr);
    ~SdCardPlayback() override;

    OnvifDevice* device() const;
    void setDevice(OnvifDevice* device);
    QString recordingToken() const { return m_recordingToken; }
    void setRecordingToken(const QString& token);
    QUrl url() const { return m_url; }
    QDateTime startTime() const { return m_startTime; }
    bool loading() const { return m_loading; }
    QString errorString() const { return m_errorString; }

    Q_INVOKABLE void play(const QDateTime& from);
    Q_INVOKABLE void stop();

    static SdCardReplayUriResolver* resolver();

signals:
    void deviceChanged();
    void recordingTokenChanged();
    void urlChanged();
    void loadingChanged();
    void errorStringChanged();

private:
    void startProxy(const QUrl& replayUri, const QDateTime& from);
    void setLoading(bool loading);
    void setErrorString(const QString& errorString);
    void retireProxy();

    QPointer<OnvifDevice> m_device;
    QString m_recordingToken;
    OnvifReplayProxy* m_proxy = nullptr;
    QUrl m_url;
    QDateTime m_startTime;
    bool m_loading = false;
    QString m_errorString;
    // Ignores a URI that arrives for an older play() call.
    int m_request = 0;
};

#endif // SDCARDPLAYBACK_H
