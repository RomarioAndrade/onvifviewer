/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "sofiaconnection.h"

#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>
#include <QtEndian>

namespace {

/** Minimal DVRIP (port 34567) device: answers login and SystemInfo. */
class FakeSofiaCamera : public QObject
{
public:
    explicit FakeSofiaCamera(int systemInfoRet = 100)
        : m_systemInfoRet(systemInfoRet)
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { onReadyRead(socket); });
            }
        });
        QVERIFY(server.listen(QHostAddress::LocalHost));
    }

    quint16 port() const { return server.serverPort(); }

    QStringList requests;
    bool delayLoginReply = false;
    QTcpSocket* pendingLoginSocket = nullptr;
    // Reply to keep-alives (a real camera does); false simulates a link that
    // died without closing the TCP connection.
    bool answerKeepAlive = true;
    // Ret code of the login reply; 100 accepts, 203 is a wrong password.
    int loginRet = 100;

    // Drops every client connection, like a camera that reboots.
    void closeConnections()
    {
        const auto sockets = server.findChildren<QTcpSocket*>();
        for (QTcpSocket* socket : sockets) {
            socket->close();
        }
    }

    void sendLoginReply(QTcpSocket* socket)
    {
        send(socket, 1001, QJsonObject{{QStringLiteral("AliveInterval"), 20},
                                       {QStringLiteral("ChannelNum"), 1},
                                       {QStringLiteral("Ret"), loginRet},
                                       {QStringLiteral("SessionID"), QStringLiteral("0x0000001A")}});
    }

private:
    void send(QTcpSocket* socket, quint16 msgId, const QJsonObject& body)
    {
        const QByteArray json = QJsonDocument(body).toJson(QJsonDocument::Compact) + QByteArray("\n\0", 2);
        QByteArray header(20, '\0');
        header[0] = static_cast<char>(0xFF);
        header[1] = 0x01;
        qToLittleEndian<quint32>(0x1A, header.data() + 4);
        qToLittleEndian<quint16>(msgId, header.data() + 14);
        qToLittleEndian<quint32>(static_cast<quint32>(json.size()), header.data() + 16);
        socket->write(header + json);
    }

    void onReadyRead(QTcpSocket* socket)
    {
        m_buffer += socket->readAll();
        while (m_buffer.size() >= 20) {
            const auto* h = reinterpret_cast<const uchar*>(m_buffer.constData());
            const quint16 msgId = qFromLittleEndian<quint16>(h + 14);
            const quint32 length = qFromLittleEndian<quint32>(h + 16);
            if (m_buffer.size() < 20 + static_cast<qsizetype>(length)) {
                return;
            }
            const QByteArray payload = m_buffer.mid(20, length);
            m_buffer.remove(0, 20 + length);
            const QJsonObject request = QJsonDocument::fromJson(payload.left(payload.indexOf('\n'))).object();

            if (msgId == 1000) {
                requests << QStringLiteral("login");
                if (delayLoginReply) {
                    pendingLoginSocket = socket;
                } else {
                    sendLoginReply(socket);
                }
            } else if (msgId == 1020) {
                requests << QStringLiteral("SystemInfo:") + request.value(QStringLiteral("SessionID")).toString();
                QJsonObject reply{{QStringLiteral("Name"), QStringLiteral("SystemInfo")},
                                  {QStringLiteral("Ret"), m_systemInfoRet},
                                  {QStringLiteral("SessionID"), QStringLiteral("0x0000001A")}};
                if (m_systemInfoRet == 100) {
                    reply.insert(QStringLiteral("SystemInfo"), QJsonObject{
                        {QStringLiteral("SoftWareVersion"), QStringLiteral("V5.00.R02.000529B2.10010.040600.0020000")},
                        {QStringLiteral("BuildTime"), QStringLiteral("2020-01-08 11:05:18")},
                        {QStringLiteral("HardWare"), QStringLiteral("HI3516EV300_85H50AI")},
                        {QStringLiteral("DeviceRunTime"), QStringLiteral("0x0001F532")},
                        {QStringLiteral("VideoInChannel"), 1},
                    });
                }
                send(socket, 1021, reply);
            } else if (msgId == 1006) {
                requests << QStringLiteral("KeepAlive");
                if (answerKeepAlive) {
                    send(socket, 1007, QJsonObject{{QStringLiteral("Name"), QStringLiteral("KeepAlive")},
                                                   {QStringLiteral("Ret"), 100},
                                                   {QStringLiteral("SessionID"), QStringLiteral("0x0000001A")}});
                }
            } else if (msgId == 1400) {
                requests << QStringLiteral("PTZ");
                // A fixed camera refuses PTZ.
                send(socket, 1401, QJsonObject{{QStringLiteral("Name"), QStringLiteral("OPPTZControl")},
                                               {QStringLiteral("Ret"), 103},
                                               {QStringLiteral("SessionID"), QStringLiteral("0x0000001A")}});
            } else {
                requests << QStringLiteral("other:%1").arg(msgId);
            }
        }
    }

    QTcpServer server;
    QByteArray m_buffer;
    int m_systemInfoRet;
};

} // namespace

class SofiaConnectionTest : public QObject
{
    Q_OBJECT
private slots:
    void systemInfo();
    void systemInfoRequestedBeforeLogin();
    void systemInfoFailureDoesNotSetError();
    void systemInfoFailsWhenUnreachable();
    void answeredKeepAliveKeepsConnection();
    void silentCameraIsDetected();
    void closedConnectionIsRetryable();
    void rejectedLoginIsNotRetryable();
    void refusedCommandIsNotAConnectionError();
    void loginClearsPreviousError();
    void repeatedFailureIsReportedAgain();
};

void SofiaConnectionTest::systemInfo()
{
    FakeSofiaCamera camera;
    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    connection.setCredentials(QStringLiteral("admin"), QString());
    QSignalSpy loggedIn(&connection, &SofiaConnection::loggedIn);
    connection.connectToDevice();
    QVERIFY(loggedIn.wait(5000));

    QSignalSpy ready(&connection, &SofiaConnection::systemInfoReady);
    connection.requestSystemInfo();
    QVERIFY(ready.wait(5000));
    const QJsonObject info = ready.first().first().toJsonObject();
    QCOMPARE(info.value(QStringLiteral("HardWare")).toString(), QStringLiteral("HI3516EV300_85H50AI"));
    QCOMPARE(info.value(QStringLiteral("VideoInChannel")).toInt(), 1);
    // The request carries the session from the login reply.
    QVERIFY(camera.requests.contains(QStringLiteral("SystemInfo:0x0000001A")));
}

void SofiaConnectionTest::systemInfoRequestedBeforeLogin()
{
    FakeSofiaCamera camera;
    camera.delayLoginReply = true;
    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy ready(&connection, &SofiaConnection::systemInfoReady);
    connection.connectToDevice();
    connection.requestSystemInfo();
    QTRY_VERIFY(camera.pendingLoginSocket != nullptr);
    QVERIFY(!camera.requests.join(u',').contains(QStringLiteral("SystemInfo")));

    camera.sendLoginReply(camera.pendingLoginSocket);
    QVERIFY(ready.wait(5000));
}

void SofiaConnectionTest::systemInfoFailureDoesNotSetError()
{
    FakeSofiaCamera camera(/*systemInfoRet=*/ 103);
    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy loggedIn(&connection, &SofiaConnection::loggedIn);
    connection.connectToDevice();
    QVERIFY(loggedIn.wait(5000));

    QSignalSpy failed(&connection, &SofiaConnection::systemInfoFailed);
    connection.requestSystemInfo();
    QVERIFY(failed.wait(5000));
    QVERIFY(failed.first().first().toString().contains(QStringLiteral("103")));
    // Video keeps working without SystemInfo: the camera must not look broken.
    QVERIFY(connection.errorString().isEmpty());
}

void SofiaConnectionTest::systemInfoFailsWhenUnreachable()
{
    QTcpServer placeholder;
    QVERIFY(placeholder.listen(QHostAddress::LocalHost));
    const quint16 port = placeholder.serverPort();
    placeholder.close();

    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), port);
    QSignalSpy failed(&connection, &SofiaConnection::systemInfoFailed);
    connection.connectToDevice();
    connection.requestSystemInfo();
    QVERIFY(failed.wait(5000));
}

void SofiaConnectionTest::answeredKeepAliveKeepsConnection()
{
    FakeSofiaCamera camera;
    SofiaConnection connection;
    connection.setKeepAliveInterval(100);
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy loggedIn(&connection, &SofiaConnection::loggedIn);
    connection.connectToDevice();
    QVERIFY(loggedIn.wait(5000));

    // Well past the silence limit (350 ms): every keep-alive was answered.
    QTest::qWait(1000);
    QVERIFY(camera.requests.count(QStringLiteral("KeepAlive")) >= 5);
    QVERIFY(connection.isLoggedIn());
    QVERIFY(connection.errorString().isEmpty());
}

void SofiaConnectionTest::silentCameraIsDetected()
{
    FakeSofiaCamera camera;
    camera.answerKeepAlive = false;
    SofiaConnection connection;
    connection.setKeepAliveInterval(100);
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy loggedIn(&connection, &SofiaConnection::loggedIn);
    connection.connectToDevice();
    QVERIFY(loggedIn.wait(5000));

    // The TCP connection stays open, but nothing comes back.
    QTRY_VERIFY_WITH_TIMEOUT(!connection.errorString().isEmpty(), 3000);
    QVERIFY(!connection.isLoggedIn());
    QVERIFY(connection.isErrorRetryable());
}

void SofiaConnectionTest::closedConnectionIsRetryable()
{
    FakeSofiaCamera camera;
    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy loggedIn(&connection, &SofiaConnection::loggedIn);
    QSignalSpy disconnected(&connection, &SofiaConnection::disconnected);
    connection.connectToDevice();
    QVERIFY(loggedIn.wait(5000));

    camera.closeConnections();
    QVERIFY(disconnected.wait(5000));
    QTRY_VERIFY(!connection.errorString().isEmpty());
    QVERIFY(connection.isErrorRetryable());
}

void SofiaConnectionTest::rejectedLoginIsNotRetryable()
{
    FakeSofiaCamera camera;
    camera.loginRet = 203;
    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy loginFailed(&connection, &SofiaConnection::loginFailed);
    connection.connectToDevice();
    QVERIFY(loginFailed.wait(5000));
    QVERIFY(connection.errorString().contains(QStringLiteral("203")));
    // Retrying a wrong password could lock the account.
    QVERIFY(!connection.isErrorRetryable());
}

void SofiaConnectionTest::refusedCommandIsNotAConnectionError()
{
    FakeSofiaCamera camera;
    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy loggedIn(&connection, &SofiaConnection::loggedIn);
    connection.connectToDevice();
    QVERIFY(loggedIn.wait(5000));

    connection.ptzStart(QStringLiteral("DirectionUp"));
    QTRY_VERIFY(camera.requests.contains(QStringLiteral("PTZ")));
    QTest::qWait(200);
    QVERIFY(connection.errorString().isEmpty());
    QVERIFY(connection.isLoggedIn());
}

void SofiaConnectionTest::loginClearsPreviousError()
{
    QTcpServer placeholder;
    QVERIFY(placeholder.listen(QHostAddress::LocalHost));
    const quint16 deadPort = placeholder.serverPort();
    placeholder.close();

    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), deadPort);
    connection.connectToDevice();
    QTRY_VERIFY(!connection.errorString().isEmpty());
    QVERIFY(connection.isErrorRetryable());

    // The camera is back (here: on another port).
    FakeSofiaCamera camera;
    connection.setHostname(QStringLiteral("127.0.0.1"), camera.port());
    QSignalSpy loggedIn(&connection, &SofiaConnection::loggedIn);
    connection.connectToDevice();
    QVERIFY(loggedIn.wait(5000));
    QVERIFY(connection.errorString().isEmpty());
}

void SofiaConnectionTest::repeatedFailureIsReportedAgain()
{
    QTcpServer placeholder;
    QVERIFY(placeholder.listen(QHostAddress::LocalHost));
    const quint16 deadPort = placeholder.serverPort();
    placeholder.close();

    // Automatic reconnection waits for the error signal of each attempt, so
    // the same error text twice in a row must still be signalled twice.
    SofiaConnection connection;
    connection.setHostname(QStringLiteral("127.0.0.1"), deadPort);
    QSignalSpy errors(&connection, &SofiaConnection::errorStringChanged);
    connection.connectToDevice();
    QTRY_COMPARE(errors.count(), 1);
    connection.connectToDevice();
    QTRY_COMPARE(errors.count(), 2);
    QCOMPARE(errors.at(0).first(), errors.at(1).first());
}

QTEST_GUILESS_MAIN(SofiaConnectionTest)
#include "sofiaconnectiontest.moc"
