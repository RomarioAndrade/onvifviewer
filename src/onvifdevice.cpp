/* Copyright (C) 2018 Casper Meijn <casper@meijn.net>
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
#include "onvifdevice.h"

#include "onvifdeviceservice.h"
#include "onvifmediaservice.h"
#include "onvifmedia2service.h"
#include "onvifptzservice.h"
#include "onvifreplayservice.h"
#include "onvifsearchservice.h"
#include "onvifsnapshotdownloader.h"
#include "sofiaconnection.h"
#include "sofiamediaserver.h"
#include <QDebug>
#include <QJsonObject>
#include <QTimer>
#include <QUrlQuery>
#include <QVariantMap>
#include <algorithm>
#include <iterator>

namespace {
// Turns a Sofia SystemInfo object into display rows: the fields people look
// for first, then whatever else this firmware reports, alphabetically.
QVariantList sofiaSystemInfoRows(const QJsonObject& info)
{
    static const QStringList order = {
        QStringLiteral("DeviceModel"), QStringLiteral("SoftWareVersion"), QStringLiteral("BuildTime"),
        QStringLiteral("HardWare"), QStringLiteral("HardWareVersion"), QStringLiteral("SerialNo"),
        QStringLiteral("DeviceRunTime"), QStringLiteral("VideoInChannel"), QStringLiteral("ExtraChannel"),
        QStringLiteral("DigChannel"), QStringLiteral("VideoOutChannel"), QStringLiteral("AudioInChannel"),
        QStringLiteral("TalkInChannel"), QStringLiteral("TalkOutChannel"), QStringLiteral("AlarmInChannel"),
        QStringLiteral("AlarmOutChannel"), QStringLiteral("EncryptVersion"), QStringLiteral("UpdataTime"),
    };
    QStringList keys = info.keys();
    std::sort(keys.begin(), keys.end(), [](const QString& a, const QString& b) {
        const qsizetype ia = order.indexOf(a);
        const qsizetype ib = order.indexOf(b);
        if (ia >= 0 || ib >= 0) {
            return ia >= 0 && (ib < 0 || ia < ib);
        }
        return a < b;
    });

    QVariantList rows;
    for (const QString& key : std::as_const(keys)) {
        const QJsonValue value = info.value(key);
        QString text;
        if (value.isString()) {
            text = value.toString().trimmed();
        } else if (value.isDouble()) {
            text = QString::number(value.toInteger());
        } else if (value.isBool()) {
            text = value.toBool() ? QStringLiteral("true") : QStringLiteral("false");
        } else {
            continue;  // nested objects are not expected here
        }
        if (text.isEmpty()) {
            continue;
        }
        QVariantMap row{{QStringLiteral("key"), key}, {QStringLiteral("value"), text}};
        if (key == QLatin1String("DeviceRunTime")) {
            // Hex-encoded number of minutes, e.g. "0x0001F532".
            bool ok = false;
            const qint64 minutes = text.startsWith(QLatin1String("0x"), Qt::CaseInsensitive)
                                       ? text.mid(2).toLongLong(&ok, 16) : text.toLongLong(&ok);
            if (ok) {
                row.insert(QStringLiteral("minutes"), minutes);
            }
        }
        rows.append(row);
    }
    return rows;
}

// Sofia devices default to port 34567; the hostname field may carry ":port".
void splitHostPort(const QString& hostName, QString* host, quint16* port)
{
    const int colon = hostName.lastIndexOf(QLatin1Char(':'));
    if (colon > 0) {
        *host = hostName.left(colon);
        *port = static_cast<quint16>(hostName.mid(colon + 1).toUInt());
        if (*port == 0) {
            *port = 34567;
        }
    } else {
        *host = hostName;
        *port = 34567;
    }
}
}

OnvifDevice::OnvifDevice(QObject* parent) :
    QObject(parent),
    m_preferContinuousMove(false),
    m_systemInfoTimeout(new QTimer(this)),
    m_reconnectTimer(new QTimer(this)),
    m_cachedDeviceInformation(new OnvifDeviceInformation(this)),
    m_cachedSnapshotDownloader(new OnvifSnapshotDownloader(this)),
    m_recorder(new OnvifRecorder(this))
{
    m_systemInfoTimeout->setSingleShot(true);
    m_systemInfoTimeout->setInterval(10000);
    connect(m_systemInfoTimeout, &QTimer::timeout, this, [this]() {
        if (m_systemInfoLoading) {
            setSystemInfo(m_systemInfo, QStringLiteral("timeout"));
        }
    });
    connect(&m_connection, &OnvifDeviceConnection::servicesAvailable,
            this, &OnvifDevice::servicesAvailable);
    connect(&m_connection, &OnvifDeviceConnection::errorStringChanged,
            this, &OnvifDevice::onConnectionErrorChanged);
    m_reconnectTimer->setSingleShot(true);
    connect(m_reconnectTimer, &QTimer::timeout, this, &OnvifDevice::attemptReconnect);

    m_ptzStopTimer.setSingleShot(true);
    connect(&m_ptzStopTimer, &QTimer::timeout,
            this, &OnvifDevice::ptzStop);

    // Surface the recorder's state as device properties for QML.
    connect(m_recorder, &OnvifRecorder::isRecordingChanged,
            this, &OnvifDevice::isRecordingChanged);
    connect(m_recorder, &OnvifRecorder::outputFileChanged,
            this, &OnvifDevice::recordingFileChanged);
    connect(m_recorder, &OnvifRecorder::errorStringChanged,
            this, &OnvifDevice::recordingErrorChanged);
    // canRecord depends on both the protocol and whether a stream URL exists yet.
    connect(this, &OnvifDevice::streamUriChanged,
            this, [this]() { emit canRecordChanged(canRecord()); });
    connect(this, &OnvifDevice::deviceTypeChanged,
            this, [this]() { emit canRecordChanged(canRecord()); });
    // The Profile G services come and go with the connection (a failure
    // drops every service).
    connect(&m_connection, &OnvifDeviceConnection::servicesAvailable,
            this, &OnvifDevice::supportsSdCardChanged);
    connect(&m_connection, &OnvifDeviceConnection::errorStringChanged,
            this, &OnvifDevice::supportsSdCardChanged);
    connect(this, &OnvifDevice::deviceTypeChanged,
            this, &OnvifDevice::supportsSdCardChanged);

    // TODO: Figure out why qRegisterMetaType is needed, when we already called Q_DECLARE_METATYPE
    qRegisterMetaType<OnvifDeviceInformation> ("OnvifDeviceInformation");
}

bool OnvifDevice::canRecord() const
{
    // Recording drives ffmpeg against an RTSP URL; that is the ONVIF/manual-URL
    // path. Sofia streams through a local video-only bridge and is excluded.
    return !isSofia() && !streamUri().isEmpty();
}

bool OnvifDevice::supportsSdCard() const
{
    return !isSofia() && m_connection.getSearchService() && m_connection.getReplayService();
}

bool OnvifDevice::isRecording() const
{
    return m_recorder->isRecording();
}

QString OnvifDevice::recordingFile() const
{
    return m_recorder->outputFile();
}

QString OnvifDevice::recordingError() const
{
    return m_recorder->errorString();
}

void OnvifDevice::startRecording(const QString& folder, int segmentSeconds, bool preferSubstream)
{
    if (isSofia()) {
        return; // ONVIF only for now.
    }
    if (m_recorder->isRecording() || m_recordRequestInFlight) {
        return;
    }
    m_pendingRecordFolder = folder;
    m_pendingRecordSegmentSeconds = segmentSeconds;

    if (preferSubstream) {
        const OnvifMediaProfile sub = substreamProfile();
        // Only take the substream path when it is a different profile than the
        // one already streaming; otherwise the current URI is exactly right.
        if (!sub.token().isEmpty() && sub.token() != selectedProfileToken()) {
            if (m_recordUriCache.contains(sub.token())) {
                beginRecording(m_recordUriCache.value(sub.token()));
                return;
            }
            m_pendingRecordProfileToken = sub.token();
            m_recordRequestInFlight = true;
            if (auto* media2Service = m_connection.getMedia2Service()) {
                media2Service->requestStreamUri(sub);
                return;
            }
            if (auto* mediaService = m_connection.getMediaService()) {
                mediaService->requestStreamUri(sub);
                return;
            }
            // No media service to ask; fall back to the current stream.
            m_recordRequestInFlight = false;
            m_pendingRecordProfileToken.clear();
        }
    }
    beginRecording(streamUri());
}

void OnvifDevice::stopRecording()
{
    m_recorder->stop();
}

OnvifMediaProfile OnvifDevice::substreamProfile() const
{
    // With a single profile there is nothing to switch to.
    if (m_profileList.size() < 2) {
        return OnvifMediaProfile();
    }
    OnvifMediaProfile smallest = m_profileList.first();
    for (const auto& profile : m_profileList) {
        if (profile.resolutionPixels() < smallest.resolutionPixels()) {
            smallest = profile;
        }
    }
    return smallest;
}

void OnvifDevice::beginRecording(const QUrl& uri)
{
    const QString baseName = m_deviceName.isEmpty() ? m_hostName : m_deviceName;
    m_recorder->start(uri, m_pendingRecordFolder, baseName, m_pendingRecordSegmentSeconds);
}

QString OnvifDevice::recordingBaseName() const
{
    return OnvifRecorder::fileBaseName(m_deviceName.isEmpty() ? m_hostName : m_deviceName);
}

void OnvifDevice::onRecordStreamUriReady(const QUrl& streamUri)
{
    if (!m_recordRequestInFlight) {
        return; // No request pending (late/duplicate reply); ignore.
    }
    m_recordRequestInFlight = false;
    if (!m_pendingRecordProfileToken.isEmpty()) {
        m_recordUriCache.insert(m_pendingRecordProfileToken, streamUri);
        m_pendingRecordProfileToken.clear();
    }
    beginRecording(streamUri);
}

void OnvifDevice::onRecordStreamUriFailed()
{
    if (!m_recordRequestInFlight) {
        return;
    }
    m_recordRequestInFlight = false;
    m_pendingRecordProfileToken.clear();
    // Couldn't resolve the substream URL; record the current stream instead so
    // the user still gets a recording.
    beginRecording(streamUri());
}

QString OnvifDevice::deviceType() const
{
    return m_deviceType;
}

void OnvifDevice::setDeviceType(const QString& deviceType)
{
    if (m_deviceType != deviceType) {
        m_deviceType = deviceType;
        emit deviceTypeChanged(m_deviceType);
        emit ptzCapabilitiesChanged();
        emit supportsSnapshotUriChanged(supportsSnapshotUri());
        // The profile list has a different meaning per protocol (ONVIF media
        // profiles vs the fixed Sofia Main/Extra1 pair).
        emit profilesChanged();
        emit selectedProfileTokenChanged(selectedProfileToken());
    }
}

// Sofia devices have exactly two streams; anything unknown falls back to Main.
QString OnvifDevice::sofiaStreamType() const
{
    return m_preferredProfileToken == QLatin1String("Extra1")
            ? QStringLiteral("Extra1") : QStringLiteral("Main");
}

void OnvifDevice::ensureSofia()
{
    if (!m_sofia) {
        m_sofia = new SofiaConnection(this);
        connect(m_sofia, &SofiaConnection::errorStringChanged,
                this, &OnvifDevice::onConnectionErrorChanged);
        connect(m_sofia, &SofiaConnection::loggedIn, this, &OnvifDevice::connectionRestored);
        connect(m_sofia, &SofiaConnection::systemInfoReady, this, [this](const QJsonObject& info) {
            setSystemInfo(sofiaSystemInfoRows(info), QString());
        });
        connect(m_sofia, &SofiaConnection::systemInfoFailed, this, [this](const QString& reason) {
            if (m_systemInfoLoading) {
                setSystemInfo(m_systemInfo, reason);
            }
        });
    }
    if (!m_sofiaMedia) {
        m_sofiaMedia = new SofiaMediaServer(this);
        // The media server serves OPSNAP still images (via the control
        // connection) at /snapshot.jpg for the overview snapshot downloader.
        m_sofiaMedia->setControlConnection(m_sofia);
    }
    QString host;
    quint16 port = 34567;
    splitHostPort(m_hostName, &host, &port);
    m_sofia->setHostname(host, port);
    m_sofia->setCredentials(m_userName, m_password);
    m_sofiaMedia->setHostname(host, port);
    m_sofiaMedia->setCredentials(m_userName, m_password);
    m_sofiaMedia->setStream(sofiaStreamType());
}

void OnvifDevice::connectToDevice()
{
    if (isSofia()) {
        if (m_hostName.isEmpty()) {
            return;
        }
        ensureSofia();
        m_sofia->connectToDevice();
        // Serve the native video and audio as a local Matroska URL for the
        // normal player, and OPSNAP still images at /snapshot.jpg for the
        // overview cards.
        m_sofiaMedia->start();
        m_cachedSnapshotDownloader->setSnapshotUri(snapshotUri());
        emit streamUriChanged(streamUri());
        emit snapshotUriChanged(snapshotUri());
        emit supportsSnapshotUriChanged(supportsSnapshotUri());
        emit ptzCapabilitiesChanged();
        return;
    }
    // Only talk ONVIF when we have a host. A camera configured with just a
    // manual stream URL (e.g. a bridged RTSP source) needs no ONVIF at all.
    if (!m_hostName.isEmpty()) {
        m_connection.connectToDevice();
    }
    if (!m_manualStreamUri.isEmpty()) {
        emit streamUriChanged(streamUri());
    }
}

void OnvifDevice::reconnectToDevice()
{
    // A manual reconnect (or new settings) starts over without back-off.
    stopAutoReconnect();
    if (isSofia()) {
        if (m_sofiaMedia) {
            m_sofiaMedia->stop();
        }
        connectToDevice();
        return;
    }
    if (!m_hostName.isEmpty()) {
        m_connection.disconnectFromDevice();
        m_connection.connectToDevice();
    }

    emit snapshotUriChanged(snapshotUri());
    emit streamUriChanged(streamUri());
}

OnvifDeviceInformation* OnvifDevice::deviceInformation() const
{
    return m_cachedDeviceInformation;
}

OnvifSnapshotDownloader* OnvifDevice::snapshotDownloader() const
{
    return m_cachedSnapshotDownloader;
}

bool OnvifDevice::supportsSnapshotUri() const
{
    // Sofia devices expose OPSNAP still images through the local bridge.
    if (isSofia()) {
        return m_sofiaMedia != nullptr;
    }
    // A manual-URL-only camera (no ONVIF host) has no snapshot endpoint.
    if (!m_manualStreamUri.isEmpty() && m_hostName.isEmpty()) {
        return false;
    }
    const OnvifMedia2Service* media2Service = m_connection.getMedia2Service();
    if (media2Service) {
        return media2Service->supportsSnapshotUri();
    }

    const OnvifMediaService* mediaService = m_connection.getMediaService();
    if (mediaService) {
        return mediaService->supportsSnapshotUri();
    }

    return true;
}

QUrl OnvifDevice::snapshotUri() const
{
    if (isSofia()) {
        return m_sofiaMedia ? QUrl(m_sofiaMedia->snapshotUrl()) : QUrl();
    }
    const OnvifMedia2Service* media2Service = m_connection.getMedia2Service();
    if (media2Service) {
        return media2Service->getSnapshotUri();
    }

    const OnvifMediaService* mediaService = m_connection.getMediaService();
    if (mediaService) {
        return mediaService->getSnapshotUri();
    }

    return QUrl();
}

QUrl OnvifDevice::streamUri() const
{
    // Sofia devices stream through the local Matroska bridge. The stream type
    // is part of the path so a profile switch yields a fresh URL, making the
    // player reconnect (the server serves the live stream on any non-snapshot path).
    if (isSofia()) {
        const QString base = m_sofiaMedia ? m_sofiaMedia->url() : QString();
        return base.isEmpty() ? QUrl() : QUrl(base + QStringLiteral("live/") + sofiaStreamType());
    }
    // A manually configured stream URL overrides ONVIF discovery.
    if (!m_manualStreamUri.isEmpty()) {
        return QUrl(m_manualStreamUri);
    }
    const OnvifMedia2Service* media2Service = m_connection.getMedia2Service();
    if (media2Service) {
        return media2Service->getStreamUri();
    }

    const OnvifMediaService* mediaService = m_connection.getMediaService();
    if (mediaService) {
        return mediaService->getStreamUri();
    }

    return QUrl();
}

QString OnvifDevice::errorString() const
{
    const QString current = currentConnectionError();
    // Between attempts the connection itself has no error (each attempt
    // starts clean); keep showing why the camera is unreachable.
    if (current.isEmpty() && m_reconnecting) {
        return m_lastConnectionError;
    }
    return current;
}

QString OnvifDevice::currentConnectionError() const
{
    if (isSofia()) {
        return m_sofia ? m_sofia->errorString() : QString();
    }
    return m_connection.errorString();
}

bool OnvifDevice::reconnecting() const
{
    return m_reconnecting;
}

namespace {
// Waits before each automatic reconnection attempt; the last one repeats for
// as long as the camera stays away.
constexpr int kReconnectDelaysMs[] { 2000, 5000, 10000, 20000, 30000 };
// A connection that held this long counts as stable: the next loss starts
// the back-off from the beginning.
constexpr int kStableConnectionMs = 60000;
}

void OnvifDevice::onConnectionErrorChanged()
{
    const QString current = currentConnectionError();
    if (!current.isEmpty()) {
        m_lastConnectionError = current;
        if (m_connectedSince.isValid() && m_connectedSince.elapsed() >= kStableConnectionMs) {
            m_reconnectAttempt = 0;
        }
        m_connectedSince.invalidate();
        const bool retryable = isSofia() ? (m_sofia && m_sofia->isErrorRetryable())
                                         : m_connection.isErrorRetryable();
        if (retryable) {
            scheduleReconnect();
        } else {
            // Wrong password, a refused request, ...: retrying cannot help and
            // could lock the account. Leave it to the user.
            stopAutoReconnect();
        }
    }
    emit errorStringChanged(errorString());
}

void OnvifDevice::scheduleReconnect()
{
    if (m_hostName.isEmpty() || m_reconnectTimer->isActive()) {
        // Several requests of one attempt can fail together; one retry is enough.
        return;
    }
    constexpr int count = int(std::size(kReconnectDelaysMs));
    const int delay = kReconnectDelaysMs[qMin(m_reconnectAttempt, count - 1)];
    ++m_reconnectAttempt;
    qInfo().noquote() << "Camera" << m_hostName << "unreachable (" << m_lastConnectionError
                      << "); reconnecting in" << delay / 1000 << "s, attempt" << m_reconnectAttempt;
    setReconnecting(true);
    m_reconnectTimer->start(delay);
}

void OnvifDevice::attemptReconnect()
{
    if (isSofia()) {
        // Only the control connection: the video has its own link, which the
        // player re-opens by itself.
        if (m_sofia) {
            m_sofia->connectToDevice();
        }
        return;
    }
    if (!m_hostName.isEmpty()) {
        m_connection.disconnectFromDevice();
        m_connection.connectToDevice();
    }
    emit snapshotUriChanged(snapshotUri());
    emit streamUriChanged(streamUri());
}

void OnvifDevice::connectionRestored()
{
    if (!m_connectedSince.isValid()) {
        m_connectedSince.start();
    }
    if (m_reconnecting) {
        qInfo().noquote() << "Camera" << m_hostName << "is back";
        m_reconnectTimer->stop();
        setReconnecting(false);
        emit errorStringChanged(errorString());
    }
}

void OnvifDevice::stopAutoReconnect()
{
    m_reconnectTimer->stop();
    m_reconnectAttempt = 0;
    if (m_reconnecting) {
        setReconnecting(false);
        emit errorStringChanged(errorString());
    }
}

void OnvifDevice::setReconnecting(bool reconnecting)
{
    if (m_reconnecting != reconnecting) {
        m_reconnecting = reconnecting;
        emit reconnectingChanged(m_reconnecting);
    }
}

void OnvifDevice::servicesAvailable()
{
    auto* device = qobject_cast<OnvifDeviceConnection*> (sender());
    Q_ASSERT(device);
    // The camera answered GetServices/GetCapabilities: it is reachable again.
    connectionRestored();

    OnvifDeviceService* deviceService = device->getDeviceService();
    if (deviceService) {
        connect(deviceService, &OnvifDeviceService::deviceInformationAvailable,
                this, &OnvifDevice::deviceInformationAvailable);
    }

    OnvifMediaService* mediaService = device->getMediaService();
    OnvifMedia2Service* media2Service = device->getMedia2Service();
    if (media2Service) {
        media2Service->setPreferredVideoStreamProtocol(preferredVideoStreamProtocol());
        connect(media2Service, &OnvifMedia2Service::profileListAvailable,
                this, &OnvifDevice::profileListAvailable);
        connect(media2Service, &OnvifMedia2Service::streamUriAvailable,
                this, &OnvifDevice::streamUriChanged);
        connect(media2Service, &OnvifMedia2Service::supportsSnapshotUriAvailable,
                this, &OnvifDevice::supportsSnapshotUriChanged);
        connect(media2Service, &OnvifMedia2Service::snapshotUriAvailable,
                this, &OnvifDevice::snapshotUriChanged);
        connect(media2Service, &OnvifMedia2Service::snapshotUriAvailable,
                m_cachedSnapshotDownloader, &OnvifSnapshotDownloader::setSnapshotUri);
        connect(media2Service, &OnvifMedia2Service::recordStreamUriAvailable,
                this, &OnvifDevice::onRecordStreamUriReady);
        connect(media2Service, &OnvifMedia2Service::recordStreamUriError,
                this, &OnvifDevice::onRecordStreamUriFailed);
    } else if (mediaService) {
        mediaService->setPreferredVideoStreamProtocol(preferredVideoStreamProtocol());
        connect(mediaService, &OnvifMediaService::profileListAvailable,
                this, &OnvifDevice::profileListAvailable);
        connect(mediaService, &OnvifMediaService::streamUriAvailable,
                this, &OnvifDevice::streamUriChanged);
        connect(mediaService, &OnvifMediaService::supportsSnapshotUriAvailable,
                this, &OnvifDevice::supportsSnapshotUriChanged);
        connect(mediaService, &OnvifMediaService::snapshotUriAvailable,
                this, &OnvifDevice::snapshotUriChanged);
        connect(mediaService, &OnvifMediaService::snapshotUriAvailable,
                m_cachedSnapshotDownloader, &OnvifSnapshotDownloader::setSnapshotUri);
        connect(mediaService, &OnvifMediaService::recordStreamUriAvailable,
                this, &OnvifDevice::onRecordStreamUriReady);
        connect(mediaService, &OnvifMediaService::recordStreamUriError,
                this, &OnvifDevice::onRecordStreamUriFailed);
    }
}

bool mediaProfileLessThan(const OnvifMediaProfile& p1, const OnvifMediaProfile& p2)
{
    if (p1.videoEncoding() != p2.videoEncoding()) {
        QStringList preferredVideoEncodingList = QStringList()
                << "H265"
                << "H264"
                << "MPV4-ES"
                << "JPEG"
                << "";
        auto index1 = preferredVideoEncodingList.indexOf(p1.videoEncoding());
        auto index2 = preferredVideoEncodingList.indexOf(p2.videoEncoding());
        if (index1 != -1 && index2 != -1) {
            return index1 < index2;
        }
        if (index1 == -1) {
            qCritical() << "Unknown video encoding" << p1.videoEncoding();
        }
        if (index2 == -1) {
            qCritical() << "Unknown video encoding" << p2.videoEncoding();
        }
        return p1.videoEncoding() < p2.videoEncoding();
    }

    if (p1.resolutionPixels() != p2.resolutionPixels()) {
        return p1.resolutionPixels() > p2.resolutionPixels();
    }

    return p1.token() < p2.token();
}

void OnvifDevice::profileListAvailable(const QList<OnvifMediaProfile>& profileList)
{
    Q_ASSERT(profileList.size());

    auto sortedProfileList = profileList;
    std::sort(sortedProfileList.begin(), sortedProfileList.end(), mediaProfileLessThan);
    m_profileList = sortedProfileList;
    // Fresh profile set: previously resolved record URIs may be stale.
    m_recordUriCache.clear();
    emit profilesChanged();

    // Honour the user's saved choice if it is still offered, otherwise pick the
    // best profile (by encoding preference, then resolution).
    OnvifMediaProfile chosen = sortedProfileList.first();
    if (!m_preferredProfileToken.isEmpty()) {
        for (const auto& profile : sortedProfileList) {
            if (profile.token() == m_preferredProfileToken) {
                chosen = profile;
                break;
            }
        }
    }
    applyProfile(chosen);
}

void OnvifDevice::applyProfile(const OnvifMediaProfile& profile)
{
    const bool tokenChanged = m_selectedMediaProfile.token() != profile.token();
    m_selectedMediaProfile = profile;

    // Re-fetching the stream/snapshot URIs for the new profile makes the viewer
    // reconnect to it, so the switch happens live.
    if (auto* media2Service = m_connection.getMedia2Service()) {
        media2Service->selectProfile(profile);
    } else if (auto* mediaService = m_connection.getMediaService()) {
        mediaService->selectProfile(profile);
    }

    emit ptzCapabilitiesChanged();
    if (tokenChanged) {
        emit selectedProfileTokenChanged(profile.token());
    }
}

QVariantList OnvifDevice::profiles() const
{
    QVariantList list;
    for (const auto& profile : m_profileList) {
        QVariantMap entry;
        entry[QStringLiteral("token")] = profile.token();
        QString label = profile.name().isEmpty() ? profile.token() : profile.name();
        QString detail = profile.videoEncoding();
        if (profile.width() > 0 && profile.height() > 0) {
            const QString res = QStringLiteral("%1×%2").arg(profile.width()).arg(profile.height());
            detail = detail.isEmpty() ? res : detail + QLatin1Char(' ') + res;
        }
        if (!detail.isEmpty()) {
            label += QStringLiteral(" — ") + detail;
        }
        entry[QStringLiteral("label")] = label;
        list.append(entry);
    }
    return list;
}

QString OnvifDevice::selectedProfileToken() const
{
    if (isSofia()) {
        return sofiaStreamType();
    }
    if (!m_selectedMediaProfile.token().isEmpty()) {
        return m_selectedMediaProfile.token();
    }
    return m_preferredProfileToken;
}

void OnvifDevice::setSelectedProfileToken(const QString& token)
{
    if (token == selectedProfileToken()) {
        return;
    }
    m_preferredProfileToken = token;

    if (isSofia()) {
        // Live switch: the media server reopens the upstream on the new
        // stream, and the new URL makes the player reconnect to it.
        if (m_sofiaMedia) {
            m_sofiaMedia->setStream(sofiaStreamType());
        }
        emit selectedProfileTokenChanged(selectedProfileToken());
        emit streamUriChanged(streamUri());
        return;
    }

    // Apply immediately (live switch) if this profile is already available;
    // otherwise remember it until the profile list arrives after connecting.
    for (const auto& profile : m_profileList) {
        if (profile.token() == token) {
            applyProfile(profile);
            return;
        }
    }
    emit selectedProfileTokenChanged(selectedProfileToken());
}

QString OnvifDevice::preferredVideoStreamProtocol() const
{
    return m_preferredVideoStreamProtocol;
}

void OnvifDevice::setPreferredVideoStreamProtocol(const QString& preferredVideoStreamProtocol)
{
    if (m_preferredVideoStreamProtocol != preferredVideoStreamProtocol) {
        m_preferredVideoStreamProtocol = preferredVideoStreamProtocol;
        emit preferredVideoStreamProtocolChanged(m_preferredVideoStreamProtocol);
    }
}

QString OnvifDevice::manualStreamUri() const
{
    return m_manualStreamUri;
}

void OnvifDevice::setManualStreamUri(const QString& manualStreamUri)
{
    if (m_manualStreamUri != manualStreamUri) {
        m_manualStreamUri = manualStreamUri;
        emit manualStreamUriChanged(m_manualStreamUri);
        emit streamUriChanged(streamUri());
        emit supportsSnapshotUriChanged(supportsSnapshotUri());
    }
}

bool OnvifDevice::showInMosaic() const
{
    return m_showInMosaic;
}

void OnvifDevice::setShowInMosaic(bool showInMosaic)
{
    if (m_showInMosaic != showInMosaic) {
        m_showInMosaic = showInMosaic;
        emit showInMosaicChanged(m_showInMosaic);
    }
}

int OnvifDevice::displayRotation() const
{
    return m_displayRotation;
}

void OnvifDevice::setDisplayRotation(int displayRotation)
{
    // Only quarter turns make sense; ignore anything else (the UI only offers
    // 0/90/180/270) and normalise negative values.
    int normalized = ((displayRotation % 360) + 360) % 360;
    if (normalized % 90 != 0) {
        return;
    }
    if (m_displayRotation != normalized) {
        m_displayRotation = normalized;
        emit displayRotationChanged(m_displayRotation);
    }
}

bool OnvifDevice::flipHorizontal() const
{
    return m_flipHorizontal;
}

void OnvifDevice::setFlipHorizontal(bool flipHorizontal)
{
    if (m_flipHorizontal != flipHorizontal) {
        m_flipHorizontal = flipHorizontal;
        emit flipHorizontalChanged(m_flipHorizontal);
    }
}

bool OnvifDevice::flipVertical() const
{
    return m_flipVertical;
}

void OnvifDevice::setFlipVertical(bool flipVertical)
{
    if (m_flipVertical != flipVertical) {
        m_flipVertical = flipVertical;
        emit flipVerticalChanged(m_flipVertical);
    }
}

qreal OnvifDevice::zoomFactor() const
{
    return m_zoomFactor;
}

void OnvifDevice::setZoomFactor(qreal zoomFactor)
{
    const qreal clamped = qBound(1.0, zoomFactor, 8.0);
    if (!qFuzzyCompare(m_zoomFactor, clamped)) {
        m_zoomFactor = clamped;
        // At zoom 1 there is nothing to pan; keep the view centred so a later
        // zoom-in starts from the middle again.
        if (m_zoomFactor <= 1.0 && (m_panX != 0.0 || m_panY != 0.0)) {
            m_panX = 0.0;
            m_panY = 0.0;
            emit panXChanged(m_panX);
            emit panYChanged(m_panY);
        }
        emit zoomFactorChanged(m_zoomFactor);
    }
}

qreal OnvifDevice::panX() const
{
    return m_panX;
}

void OnvifDevice::setPanX(qreal panX)
{
    const qreal clamped = qBound(-1.0, panX, 1.0);
    if (!qFuzzyCompare(m_panX, clamped)) {
        m_panX = clamped;
        emit panXChanged(m_panX);
    }
}

qreal OnvifDevice::panY() const
{
    return m_panY;
}

void OnvifDevice::setPanY(qreal panY)
{
    const qreal clamped = qBound(-1.0, panY, 1.0);
    if (!qFuzzyCompare(m_panY, clamped)) {
        m_panY = clamped;
        emit panYChanged(m_panY);
    }
}

void OnvifDevice::resetView()
{
    setZoomFactor(1.0); // also resets the pan offsets
    setPanX(0.0);
    setPanY(0.0);
}

void OnvifDevice::initByUrl(const QUrl& url)
{
    setUserName(url.userName());
    setPassword(url.password());
    QString host = url.host();
    if (url.port() != -1) {
        host += QString(":%1").arg(url.port());
    }
    setHostName(host);
    if (url.hasQuery()) {
        QUrlQuery urlQuery(url);
        if (urlQuery.hasQueryItem("name")) {
            setDeviceName(urlQuery.queryItemValue("name"));
        }
    }
}

bool OnvifDevice::preferContinuousMove() const
{
    return m_preferContinuousMove;
}

void OnvifDevice::setPreferContinuousMove(bool preferContinuousMove)
{
    if (m_preferContinuousMove != preferContinuousMove) {
        m_preferContinuousMove = preferContinuousMove;
        emit preferContinuousMoveChanged(m_preferContinuousMove);
    }
}

bool OnvifDevice::invertPan() const
{
    return m_invertPan;
}

void OnvifDevice::setInvertPan(bool invertPan)
{
    if (m_invertPan != invertPan) {
        m_invertPan = invertPan;
        emit invertPanChanged(m_invertPan);
    }
}

bool OnvifDevice::invertTilt() const
{
    return m_invertTilt;
}

void OnvifDevice::setInvertTilt(bool invertTilt)
{
    if (m_invertTilt != invertTilt) {
        m_invertTilt = invertTilt;
        emit invertTiltChanged(m_invertTilt);
    }
}

void OnvifDevice::deviceInformationAvailable(const OnvifDeviceInformation& deviceInformation)
{
    connectionRestored();
    *m_cachedDeviceInformation = deviceInformation;
    emit deviceInformationChanged(m_cachedDeviceInformation);
    updateOnvifSystemInfo();
}

QVariantList OnvifDevice::systemInfo() const
{
    return m_systemInfo;
}

bool OnvifDevice::systemInfoLoading() const
{
    return m_systemInfoLoading;
}

QString OnvifDevice::systemInfoError() const
{
    return m_systemInfoError;
}

void OnvifDevice::setSystemInfo(const QVariantList& info, const QString& error)
{
    m_systemInfoTimeout->stop();
    m_systemInfo = info;
    m_systemInfoError = error;
    m_systemInfoLoading = false;
    emit systemInfoChanged();
}

void OnvifDevice::updateOnvifSystemInfo()
{
    if (isSofia()) {
        return;
    }
    const QList<QPair<QString, QString>> fields = {
        {QStringLiteral("manufacturer"), m_cachedDeviceInformation->manufacturer()},
        {QStringLiteral("model"), m_cachedDeviceInformation->model()},
        {QStringLiteral("firmwareVersion"), m_cachedDeviceInformation->firmwareVersion()},
        {QStringLiteral("serialNumber"), m_cachedDeviceInformation->serialNumber()},
        {QStringLiteral("hardwareId"), m_cachedDeviceInformation->hardwareId()},
    };
    QVariantList rows;
    for (const auto& [key, value] : fields) {
        if (!value.trimmed().isEmpty()) {
            rows.append(QVariantMap{{QStringLiteral("key"), key}, {QStringLiteral("value"), value.trimmed()}});
        }
    }
    // ONVIF cameras report it once while connecting; without a connection
    // there is nothing to show.
    setSystemInfo(rows, rows.isEmpty() ? QStringLiteral("not-connected") : QString());
}

void OnvifDevice::requestSystemInfo()
{
    if (!isSofia()) {
        updateOnvifSystemInfo();
        return;
    }
    if (!m_sofia) {
        setSystemInfo(QVariantList(), QStringLiteral("not-connected"));
        return;
    }
    m_systemInfoLoading = true;
    m_systemInfoError.clear();
    emit systemInfoChanged();
    m_systemInfoTimeout->start();
    m_sofia->requestSystemInfo();
}

QString OnvifDevice::deviceName() const
{
    return m_deviceName;
}

void OnvifDevice::setDeviceName(const QString& deviceName)
{
    if (m_deviceName != deviceName) {
        m_deviceName = deviceName;
        emit deviceNameChanged(m_deviceName);
    }
}

QString OnvifDevice::password() const
{
    return m_password;
}

void OnvifDevice::setPassword(const QString& password)
{
    if (m_password != password) {
        m_password = password;
        m_connection.setCredentials(m_userName, m_password);
        m_cachedSnapshotDownloader->setCredentials(m_userName, m_password);
        emit passwordChanged(m_password);
    }
}

bool OnvifDevice::isPanTiltSupported() const
{
    if (isSofia()) {
        return true; // Sofia PTZ cameras accept native OPPTZControl moves.
    }
    if (m_selectedMediaProfile.ptzNodeToken().isEmpty()) {
        return false;
    }
    const OnvifPtzService* ptzService = m_connection.getPtzService();
    if (!ptzService) {
        return false;
    }
    //TODO: Add a workaround for when relative move is not supported...
    //TODO: Add support for a absolute move; getStatus, then move to current pos + relative move
    if (ptzService->isRelativeMoveSupported(m_selectedMediaProfile)) {
        return true;
    }
    if (ptzService->isContinuousMoveSupported(m_selectedMediaProfile)) {
        return true;
    }
    return false;
}

bool OnvifDevice::isPtzHomeSupported() const
{
    const OnvifPtzService* ptzService = m_connection.getPtzService();
    if (ptzService) {
        return ptzService->isHomeSupported(m_selectedMediaProfile);
    }
    return false;
}

bool OnvifDevice::isZoomSupported() const
{
    if (isSofia()) {
        return true;
    }
    const OnvifPtzService* ptzService = m_connection.getPtzService();
    if (ptzService) {
        return ptzService->isRelativeZoomSupported(m_selectedMediaProfile);
    }
    return false;
}

QString OnvifDevice::userName() const
{
    return m_userName;
}

void OnvifDevice::setUserName(const QString& userName)
{
    if (m_userName != userName) {
        m_userName = userName;
        m_connection.setCredentials(m_userName, m_password);
        m_cachedSnapshotDownloader->setCredentials(m_userName, m_password);
        emit userNameChanged(m_userName);
    }
}

QString OnvifDevice::hostName() const
{
    return m_hostName;
}

void OnvifDevice::setHostName(const QString& hostName)
{
    if (m_hostName != hostName) {
        m_hostName = hostName;
        m_connection.setHostname(m_hostName);
        emit hostNameChanged(m_hostName);
    }
}


void OnvifDevice::ptzUp()
{
    ptzMove(0, 0.1f);
}

void OnvifDevice::ptzDown()
{
    ptzMove(0, -0.1f);
}

void OnvifDevice::ptzLeft()
{
    ptzMove(-0.1f, 0);
}

void OnvifDevice::ptzRight()
{
    ptzMove(0.1f, 0);
}

void OnvifDevice::sofiaPtz(const QString& command, bool hold)
{
    if (!m_sofia) {
        return;
    }
    m_sofiaLastPtz = command;
    m_ptzActive = true;
    m_sofia->ptzStart(command, 5);
    // On a click, auto-stop shortly after; on press-and-hold the UI sends
    // the Stop on release and the timer is only a lost-release safety net.
    m_ptzStopTimer.start(hold ? 15000 : 500);
}

void OnvifDevice::ptzMove(float xFraction, float yFraction)
{
    if (m_invertPan) {
        xFraction = -xFraction;
    }
    if (m_invertTilt) {
        yFraction = -yFraction;
    }
    if (isSofia()) {
        QString dir;
        if (yFraction > 0) {
            dir = QStringLiteral("DirectionUp");
        } else if (yFraction < 0) {
            dir = QStringLiteral("DirectionDown");
        } else if (xFraction > 0) {
            dir = QStringLiteral("DirectionRight");
        } else if (xFraction < 0) {
            dir = QStringLiteral("DirectionLeft");
        }
        if (!dir.isEmpty()) {
            sofiaPtz(dir);
        }
        return;
    }
    OnvifPtzService* ptzService = m_connection.getPtzService();
    Q_ASSERT(ptzService);
    if (ptzService->isRelativeMoveSupported(m_selectedMediaProfile) && !preferContinuousMove()) {
        ptzService->relativeMove(m_selectedMediaProfile, xFraction, yFraction);
    } else if (ptzService->isContinuousMoveSupported(m_selectedMediaProfile)) {
        ptzService->continuousMove(m_selectedMediaProfile, xFraction, yFraction);
        m_ptzActive = true;
        m_ptzStopTimer.start(500);
    }
}

void OnvifDevice::ptzStartMove(float xFraction, float yFraction)
{
    if (m_invertPan) {
        xFraction = -xFraction;
    }
    if (m_invertTilt) {
        yFraction = -yFraction;
    }
    if (isSofia()) {
        QString dir;
        if (yFraction > 0) {
            dir = QStringLiteral("DirectionUp");
        } else if (yFraction < 0) {
            dir = QStringLiteral("DirectionDown");
        } else if (xFraction > 0) {
            dir = QStringLiteral("DirectionRight");
        } else if (xFraction < 0) {
            dir = QStringLiteral("DirectionLeft");
        }
        if (!dir.isEmpty()) {
            sofiaPtz(dir, true);
        }
        return;
    }
    OnvifPtzService* ptzService = m_connection.getPtzService();
    Q_ASSERT(ptzService);
    if (ptzService->isContinuousMoveSupported(m_selectedMediaProfile)) {
        ptzService->continuousMove(m_selectedMediaProfile, xFraction, yFraction);
        m_ptzActive = true;
        m_ptzStopTimer.start(15000);
    } else if (ptzService->isRelativeMoveSupported(m_selectedMediaProfile)) {
        // No continuous support: a hold degrades to a single step.
        ptzService->relativeMove(m_selectedMediaProfile, xFraction, yFraction);
    }
}

void OnvifDevice::ptzStartZoom(float direction)
{
    if (isSofia()) {
        sofiaPtz(direction > 0 ? QStringLiteral("ZoomTile") : QStringLiteral("ZoomWide"), true);
        return;
    }
    // ONVIF has no continuous zoom wired up; a hold degrades to a single step.
    OnvifPtzService* ptzService = m_connection.getPtzService();
    Q_ASSERT(ptzService);
    ptzService->relativeZoom(m_selectedMediaProfile, direction > 0 ? 0.1f : -0.1f);
}

void OnvifDevice::ptzHome()
{
    if (isSofia()) {
        return; // Sofia home/preset not wired yet.
    }
    OnvifPtzService* ptzService = m_connection.getPtzService();
    Q_ASSERT(ptzService);
    ptzService->goToHome(m_selectedMediaProfile);
}

void OnvifDevice::ptzSaveHomePosition()
{
    if (isSofia()) {
        return;
    }
    OnvifPtzService* ptzService = m_connection.getPtzService();
    Q_ASSERT(ptzService);
    ptzService->saveHomePosition(m_selectedMediaProfile);
}

void OnvifDevice::ptzStop()
{
    m_ptzStopTimer.stop();
    if (!m_ptzActive) {
        return;
    }
    m_ptzActive = false;
    if (isSofia()) {
        if (m_sofia && !m_sofiaLastPtz.isEmpty()) {
            m_sofia->ptzStop(m_sofiaLastPtz);
        }
        return;
    }
    OnvifPtzService* ptzService = m_connection.getPtzService();
    if (ptzService) {
        ptzService->stopMovement(m_selectedMediaProfile);
    }
}

void OnvifDevice::ptzZoomIn()
{
    if (isSofia()) {
        sofiaPtz(QStringLiteral("ZoomTile")); // telephoto
        return;
    }
    OnvifPtzService* ptzService = m_connection.getPtzService();
    Q_ASSERT(ptzService);
    ptzService->relativeZoom(m_selectedMediaProfile, 0.1f);
}

void OnvifDevice::ptzZoomOut()
{
    if (isSofia()) {
        sofiaPtz(QStringLiteral("ZoomWide"));
        return;
    }
    OnvifPtzService* ptzService = m_connection.getPtzService();
    Q_ASSERT(ptzService);
    ptzService->relativeZoom(m_selectedMediaProfile, -0.1f);
}
