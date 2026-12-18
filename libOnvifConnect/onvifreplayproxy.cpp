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
#include "onvifreplayproxy.h"

#include <QDebug>
#include <QHostAddress>
#include <QList>
#include <QPointer>
#include <QTcpServer>
#include <QTcpSocket>

namespace {
// A request head larger than this is not RTSP; drop the connection.
constexpr int c_maxHeadSize = 64 * 1024;

bool startsWithHeader(const QByteArray& line, const char* name)
{
    const size_t length = qstrlen(name);
    const qsizetype size = qsizetype(length);
    return line.size() > size && line.at(size) == ':'
            && qstrnicmp(line.constData(), name, length) == 0;
}

QByteArray headerValue(const QByteArray& line)
{
    return line.mid(line.indexOf(':') + 1).trimmed();
}
}

// One relayed client connection and its connection to the camera.
class OnvifReplayProxySession : public QObject
{
public:
    OnvifReplayProxySession(QTcpSocket* client, OnvifReplayProxy* proxy) :
        QObject(proxy),
        m_proxy(proxy),
        m_client(client),
        m_upstream(new QTcpSocket(this))
    {
        client->setParent(this);
        client->setSocketOption(QAbstractSocket::LowDelayOption, 1);
        m_upstream->setSocketOption(QAbstractSocket::LowDelayOption, 1);

        connect(client, &QTcpSocket::readyRead, this, &OnvifReplayProxySession::forwardFromClient);
        connect(client, &QTcpSocket::disconnected, this, &OnvifReplayProxySession::close);
        connect(m_upstream, &QTcpSocket::connected, this, &OnvifReplayProxySession::forwardFromClient);
        connect(m_upstream, &QTcpSocket::readyRead, this, [this]() {
            m_receivedFromUpstream = true;
            m_client->write(m_upstream->readAll());
        });
        connect(m_upstream, &QTcpSocket::disconnected, this, &OnvifReplayProxySession::close);
        connect(m_upstream, &QTcpSocket::errorOccurred, this, [this](QAbstractSocket::SocketError error) {
            // The camera closing a finished stream is not an error.
            if (error != QAbstractSocket::RemoteHostClosedError || !m_receivedFromUpstream) {
                emit m_proxy->relayError(m_upstream->errorString());
            }
            close();
        });

        const QUrl upstream = proxy->m_upstream;
        m_upstream->connectToHost(upstream.host(), quint16(upstream.port(554)));
    }

private:
    void forwardFromClient()
    {
        m_buffer += m_client->readAll();
        if (m_upstream->state() != QAbstractSocket::ConnectedState) {
            return; // sent once the camera has accepted the connection
        }
        while (!m_buffer.isEmpty()) {
            if (m_buffer.at(0) == '$') {
                // Interleaved RTP/RTCP: '$', channel, 16-bit length, data.
                if (m_buffer.size() < 4) {
                    return;
                }
                const int length = 4 + ((quint8(m_buffer.at(2)) << 8) | quint8(m_buffer.at(3)));
                if (m_buffer.size() < length) {
                    return;
                }
                m_upstream->write(m_buffer.left(length));
                m_buffer.remove(0, length);
                continue;
            }
            const qsizetype headEnd = m_buffer.indexOf("\r\n\r\n");
            if (headEnd < 0) {
                if (m_buffer.size() > c_maxHeadSize) {
                    close();
                }
                return;
            }
            const QByteArray head = m_buffer.left(headEnd + 4);
            int bodyLength = 0;
            for (const QByteArray& line : head.split('\n')) {
                if (startsWithHeader(line.trimmed(), "Content-Length")) {
                    bodyLength = qMax(0, headerValue(line).toInt());
                }
            }
            if (m_buffer.size() < head.size() + bodyLength) {
                return;
            }
            m_upstream->write(OnvifReplayProxy::rewriteRequest(
                head, m_proxy->m_startTime, m_proxy->m_endTime, m_proxy->m_fastTransfer));
            m_upstream->write(m_buffer.mid(head.size(), bodyLength));
            m_buffer.remove(0, head.size() + bodyLength);
        }
    }

    void close()
    {
        if (m_closing) {
            return;
        }
        m_closing = true;
        // Hand over what is still buffered before closing.
        if (m_upstream->state() == QAbstractSocket::ConnectedState && m_upstream->bytesAvailable() > 0) {
            m_client->write(m_upstream->readAll());
        }
        m_client->disconnectFromHost();
        m_upstream->disconnectFromHost();
        deleteLater();
    }

    OnvifReplayProxy* m_proxy;
    QTcpSocket* m_client;
    QTcpSocket* m_upstream;
    QByteArray m_buffer;
    bool m_receivedFromUpstream = false;
    bool m_closing = false;
};

OnvifReplayProxy::OnvifReplayProxy(QObject* parent) : QObject(parent)
{
}

OnvifReplayProxy::~OnvifReplayProxy() = default;

QUrl OnvifReplayProxy::start(const QUrl& replayUri)
{
    if (!replayUri.isValid() || replayUri.host().isEmpty()
            || replayUri.scheme().compare(QLatin1String("rtsp"), Qt::CaseInsensitive) != 0) {
        qWarning() << "OnvifReplayProxy: not an RTSP URI:" << replayUri.toDisplayString();
        return QUrl();
    }
    m_upstream = replayUri;
    if (!m_server) {
        m_server = new QTcpServer(this);
        connect(m_server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* client = m_server->nextPendingConnection()) {
                new OnvifReplayProxySession(client, this);
            }
        });
    }
    if (!m_server->isListening() && !m_server->listen(QHostAddress::LocalHost)) {
        qWarning() << "OnvifReplayProxy: cannot listen:" << m_server->errorString();
        return QUrl();
    }
    m_localUrl = replayUri;
    m_localUrl.setHost(QStringLiteral("127.0.0.1"));
    m_localUrl.setPort(m_server->serverPort());
    return m_localUrl;
}

void OnvifReplayProxy::stop()
{
    if (m_server) {
        m_server->close();
    }
    const QObjectList children = this->children();
    for (QObject* child : children) {
        if (auto* session = dynamic_cast<OnvifReplayProxySession*>(child)) {
            delete session;
        }
    }
    m_localUrl.clear();
}

QByteArray OnvifReplayProxy::clockTime(const QDateTime& utc)
{
    const QDateTime time = utc.toUTC();
    QString text = time.toString(QStringLiteral("yyyyMMdd'T'HHmmss"));
    if (const int ms = time.time().msec()) {
        text += QStringLiteral(".%1").arg(ms, 3, 10, QLatin1Char('0'));
    }
    return text.toLatin1() + 'Z';
}

double OnvifReplayProxy::parseNpt(const QByteArray& npt)
{
    const QByteArray value = npt.trimmed();
    if (value.isEmpty()) {
        return -1;
    }
    // npt-sec ("12.5") or npt-hhmmss ("1:02:03.5").
    const QList<QByteArray> parts = value.split(':');
    if (parts.size() != 1 && parts.size() != 3) {
        return -1;
    }
    double seconds = 0;
    for (const QByteArray& part : parts) {
        bool ok = false;
        const double number = part.toDouble(&ok);
        if (!ok || number < 0) {
            return -1;
        }
        seconds = seconds * 60 + number;
    }
    return seconds;
}

QByteArray OnvifReplayProxy::rewriteRequest(const QByteArray& head, const QDateTime& startUtc,
                                            const QDateTime& endUtc, bool fastTransfer)
{
    QList<QByteArray> lines = head.split('\n');
    for (QByteArray& line : lines) {
        if (line.endsWith('\r')) {
            line.chop(1);
        }
    }
    while (!lines.isEmpty() && lines.last().isEmpty()) {
        lines.removeLast();
    }
    if (lines.isEmpty()) {
        return head;
    }
    const QByteArray method = lines.first().left(lines.first().indexOf(' ')).toUpper();
    const bool isPlay = method == "PLAY";
    if (method != "DESCRIBE" && method != "SETUP" && !isPlay) {
        return head;
    }

    bool hasRequire = false;
    bool hasRateControl = false;
    for (int i = 1; i < lines.size(); ++i) {
        QByteArray& line = lines[i];
        if (startsWithHeader(line, "Require")) {
            if (!headerValue(line).contains("onvif-replay")) {
                line += ", onvif-replay";
            }
            hasRequire = true;
        } else if (startsWithHeader(line, "Rate-Control")) {
            hasRateControl = true;
        } else if (isPlay && startUtc.isValid() && startsWithHeader(line, "Range")) {
            const QByteArray range = headerValue(line);
            if (!range.startsWith("npt=")) {
                continue;
            }
            const QByteArray from = range.mid(4, range.indexOf('-') - 4);
            const double offset = from == "now" ? 0 : parseNpt(from);
            if (offset < 0) {
                continue;
            }
            QByteArray clock = "Range: clock=" + clockTime(startUtc.addMSecs(qint64(offset * 1000))) + '-';
            if (endUtc.isValid()) {
                clock += clockTime(endUtc);
            }
            line = clock;
        }
    }
    if (!hasRequire) {
        lines.append("Require: onvif-replay");
    }
    if (isPlay && fastTransfer && !hasRateControl) {
        lines.append("Rate-Control: no");
    }
    return lines.join("\r\n") + "\r\n\r\n";
}
