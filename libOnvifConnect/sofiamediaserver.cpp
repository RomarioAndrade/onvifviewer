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
#include "sofiamediaserver.h"
#include "sofiavideostream.h"
#include "sofiaconnection.h"
#include "matroskamuxer.h"

#include <QTcpServer>
#include <QTcpSocket>
#include <QHostAddress>
#include <QTimer>
#include <QDebug>

#include <algorithm>

static constexpr qint64 kSamplesPerMs = MatroskaMuxer::kAudioSampleRate / 1000;
// Without camera audio for this long, the audio track is filled with silence.
static constexpr qint64 kSilenceAfterMs = 300;
static constexpr int kSilenceTickMs = 100;
// Camera audio that runs this far behind the sample clock restarts it at the
// arrival time (a gap); audio this far ahead of real time is dropped.
static constexpr qint64 kAudioLateMs = 300;
static constexpr qint64 kAudioEarlyMs = 500;
static constexpr char kAlawSilence = char(0xD5);

SofiaMediaServer::SofiaMediaServer(QObject* parent) :
    QObject(parent),
    m_server(new QTcpServer(this)),
    m_stream(new SofiaVideoStream(this)),
    m_silenceTimer(new QTimer(this))
{
    m_silenceTimer->setInterval(kSilenceTickMs);
    connect(m_silenceTimer, &QTimer::timeout, this, &SofiaMediaServer::fillSilence);
    connect(m_server, &QTcpServer::newConnection, this, &SofiaMediaServer::onNewConnection);
    connect(m_stream, &SofiaVideoStream::videoFrame, this, &SofiaMediaServer::onVideoFrame);
    connect(m_stream, &SofiaVideoStream::audioFrame, this, &SofiaMediaServer::onAudioFrame);
    connect(m_stream, &SofiaVideoStream::codecChanged, this, &SofiaMediaServer::onCodecChanged);
    connect(m_stream, &SofiaVideoStream::errorOccurred, this, &SofiaMediaServer::onStreamError);
}

SofiaMediaServer::~SofiaMediaServer() = default;

void SofiaMediaServer::setHostname(const QString& hostname, quint16 port)
{
    m_stream->setHostname(hostname, port);
}

void SofiaMediaServer::setCredentials(const QString& username, const QString& password)
{
    m_stream->setCredentials(username, password);
}

void SofiaMediaServer::setStream(const QString& streamType)
{
    const QString type = streamType.isEmpty() ? QStringLiteral("Main") : streamType;
    if (type == m_stream->stream()) {
        return;
    }
    m_stream->setStream(type);
    if (m_upstreamRunning) {
        // Live switch: reopen the upstream on the new stream. Players keep
        // their header: the new key frames carry their own parameter sets, so
        // a size change decodes as is (a codec change drops the player, see
        // onVideoFrame). The clock keeps counting up so timestamps stay
        // monotonic.
        m_stream->stop();
        m_stream->start();
    }
}

void SofiaMediaServer::setControlConnection(SofiaConnection* control)
{
    if (m_control) {
        disconnect(m_control, &SofiaConnection::snapshotReady,
                   this, &SofiaMediaServer::onSnapshotReady);
    }
    m_control = control;
    if (m_control) {
        connect(m_control, &SofiaConnection::snapshotReady,
                this, &SofiaMediaServer::onSnapshotReady);
    }
}

QString SofiaMediaServer::start()
{
    if (!m_server->isListening()) {
        // Loopback only, ephemeral port: this endpoint is private to this host.
        if (!m_server->listen(QHostAddress::LocalHost, 0)) {
            return QString();
        }
    }
    return url();
}

void SofiaMediaServer::stop()
{
    m_server->close();
    stopUpstream();
    const auto clients = m_clients.keys();
    const auto snapshotClients = m_snapshotClients;
    m_clients.clear();
    m_snapshotClients.clear();
    for (QTcpSocket* c : clients) {
        c->disconnectFromHost();
    }
    for (QTcpSocket* c : snapshotClients) {
        c->disconnectFromHost();
    }
}

QString SofiaMediaServer::url() const
{
    if (!m_server->isListening()) {
        return QString();
    }
    return QStringLiteral("http://127.0.0.1:%1/").arg(m_server->serverPort());
}

QString SofiaMediaServer::snapshotUrl() const
{
    const QString base = url();
    return base.isEmpty() ? QString() : base + QStringLiteral("snapshot.jpg");
}

void SofiaMediaServer::startUpstreamIfNeeded()
{
    if (!m_upstreamRunning) {
        m_audioPos = -1;
        m_lastRealAudioMs = -1;
        m_stream->start();
        m_silenceTimer->start();
        m_upstreamRunning = true;
    }
}

void SofiaMediaServer::stopUpstream()
{
    m_stream->stop();
    m_silenceTimer->stop();
    m_upstreamRunning = false;
}

bool SofiaMediaServer::hasReadyClient() const
{
    for (const Client& c : m_clients) {
        if (c.ready) {
            return true;
        }
    }
    return false;
}

qint64 SofiaMediaServer::nowMs()
{
    if (!m_clock.isValid()) {
        m_clock.start();
    }
    return m_clock.elapsed();
}

void SofiaMediaServer::onNewConnection()
{
    while (QTcpSocket* client = m_server->nextPendingConnection()) {
        // Wait for the request line before routing: "/snapshot.jpg" is a still
        // image, anything else is the live Matroska stream.
        connect(client, &QTcpSocket::readyRead, this, &SofiaMediaServer::onClientReadyRead);
        connect(client, &QTcpSocket::disconnected, this, &SofiaMediaServer::onClientDisconnected);
    }
}

void SofiaMediaServer::onClientReadyRead()
{
    QTcpSocket* client = qobject_cast<QTcpSocket*>(sender());
    if (!client) {
        return;
    }
    const QByteArray head = client->peek(2048);
    const qsizetype eol = head.indexOf("\r\n");
    if (eol < 0) {
        return; // request line not complete yet
    }
    const QByteArray requestLine = head.left(eol);
    disconnect(client, &QTcpSocket::readyRead, this, &SofiaMediaServer::onClientReadyRead);
    client->readAll();

    if (requestLine.contains("/snapshot")) {
        if (m_control && m_control->isLoggedIn()) {
            m_snapshotClients.insert(client);
            m_control->requestSnapshot();
        } else {
            client->write("HTTP/1.0 503 Service Unavailable\r\n"
                          "Connection: close\r\n\r\n");
            client->disconnectFromHost();
        }
        return;
    }

    // Live stream: reply with a never-ending Matroska body. The stream
    // header follows with the next key frame.
    client->write("HTTP/1.0 200 OK\r\n"
                  "Content-Type: video/x-matroska\r\n"
                  "Cache-Control: no-cache\r\n"
                  "Connection: close\r\n\r\n");
    m_clients.insert(client, Client());
    startUpstreamIfNeeded();
}

void SofiaMediaServer::onSnapshotReady(const QByteArray& jpeg)
{
    if (m_snapshotClients.isEmpty() || jpeg.isEmpty()) {
        return;
    }
    const QByteArray resp = "HTTP/1.0 200 OK\r\n"
                            "Content-Type: image/jpeg\r\n"
                            "Content-Length: " + QByteArray::number(jpeg.size()) + "\r\n"
                            "Cache-Control: no-cache\r\n"
                            "Connection: close\r\n\r\n" + jpeg;
    for (QTcpSocket* c : std::as_const(m_snapshotClients)) {
        c->write(resp);
        c->disconnectFromHost();
    }
    m_snapshotClients.clear();
}

void SofiaMediaServer::onClientDisconnected()
{
    QTcpSocket* client = qobject_cast<QTcpSocket*>(sender());
    if (!client) {
        return;
    }
    const bool wasLive = m_clients.remove(client);
    m_snapshotClients.remove(client);
    client->deleteLater();
    if (wasLive && m_clients.isEmpty()) {
        stopUpstream();
    }
}

// The camera side of the video failed (closed, unreachable, login refused).
// Hang up on the players instead of leaving them waiting for data that will
// not come: they then report the loss at once and reconnect, which also
// opens a fresh upstream.
void SofiaMediaServer::onStreamError(const QString& error)
{
    qWarning() << "Sofia video stream error:" << error;
    stopUpstream();
    const auto clients = m_clients.keys();
    for (QTcpSocket* c : clients) {
        c->disconnectFromHost();
    }
}

void SofiaMediaServer::onCodecChanged(const QString& codec)
{
    m_codec = codec;
}

void SofiaMediaServer::onVideoFrame(const QByteArray& nal, bool keyFrame)
{
    if (m_clients.isEmpty()) {
        return;
    }
    // Frames that arrive together (one TCP read) would share a millisecond;
    // a decoder needs strictly increasing timestamps.
    m_lastVideoMs = qMax(nowMs(), m_lastVideoMs + 1);
    const quint64 timeMs = quint64(m_lastVideoMs);

    // Built at most once per frame, shared by every client.
    MatroskaMuxer::Header header;
    bool haveHeader = false;
    QByteArray blocks[2]; // [lengthPrefixed]
    auto block = [&](bool lengthPrefixed) -> const QByteArray& {
        QByteArray& b = blocks[lengthPrefixed ? 1 : 0];
        if (b.isEmpty()) {
            b = MatroskaMuxer::videoBlock(nal, keyFrame, timeMs, lengthPrefixed);
        }
        return b;
    };

    // Writing can fail and disconnect a socket synchronously, which would
    // edit m_clients under the loop: collect first, write after.
    QList<QTcpSocket*> drop;
    for (auto it = m_clients.begin(); it != m_clients.end(); ++it) {
        Client& c = it.value();
        if (!c.ready) {
            // A key frame is a clean entry point: start this player's stream
            // with a header built from its parameter sets.
            if (!keyFrame) {
                continue;
            }
            if (!haveHeader) {
                header = MatroskaMuxer::header(m_codec, nal, m_stream->frameWidth(),
                                               m_stream->frameHeight());
                haveHeader = true;
            }
            it.key()->write(header.bytes);
            c.ready = true;
            c.lengthPrefixed = header.lengthPrefixed;
            c.codec = m_codec;
        } else if (c.codec != m_codec) {
            // The stream switched to another codec, which a running Matroska
            // stream cannot announce: hang up so the player reconnects.
            drop.append(it.key());
            continue;
        }
        it.key()->write(block(c.lengthPrefixed));
    }
    for (QTcpSocket* c : std::as_const(drop)) {
        m_clients.remove(c);
        c->disconnectFromHost();
    }
    if (!drop.isEmpty() && m_clients.isEmpty()) {
        stopUpstream();
    }
}

void SofiaMediaServer::writeAudio(const QByteArray& alawSamples)
{
    const QByteArray block =
        MatroskaMuxer::audioBlock(alawSamples, quint64(m_audioPos / kSamplesPerMs));
    m_audioPos += alawSamples.size();
    for (auto it = m_clients.cbegin(); it != m_clients.cend(); ++it) {
        if (it.value().ready) {
            it.key()->write(block);
        }
    }
}

void SofiaMediaServer::onAudioFrame(const QByteArray& alawSamples)
{
    const qint64 now = nowMs();
    m_lastRealAudioMs = now;
    if (alawSamples.isEmpty() || !hasReadyClient()) {
        return;
    }
    // The frame was captured just before it arrived.
    const qint64 nowPos = now * kSamplesPerMs;
    const qint64 framePos = nowPos - alawSamples.size();
    if (m_audioPos < 0 || framePos > m_audioPos + kAudioLateMs * kSamplesPerMs) {
        m_audioPos = std::max({framePos, m_audioPos, qint64(0)});
    } else if (m_audioPos > nowPos + kAudioEarlyMs * kSamplesPerMs) {
        return; // faster than real time: not 8 kHz after all, or a burst
    }
    writeAudio(alawSamples);
}

void SofiaMediaServer::fillSilence()
{
    if (!hasReadyClient()) {
        return;
    }
    const qint64 now = nowMs();
    if (m_lastRealAudioMs >= 0 && now - m_lastRealAudioMs < kSilenceAfterMs) {
        return; // the camera sends audio
    }
    const qint64 nowPos = now * kSamplesPerMs;
    if (m_audioPos < 0 || nowPos - m_audioPos > 1000 * kSamplesPerMs) {
        // Start (or restart after a stall) one tick behind real time.
        m_audioPos = std::max({m_audioPos, nowPos - kSilenceTickMs * kSamplesPerMs, qint64(0)});
    }
    if (nowPos > m_audioPos) {
        writeAudio(QByteArray(nowPos - m_audioPos, kAlawSilence));
    }
}
