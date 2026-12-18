/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "onvifprobe.h"

#include <QDateTime>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

namespace {

const QByteArray c_envelopeStart =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
    "<SOAP-ENV:Envelope xmlns:SOAP-ENV=\"http://www.w3.org/2003/05/soap-envelope\" "
    "xmlns:tt=\"http://www.onvif.org/ver10/schema\" xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\" "
    "xmlns:trt=\"http://www.onvif.org/ver10/media/wsdl\" xmlns:ter=\"http://www.onvif.org/ver10/error\">"
    "<SOAP-ENV:Body>";
const QByteArray c_envelopeEnd = "</SOAP-ENV:Body></SOAP-ENV:Envelope>";

QByteArray fault(const QByteArray& subcode, const QByteArray& reason)
{
    return "<SOAP-ENV:Fault><SOAP-ENV:Code><SOAP-ENV:Value>SOAP-ENV:Sender</SOAP-ENV:Value>"
           "<SOAP-ENV:Subcode><SOAP-ENV:Value>" + subcode + "</SOAP-ENV:Value></SOAP-ENV:Subcode>"
           "</SOAP-ENV:Code><SOAP-ENV:Reason><SOAP-ENV:Text xml:lang=\"en\">" + reason +
           "</SOAP-ENV:Text></SOAP-ENV:Reason></SOAP-ENV:Fault>";
}

/** Imitates a cheap XiongMai-like camera with the usual ONVIF defects. */
class FakeCamera : public QObject
{
public:
    FakeCamera()
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                connect(socket, &QTcpSocket::readyRead, this, [this, socket]() { onReadyRead(socket); });
                connect(socket, &QTcpSocket::disconnected, socket, &QObject::deleteLater);
            }
        });
        QVERIFY(server.listen(QHostAddress::LocalHost));
    }

    QString hostname() const { return QStringLiteral("127.0.0.1:%1").arg(server.serverPort()); }

    QStringList operations;

private:
    void onReadyRead(QTcpSocket* socket)
    {
        QByteArray buffer = socket->property("buffer").toByteArray() + socket->readAll();
        const qsizetype headerEnd = buffer.indexOf("\r\n\r\n");
        if (headerEnd < 0) {
            socket->setProperty("buffer", buffer);
            return;
        }
        const QByteArray headers = buffer.left(headerEnd).toLower();
        const qsizetype lengthPos = headers.indexOf("content-length:");
        const int length = lengthPos < 0 ? 0
            : headers.mid(lengthPos + 15, headers.indexOf("\r\n", lengthPos) - lengthPos - 15).trimmed().toInt();
        if (buffer.size() < headerEnd + 4 + length) {
            socket->setProperty("buffer", buffer);
            return;
        }
        socket->setProperty("buffer", QByteArray());
        const QByteArray body = buffer.mid(headerEnd + 4, length);
        int status = 200;
        const QByteArray reply = respond(body, &status);
        const QByteArray full = c_envelopeStart + reply + c_envelopeEnd;
        socket->write("HTTP/1.1 " + QByteArray::number(status) + (status == 200 ? " OK" : " Bad Request") +
                      "\r\nContent-Type: application/soap+xml; charset=utf-8\r\nConnection: close\r\n"
                      "Content-Length: " + QByteArray::number(full.size()) + "\r\n\r\n" + full);
        socket->disconnectFromHost();
    }

    QByteArray respond(const QByteArray& body, int* status)
    {
        const bool authenticated = body.contains("<Username>admin</Username>");
        const QByteArray port = QByteArray::number(server.serverPort());
        auto has = [&body](const char* operation) {
            return body.contains(QByteArray(QByteArray(":") + operation + " "));
        };

        if (has("GetSystemDateAndTime")) {
            operations << QStringLiteral("GetSystemDateAndTime");
            const QDateTime t = QDateTime::currentDateTimeUtc().addSecs(120);
            return "<tds:GetSystemDateAndTimeResponse><tds:SystemDateAndTime><tt:UTCDateTime><tt:Time>"
                   "<tt:Hour>" + QByteArray::number(t.time().hour()) + "</tt:Hour><tt:Minute>" +
                   QByteArray::number(t.time().minute()) + "</tt:Minute><tt:Second>" +
                   QByteArray::number(t.time().second()) + "</tt:Second></tt:Time><tt:Date><tt:Year>" +
                   QByteArray::number(t.date().year()) + "</tt:Year><tt:Month>" +
                   QByteArray::number(t.date().month()) + "</tt:Month><tt:Day>" +
                   QByteArray::number(t.date().day()) + "</tt:Day></tt:Date></tt:UTCDateTime>"
                   "</tds:SystemDateAndTime></tds:GetSystemDateAndTimeResponse>";
        }
        if (!authenticated) {
            operations << QStringLiteral("unauthorized");
            *status = 400;
            return fault("ter:NotAuthorized", "Sender not Authorized");
        }
        if (has("GetServices")) {
            operations << QStringLiteral("GetServices");
            return "<tds:GetServicesResponse>"
                   "<tds:Service><tds:Namespace>http://www.onvif.org/ver10/device/wsdl</tds:Namespace>"
                   "<tds:XAddr>http://10.1.1.1:" + port + "/onvif/device_service</tds:XAddr>"
                   "<tds:Version><tt:Major>2</tt:Major><tt:Minor>40</tt:Minor></tds:Version></tds:Service>"
                   "<tds:Service><tds:Namespace>http://www.onvif.org/ver10/media/wsdl</tds:Namespace>"
                   "<tds:XAddr>http://10.1.1.1:" + port + "/onvif/media_service</tds:XAddr>"
                   "<tds:Version><tt:Major>2</tt:Major><tt:Minor>40</tt:Minor></tds:Version></tds:Service>"
                   "</tds:GetServicesResponse>";
        }
        if (has("GetCapabilities")) {
            operations << QStringLiteral("GetCapabilities");
            return "<tds:GetCapabilitiesResponse><tds:Capabilities><tt:Media><tt:XAddr>http://10.1.1.1:" + port +
                   "/onvif/media_service</tt:XAddr></tt:Media></tds:Capabilities></tds:GetCapabilitiesResponse>";
        }
        if (has("GetDeviceInformation")) {
            operations << QStringLiteral("GetDeviceInformation");
            return "<tds:GetDeviceInformationResponse><tds:Manufacturer>Acme</tds:Manufacturer>"
                   "<tds:Model>X100</tds:Model><tds:FirmwareVersion>V5.00.R02</tds:FirmwareVersion>"
                   "<tds:SerialNumber>SN987654321</tds:SerialNumber><tds:HardwareId>HW-1</tds:HardwareId>"
                   "</tds:GetDeviceInformationResponse>";
        }
        if (has("GetProfiles")) {
            operations << QStringLiteral("GetProfiles");
            return "<trt:GetProfilesResponse>"
                   "<trt:Profiles token=\"000\" fixed=\"true\"><tt:Name>Main</tt:Name>"
                   "<tt:VideoEncoderConfiguration token=\"e0\"><tt:Name>e0</tt:Name><tt:Encoding>H264</tt:Encoding>"
                   "<tt:Resolution><tt:Width>1920</tt:Width><tt:Height>1080</tt:Height></tt:Resolution>"
                   "</tt:VideoEncoderConfiguration></trt:Profiles>"
                   "<trt:Profiles token=\"001\"><tt:Name>Sub</tt:Name></trt:Profiles>"
                   "<trt:Profiles token=\"002\"><tt:Name>Third</tt:Name></trt:Profiles>"
                   "</trt:GetProfilesResponse>";
        }
        if (has("GetStreamUri")) {
            operations << QStringLiteral("GetStreamUri");
            if (body.contains("<tt:Protocol>UDP</tt:Protocol>")) {
                *status = 400;
                return fault("ter:InvalidArgVal", "UDP not supported");
            }
            // Unescaped '&': not well-formed XML.
            return "<trt:GetStreamUriResponse><trt:MediaUri><tt:Uri>rtsp://10.1.1.1:554/"
                   "user=admin&password=pw123456&channel=1&stream=0.sdp</tt:Uri></trt:MediaUri>"
                   "</trt:GetStreamUriResponse>";
        }
        if (has("GetSnapshotUri")) {
            operations << QStringLiteral("GetSnapshotUri");
            return "<trt:GetSnapshotUriResponse><trt:MediaUri><tt:Uri>http://127.0.0.1:" + port +
                   "/snap.jpg</tt:Uri></trt:MediaUri></trt:GetSnapshotUriResponse>";
        }
        operations << QStringLiteral("unknown");
        *status = 400;
        return fault("ter:ActionNotSupported", "Unknown action");
    }

    QTcpServer server;
};

QStringList findingIds(const QJsonObject& report)
{
    QStringList ids;
    for (const auto& finding : report.value(QStringLiteral("findings")).toArray()) {
        ids << finding.toObject().value(QStringLiteral("id")).toString();
    }
    return ids;
}

} // namespace

class OnvifProbeTest : public QObject
{
    Q_OBJECT
private slots:
    void probeNonCompliantCamera();
    void unreachableCamera();
};

void OnvifProbeTest::probeNonCompliantCamera()
{
    FakeCamera camera;
    OnvifProbe probe;
    QSignalSpy finished(&probe, &OnvifProbe::finished);
    probe.start(camera.hostname(), QStringLiteral("admin"), QStringLiteral("pw123456"));
    QVERIFY(probe.isRunning());
    QVERIFY(finished.wait(20000));
    QVERIFY(!probe.isRunning());

    const QString text = probe.report();
    QJsonParseError error;
    const QJsonObject report = QJsonDocument::fromJson(text.toUtf8(), &error).object();
    QCOMPARE(error.error, QJsonParseError::NoError);

    // Nothing secret or identifying leaks into the report.
    QVERIFY(!text.contains(QStringLiteral("pw123456")));
    QVERIFY(!text.contains(QStringLiteral("SN987654321")));
    QVERIFY(!text.contains(QStringLiteral("10.1.1.1")));
    if (qEnvironmentVariableIsSet("DUMP_REPORT")) qInfo().noquote() << text;
    QVERIFY(!text.contains(QStringLiteral("<UsernameToken")));
    QVERIFY(!text.contains(QStringLiteral("PasswordDigest")));
    QVERIFY(!text.contains(QStringLiteral("admin")));
    QVERIFY(text.contains(QStringLiteral("[IP-1]")));

    const QJsonObject cameraInfo = report.value(QStringLiteral("camera")).toObject();
    QCOMPARE(cameraInfo.value(QStringLiteral("manufacturer")).toString(), QStringLiteral("Acme"));
    QCOMPARE(cameraInfo.value(QStringLiteral("model")).toString(), QStringLiteral("X100"));
    QCOMPARE(cameraInfo.value(QStringLiteral("mediaProfiles")).toArray().size(), 3);
    QCOMPARE(cameraInfo.value(QStringLiteral("mediaProfiles")).toArray().first().toObject()
                 .value(QStringLiteral("resolution")).toString(), QStringLiteral("1920x1080"));

    const QStringList ids = findingIds(report);
    QVERIFY2(ids.contains(QStringLiteral("clock-skew")), qPrintable(ids.join(u',')));
    QVERIFY2(ids.contains(QStringLiteral("preauth-requires-auth")), qPrintable(ids.join(u',')));
    QVERIFY2(ids.contains(QStringLiteral("xaddr-host-mismatch")), qPrintable(ids.join(u',')));
    QVERIFY2(ids.contains(QStringLiteral("invalid-xml")), qPrintable(ids.join(u',')));
    QVERIFY2(ids.contains(QStringLiteral("uri-host-mismatch")), qPrintable(ids.join(u',')));
    QVERIFY2(ids.contains(QStringLiteral("uri-embedded-credentials")), qPrintable(ids.join(u',')));
    QVERIFY2(ids.contains(QStringLiteral("step-failed")), qPrintable(ids.join(u',')));

    // Only the first two profiles are probed: 2 x (3 stream URIs + 1 snapshot).
    QCOMPARE(camera.operations.count(QStringLiteral("GetStreamUri")), 6);
    QCOMPARE(camera.operations.count(QStringLiteral("GetSnapshotUri")), 2);

    // The malformed stream URI reply is kept verbatim (minus secrets) and was
    // recovered by the lenient parser.
    bool sawRecovered = false;
    for (const auto& value : report.value(QStringLiteral("steps")).toArray()) {
        const QJsonObject step = value.toObject();
        if (step.value(QStringLiteral("recoveredByLenientParser")).toBool()) {
            sawRecovered = true;
            QCOMPARE(step.value(QStringLiteral("outcome")).toString(), QStringLiteral("ok"));
            QVERIFY(step.value(QStringLiteral("uri")).toString().startsWith(QStringLiteral("rtsp://[IP-1]:554/")));
        }
    }
    QVERIFY(sawRecovered);

    const QVariantMap summary = probe.summary();
    QCOMPARE(summary.value(QStringLiteral("model")).toString(), QStringLiteral("X100"));
    QVERIFY(summary.value(QStringLiteral("stepsFailed")).toInt() >= 3);
    QVERIFY2(probe.suggestedFileName().startsWith(QStringLiteral("onvif-report-Acme-X100-")),
             qPrintable(probe.suggestedFileName()));
}

void OnvifProbeTest::unreachableCamera()
{
    // Grab a free port and close it again so nothing is listening there.
    QTcpServer placeholder;
    QVERIFY(placeholder.listen(QHostAddress::LocalHost));
    const quint16 port = placeholder.serverPort();
    placeholder.close();

    OnvifProbe probe;
    QSignalSpy finished(&probe, &OnvifProbe::finished);
    probe.start(QStringLiteral("127.0.0.1:%1").arg(port), QString(), QString());
    QVERIFY(finished.wait(20000));
    const QJsonObject report = QJsonDocument::fromJson(probe.report().toUtf8()).object();
    QCOMPARE(report.value(QStringLiteral("stepsSucceeded")).toInt(), 0);
    QVERIFY(report.value(QStringLiteral("stepsFailed")).toInt() >= 4);
    const QJsonObject first = report.value(QStringLiteral("steps")).toArray().first().toObject();
    QCOMPARE(first.value(QStringLiteral("outcome")).toString(), QStringLiteral("network-error"));
}

QTEST_GUILESS_MAIN(OnvifProbeTest)
#include "onvifprobetest.moc"
