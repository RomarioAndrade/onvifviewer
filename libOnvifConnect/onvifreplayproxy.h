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
#ifndef ONVIFREPLAYPROXY_H
#define ONVIFREPLAYPROXY_H

#include "onvifconnect_export.h"
#include <QByteArray>
#include <QDateTime>
#include <QObject>
#include <QUrl>

class QTcpServer;

// Plays back a recording from an ONVIF replay URI (Profile G) through a local
// RTSP relay. Replay needs two things a plain RTSP client (ffmpeg, so mpv and
// Qt Multimedia) does not send: the "Require: onvif-replay" header, and a
// PLAY Range in absolute time ("clock=20261218T101500Z-") rather than the
// stream-relative "npt=". The relay listens on 127.0.0.1, forwards each
// client connection to the camera and rewrites those requests on the way:
// npt=X becomes clock=startTime+X, so seeking in the player seeks in the
// recording. Everything else, including authentication and the interleaved
// RTP/RTCP data of RTSP over TCP, passes through unchanged. Clients must use
// RTSP over TCP.
class ONVIFCONNECT_EXPORT OnvifReplayProxy : public QObject
{
    Q_OBJECT
public:
    explicit OnvifReplayProxy(QObject* parent = nullptr);
    ~OnvifReplayProxy() override;

    // Starts relaying to `replayUri`. Returns the local URL to open instead:
    // the same path, query and credentials on 127.0.0.1. Empty on failure.
    // Calling it again switches to the new URI for later connections.
    QUrl start(const QUrl& replayUri);
    // Closes the listening socket and every relayed connection.
    void stop();
    QUrl localUrl() const { return m_localUrl; }

    // Where playback starts (UTC); applies to the next PLAY. Without it the
    // client's npt Range is passed on untouched.
    void setStartTime(const QDateTime& startUtc) { m_startTime = startUtc; }
    QDateTime startTime() const { return m_startTime; }
    // Optional end of the range (UTC): the camera stops sending there.
    void setEndTime(const QDateTime& endUtc) { m_endTime = endUtc; }
    // Asks the camera to send as fast as it can ("Rate-Control: no") instead
    // of in real time; for downloading rather than watching.
    void setFastTransfer(bool fast) { m_fastTransfer = fast; }

    // Exposed for tests. Rewrites one RTSP request head (request line and
    // headers, ending with an empty line) as described above.
    static QByteArray rewriteRequest(const QByteArray& head, const QDateTime& startUtc,
                                     const QDateTime& endUtc, bool fastTransfer);
    // The RTSP absolute time of `utc`, e.g. "20261218T101500.250Z".
    static QByteArray clockTime(const QDateTime& utc);
    // Seconds of an npt time ("12.5", "1:02:03.5"); -1 if it is not one.
    static double parseNpt(const QByteArray& npt);

signals:
    // The camera could not be reached or dropped a relayed connection early.
    void relayError(const QString& errorString);

private:
    friend class OnvifReplayProxySession;
    QTcpServer* m_server = nullptr;
    QUrl m_upstream;
    QUrl m_localUrl;
    QDateTime m_startTime;
    QDateTime m_endTime;
    bool m_fastTransfer = false;
};

#endif // ONVIFREPLAYPROXY_H
