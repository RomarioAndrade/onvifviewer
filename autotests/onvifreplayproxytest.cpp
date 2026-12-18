/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "onvifreplayproxy.h"

#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

namespace {

QDateTime utc(int year, int month, int day, int hour, int minute, int second, int ms = 0)
{
    return QDateTime(QDate(year, month, day), QTime(hour, minute, second, ms), QTimeZone::UTC);
}

// Accepts one connection and keeps everything it receives.
class FakeCamera : public QObject
{
public:
    FakeCamera()
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            socket = server.nextPendingConnection();
            connect(socket, &QTcpSocket::readyRead, this, [this]() { received += socket->readAll(); });
        });
        QVERIFY(server.listen(QHostAddress::LocalHost));
    }
    QTcpServer server;
    QTcpSocket* socket = nullptr;
    QByteArray received;
};

} // namespace

class OnvifReplayProxyTest : public QObject
{
    Q_OBJECT
private slots:
    void clockTime()
    {
        QCOMPARE(OnvifReplayProxy::clockTime(utc(2026, 12, 18, 10, 15, 0)), QByteArray("20261218T101500Z"));
        QCOMPARE(OnvifReplayProxy::clockTime(utc(2026, 12, 18, 10, 15, 0, 250)), QByteArray("20261218T101500.250Z"));
        // Local times are converted.
        const QDateTime local = utc(2026, 1, 2, 3, 4, 5).toOffsetFromUtc(-3 * 3600);
        QCOMPARE(OnvifReplayProxy::clockTime(local), QByteArray("20260102T030405Z"));
    }

    void parseNpt()
    {
        QCOMPARE(OnvifReplayProxy::parseNpt("0.000"), 0.0);
        QCOMPARE(OnvifReplayProxy::parseNpt("12.5"), 12.5);
        QCOMPARE(OnvifReplayProxy::parseNpt("1:02:03.5"), 3723.5);
        QCOMPARE(OnvifReplayProxy::parseNpt(""), -1.0);
        QCOMPARE(OnvifReplayProxy::parseNpt("abc"), -1.0);
        QCOMPARE(OnvifReplayProxy::parseNpt("1:02"), -1.0);
    }

    void rewritePlay()
    {
        const QByteArray head = "PLAY rtsp://127.0.0.1:5000/rec/1 RTSP/1.0\r\n"
                                "CSeq: 5\r\n"
                                "Range: npt=90.500-\r\n"
                                "Session: 1234\r\n\r\n";
        const QByteArray out = OnvifReplayProxy::rewriteRequest(head, utc(2026, 12, 18, 10, 0, 0), QDateTime(), false);
        QCOMPARE(out, QByteArray("PLAY rtsp://127.0.0.1:5000/rec/1 RTSP/1.0\r\n"
                                 "CSeq: 5\r\n"
                                 "Range: clock=20261218T100130.500Z-\r\n"
                                 "Session: 1234\r\n"
                                 "Require: onvif-replay\r\n\r\n"));
    }

    void rewritePlayWithEndAndFastTransfer()
    {
        const QByteArray head = "PLAY rtsp://h/r RTSP/1.0\r\nCSeq: 5\r\nRange: npt=0.000-\r\n\r\n";
        const QByteArray out = OnvifReplayProxy::rewriteRequest(head, utc(2026, 12, 18, 10, 0, 0),
                                                                utc(2026, 12, 18, 11, 0, 0), true);
        QVERIFY(out.contains("\r\nRange: clock=20261218T100000Z-20261218T110000Z\r\n"));
        QVERIFY(out.contains("\r\nRate-Control: no\r\n"));
        QVERIFY(out.endsWith("\r\n\r\n"));
    }

    void resumeKeepsNoRange()
    {
        // A PLAY after PAUSE carries no Range: playback resumes where it was.
        const QByteArray head = "PLAY rtsp://h/r RTSP/1.0\r\nCSeq: 7\r\nSession: 1\r\n\r\n";
        const QByteArray out = OnvifReplayProxy::rewriteRequest(head, utc(2026, 1, 1, 0, 0, 0), QDateTime(), false);
        QVERIFY(!out.contains("Range"));
        QVERIFY(out.contains("Require: onvif-replay"));
    }

    void otherMethods()
    {
        const QByteArray options = "OPTIONS rtsp://h/r RTSP/1.0\r\nCSeq: 1\r\n\r\n";
        QCOMPARE(OnvifReplayProxy::rewriteRequest(options, QDateTime(), QDateTime(), false), options);
        const QByteArray teardown = "TEARDOWN rtsp://h/r RTSP/1.0\r\nCSeq: 9\r\n\r\n";
        QCOMPARE(OnvifReplayProxy::rewriteRequest(teardown, QDateTime(), QDateTime(), false), teardown);

        const QByteArray describe = "DESCRIBE rtsp://h/r RTSP/1.0\r\nCSeq: 2\r\nAccept: application/sdp\r\n\r\n";
        QVERIFY(OnvifReplayProxy::rewriteRequest(describe, QDateTime(), QDateTime(), false)
                    .contains("\r\nRequire: onvif-replay\r\n\r\n"));
        // An existing Require header is extended, not duplicated.
        const QByteArray setup = "SETUP rtsp://h/r/track1 RTSP/1.0\r\nCSeq: 3\r\nRequire: foo\r\n\r\n";
        const QByteArray out = OnvifReplayProxy::rewriteRequest(setup, QDateTime(), QDateTime(), false);
        QVERIFY(out.contains("Require: foo, onvif-replay\r\n"));
        QCOMPARE(out.count("Require"), 1);
    }

    void relaysThroughLocalPort()
    {
        FakeCamera camera;
        OnvifReplayProxy proxy;
        proxy.setStartTime(utc(2026, 12, 18, 8, 30, 0));
        const QUrl local = proxy.start(QUrl(QStringLiteral("rtsp://admin:secret@127.0.0.1:%1/Streaming/tracks/101?a=1&b=2")
                                                .arg(camera.server.serverPort())));
        QCOMPARE(local.host(), QStringLiteral("127.0.0.1"));
        QVERIFY(local.port() != int(camera.server.serverPort()));
        QCOMPARE(local.userName(), QStringLiteral("admin"));
        QCOMPARE(local.password(), QStringLiteral("secret"));
        QCOMPARE(local.path(), QStringLiteral("/Streaming/tracks/101"));
        QCOMPARE(local.query(), QStringLiteral("a=1&b=2"));

        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, quint16(local.port()));
        QVERIFY(client.waitForConnected(3000));

        // A request split over two writes, then interleaved RTCP data whose
        // bytes must not be mistaken for a request, then a PLAY with a body.
        client.write("PLAY rtsp://127.0.0.1/r RTSP/1.0\r\nCSeq: 4\r\nRan");
        client.flush();
        QTest::qWait(50);
        const QByteArray rtcp("$\x01\x00\x04" "\r\n\r\n", 8);
        client.write("ge: npt=60-\r\n\r\n" + rtcp + "SET_PARAMETER rtsp://127.0.0.1/r RTSP/1.0\r\nContent-Length: 5\r\n\r\nhello");
        QTRY_VERIFY(camera.received.contains("hello"));
        QCOMPARE(camera.received,
                 QByteArray("PLAY rtsp://127.0.0.1/r RTSP/1.0\r\nCSeq: 4\r\nRange: clock=20261218T083100Z-\r\n"
                            "Require: onvif-replay\r\n\r\n")
                     + rtcp
                     + "SET_PARAMETER rtsp://127.0.0.1/r RTSP/1.0\r\nContent-Length: 5\r\n\r\nhello");

        // The camera's answer and data reach the client untouched.
        const QByteArray reply = QByteArray("RTSP/1.0 200 OK\r\nCSeq: 4\r\n\r\n") + QByteArray("$\x00\x00\x02xy", 6);
        camera.socket->write(reply);
        QByteArray got;
        QTRY_VERIFY((got += client.readAll()).size() >= reply.size());
        QCOMPARE(got, reply);

        // The camera ending the stream closes the client connection.
        camera.socket->disconnectFromHost();
        QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
    }

    void unreachableCamera()
    {
        QTcpServer closed;
        QVERIFY(closed.listen(QHostAddress::LocalHost));
        const quint16 port = closed.serverPort();
        closed.close();

        OnvifReplayProxy proxy;
        QSignalSpy errors(&proxy, &OnvifReplayProxy::relayError);
        const QUrl local = proxy.start(QUrl(QStringLiteral("rtsp://127.0.0.1:%1/r").arg(port)));
        QTcpSocket client;
        client.connectToHost(QHostAddress::LocalHost, quint16(local.port()));
        QVERIFY(client.waitForConnected(3000));
        QTRY_COMPARE(errors.count(), 1);
        QTRY_COMPARE(client.state(), QAbstractSocket::UnconnectedState);
    }

    void rejectsNonRtsp()
    {
        OnvifReplayProxy proxy;
        QVERIFY(proxy.start(QUrl(QStringLiteral("http://127.0.0.1/r"))).isEmpty());
    }
};

QTEST_GUILESS_MAIN(OnvifReplayProxyTest)
#include "onvifreplayproxytest.moc"
