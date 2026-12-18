/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "onvifdeviceconnection.h"

#include <QElapsedTimer>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

namespace {

/** HTTP server that answers every request the same way, or never. */
class FakeHttpCamera : public QObject
{
public:
    // An empty response means: accept the request and never answer.
    explicit FakeHttpCamera(const QByteArray& response)
        : m_response(response)
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() {
                    m_request += socket->readAll();
                    // Answer once the whole SOAP envelope has arrived.
                    if (m_request.contains("Envelope>")) {
                        ++requests;
                        m_request.clear();
                        if (!m_response.isEmpty()) {
                            socket->write(m_response);
                            socket->disconnectFromHost();
                        }
                    }
                });
            }
        });
        QVERIFY(server.listen(QHostAddress::LocalHost));
    }

    QString host() const { return QStringLiteral("127.0.0.1:%1").arg(server.serverPort()); }

    int requests = 0;

private:
    QTcpServer server;
    QByteArray m_response;
    QByteArray m_request;
};

QByteArray httpResponse(const QByteArray& status, const QByteArray& body)
{
    return "HTTP/1.1 " + status + "\r\n"
           "Content-Type: application/soap+xml; charset=utf-8\r\n"
           "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
           "Connection: close\r\n\r\n" + body;
}

QByteArray soapFault(const QByteArray& subcode, const QByteArray& reason)
{
    return "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
           "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
           "xmlns:ter=\"http://www.onvif.org/ver10/error\"><s:Body><s:Fault>"
           "<s:Code><s:Value>s:Sender</s:Value><s:Subcode><s:Value>" + subcode + "</s:Value></s:Subcode></s:Code>"
           "<s:Reason><s:Text xml:lang=\"en\">" + reason + "</s:Text></s:Reason>"
           "</s:Fault></s:Body></s:Envelope>";
}

} // namespace

class OnvifDeviceConnectionTest : public QObject
{
    Q_OBJECT
private slots:
    void silentCameraTimesOut();
    void refusedConnectionIsRetryable();
    void busyCameraIsRetryable();
    void rejectedLoginIsNotRetryable();

private:
    // Connects and waits for the connection to report an error.
    static void connectAndWaitForError(OnvifDeviceConnection& connection, const QString& host, int timeoutMs)
    {
        connection.setHostname(host);
        connection.setCredentials(QStringLiteral("admin"), QStringLiteral("secret"));
        connection.connectToDevice();
        QTRY_VERIFY_WITH_TIMEOUT(!connection.errorString().isEmpty(), timeoutMs);
    }
};

void OnvifDeviceConnectionTest::silentCameraTimesOut()
{
    FakeHttpCamera camera(QByteArray{});
    OnvifDeviceConnection connection;
    connection.setRequestTimeout(1000);
    QElapsedTimer clock;
    clock.start();
    connectAndWaitForError(connection, camera.host(), 10000);
    // One time-out, not one per request: GetCapabilities is skipped when
    // GetServices got no answer at all.
    QVERIFY2(clock.elapsed() < 1900, qPrintable(QString::number(clock.elapsed())));
    QCOMPARE(camera.requests, 1);
    QVERIFY2(connection.isErrorRetryable(), qPrintable(connection.errorString()));
}

void OnvifDeviceConnectionTest::refusedConnectionIsRetryable()
{
    QTcpServer placeholder;
    QVERIFY(placeholder.listen(QHostAddress::LocalHost));
    const QString host = QStringLiteral("127.0.0.1:%1").arg(placeholder.serverPort());
    placeholder.close();

    OnvifDeviceConnection connection;
    connectAndWaitForError(connection, host, 5000);
    QVERIFY2(connection.isErrorRetryable(), qPrintable(connection.errorString()));
}

void OnvifDeviceConnectionTest::busyCameraIsRetryable()
{
    FakeHttpCamera camera(httpResponse("503 Service Unavailable", QByteArray{}));
    OnvifDeviceConnection connection;
    connectAndWaitForError(connection, camera.host(), 5000);
    QVERIFY2(connection.isErrorRetryable(), qPrintable(connection.errorString()));
}

void OnvifDeviceConnectionTest::rejectedLoginIsNotRetryable()
{
    FakeHttpCamera camera(httpResponse("400 Bad Request",
                                       soapFault("ter:NotAuthorized", "Sender not Authorized")));
    OnvifDeviceConnection connection;
    connectAndWaitForError(connection, camera.host(), 5000);
    QVERIFY2(connection.errorString().contains(QStringLiteral("Authentication")),
             qPrintable(connection.errorString()));
    // Retrying a wrong password could lock the account.
    QVERIFY(!connection.isErrorRetryable());
}

QTEST_GUILESS_MAIN(OnvifDeviceConnectionTest)
#include "onvifdeviceconnectiontest.moc"
