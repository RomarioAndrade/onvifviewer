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

// Bridges a native Sofia stream into the app's existing URL-based player:
// pulls H.264/H.265 access units and G.711 audio from SofiaVideoStream, muxes
// them to a live Matroska stream, and serves it over a loopback HTTP
// endpoint. The Sofia device simply points its stream URL at url(), reusing
// the normal media pipeline. The upstream Sofia connection is opened on the
// first client and closed when the last one leaves; late joiners are held
// until the next key frame, which also supplies their stream header.
#ifndef SOFIAMEDIASERVER_H
#define SOFIAMEDIASERVER_H

#include <QElapsedTimer>
#include <QHash>
#include <QObject>
#include <QSet>

class QTcpServer;
class QTcpSocket;
class QTimer;
class SofiaVideoStream;
class SofiaConnection;

class SofiaMediaServer : public QObject
{
    Q_OBJECT
public:
    explicit SofiaMediaServer(QObject* parent = nullptr);
    ~SofiaMediaServer() override;

    void setHostname(const QString& hostname, quint16 port = 34567);
    void setCredentials(const QString& username, const QString& password);
    void setStream(const QString& streamType);
    // Existing control connection used to fetch OPSNAP still images. Not owned.
    void setControlConnection(SofiaConnection* control);

    // Begin listening on loopback. Returns the local URL to feed the player, or
    // an empty string if it could not bind.
    QString start();
    void stop();
    QString url() const;          // http://127.0.0.1:PORT/  (Matroska video + audio)
    QString snapshotUrl() const;  // http://127.0.0.1:PORT/snapshot.jpg

private slots:
    void onNewConnection();
    void onClientReadyRead();
    void onClientDisconnected();
    void onVideoFrame(const QByteArray& nal, bool keyFrame);
    void onAudioFrame(const QByteArray& alawSamples);
    void fillSilence();
    void onCodecChanged(const QString& codec);
    void onStreamError(const QString& error);
    void onSnapshotReady(const QByteArray& jpeg);

private:
    struct Client {
        bool ready = false;          // has received the header and a key frame
        bool lengthPrefixed = false; // video NAL framing announced in its header
        QString codec;               // video codec announced in its header
    };

    void startUpstreamIfNeeded();
    void stopUpstream();
    bool hasReadyClient() const;
    qint64 nowMs();
    void writeAudio(const QByteArray& alawSamples);

    QTcpServer* m_server = nullptr;
    SofiaVideoStream* m_stream = nullptr;
    SofiaConnection* m_control = nullptr; // not owned; for OPSNAP snapshots
    QHash<QTcpSocket*, Client> m_clients; // connected players
    QSet<QTcpSocket*> m_snapshotClients;  // pending /snapshot.jpg requests
    QString m_codec = QStringLiteral("h264");
    // Timestamps come from the arrival clock, not the camera's advertised
    // fps: VBR cameras lie about the rate, and a wrong pace makes the player
    // drift (growing delay or constant rebuffering). The clock keeps running
    // across upstream restarts so the timeline stays monotonic.
    QElapsedTimer m_clock;
    qint64 m_lastVideoMs = -1;
    // Audio runs on a sample clock (8 kHz) anchored to the arrival clock, so
    // the blocks are gapless. When the camera sends no audio (no microphone,
    // audio disabled) the track is filled with silence: a player that has
    // the audio track selected would otherwise wait for it.
    QTimer* m_silenceTimer = nullptr;
    qint64 m_audioPos = -1;        // next audio sample position, -1 = unset
    qint64 m_lastRealAudioMs = -1; // arrival of the last camera audio
    bool m_upstreamRunning = false;
};

#endif // SOFIAMEDIASERVER_H
