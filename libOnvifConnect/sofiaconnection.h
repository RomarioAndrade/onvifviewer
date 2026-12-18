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

// Native XiongMai / "Sofia" (DVRIP, TCP 34567) control connection. Speaks the
// proprietary NETsurveillance/XMeye protocol used by cameras that expose no
// (working) ONVIF. Protocol reverse-engineered with OpenIPC/python-dvr as the
// reference. This class covers the control plane (login, keep-alive, PTZ); the
// native video stream (OPMonitor) is handled separately.
#ifndef SOFIACONNECTION_H
#define SOFIACONNECTION_H

#include <QObject>
#include <QAbstractSocket>
#include <QElapsedTimer>
#include <QJsonObject>

class QTcpSocket;
class QTimer;

class SofiaConnection : public QObject
{
    Q_OBJECT
public:
    explicit SofiaConnection(QObject* parent = nullptr);
    ~SofiaConnection() override;

    void setHostname(const QString& hostname, quint16 port = 34567);
    void setCredentials(const QString& username, const QString& password);

    void connectToDevice();
    void disconnectFromDevice();

    bool isLoggedIn() const;
    int channelCount() const;
    QString errorString() const;
    // Whether the current error is worth retrying on its own: true for network
    // failures (unreachable, closed, no answer), false for a rejected login,
    // where retrying would only risk locking the account.
    bool isErrorRetryable() const;
    // How often a keep-alive is sent once logged in (default 10 s). Three
    // intervals and a half without any data from the camera count as a lost
    // connection.
    void setKeepAliveInterval(int msecs);

    // Native PTZ (OPPTZControl). command is e.g. "DirectionUp"/"DirectionDown"/
    // "DirectionLeft"/"DirectionRight"/"ZoomTile"/"ZoomWide". ptzStart begins a
    // continuous move; ptzStop ends it (same command, Step 0).
    void ptzStart(const QString& command, int step = 5, int channel = 0);
    void ptzStop(const QString& command, int channel = 0);

    // Request a still image (OPSNAP); the JPEG arrives via snapshotReady().
    void requestSnapshot(int channel = 0);

    // Request the device's SystemInfo (firmware, build time, hardware, serial
    // number, channel counts, ...). The reply arrives via systemInfoReady() or
    // systemInfoFailed(). If the login is still in progress the request is
    // sent once it completes.
    void requestSystemInfo();

    // The Sofia password hash (MD5 folded into the XM 62-char alphabet).
    static QString sofiaHash(const QString& password);

signals:
    void loggedIn();
    void loginFailed(int ret);
    void snapshotReady(const QByteArray& jpeg);
    void systemInfoReady(const QJsonObject& systemInfo);
    void systemInfoFailed(const QString& reason);
    void disconnected();
    void errorStringChanged(const QString& errorString);

private slots:
    void onConnected();
    void onReadyRead();
    void onSocketError(QAbstractSocket::SocketError error);
    void sendKeepAlive();

private:
    void sendCommand(quint16 msgId, const QByteArray& jsonPayload);
    void sendPtz(const QString& command, int step, int preset, int channel);
    void handlePacket(quint16 msgId, quint32 session, const QByteArray& payload);
    QByteArray sessionHex() const;
    void setErrorString(const QString& error, bool retryable = true);
    void connectionLost(const QString& reason);
    void sendSystemInfoRequest();
    void failPendingSystemInfo(const QString& reason);

    QTcpSocket* m_socket = nullptr;
    QTimer* m_keepAliveTimer = nullptr;
    // Gives up on a connection attempt that gets no answer at all (a camera
    // that is off on a routed network would otherwise take ~2 minutes).
    QTimer* m_connectTimer = nullptr;
    // Time since the camera last sent anything. It answers every keep-alive,
    // so a long silence means the link is gone even though TCP has not
    // noticed yet (a pulled cable or a power cut sends no FIN).
    QElapsedTimer m_lastReceived;
    bool m_errorRetryable = true;
    QString m_hostname;
    quint16 m_port = 34567;
    QString m_username = QStringLiteral("admin");
    QString m_password;
    quint32 m_session = 0;
    quint32 m_sequence = 0;
    int m_channelCount = 1;
    bool m_loggedIn = false;
    bool m_systemInfoPending = false;
    QByteArray m_readBuffer;
    QString m_errorString;
};

#endif // SOFIACONNECTION_H
