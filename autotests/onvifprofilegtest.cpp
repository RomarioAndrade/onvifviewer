/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "onvifdeviceconnection.h"
#include "onvifreplayservice.h"
#include "onvifsearchservice.h"

#include <QRegularExpression>
#include <QSignalSpy>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTest>

namespace {

const QByteArray c_envelopeStart =
    "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
    "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\" "
    "xmlns:tt=\"http://www.onvif.org/ver10/schema\" "
    "xmlns:tds=\"http://www.onvif.org/ver10/device/wsdl\" "
    "xmlns:tse=\"http://www.onvif.org/ver10/search/wsdl\" "
    "xmlns:trp=\"http://www.onvif.org/ver10/replay/wsdl\"><s:Body>";
const QByteArray c_envelopeEnd = "</s:Body></s:Envelope>";

QByteArray recordingXml(const QByteArray& token, const QByteArray& name,
                        const QByteArray& from, const QByteArray& to, const QByteArray& status)
{
    // The recording-wide span is left out: it comes from the tracks.
    return "<tt:RecordingInformation><tt:RecordingToken>" + token + "</tt:RecordingToken>"
           "<tt:Source><tt:SourceId>src-" + token + "</tt:SourceId><tt:Name>" + name + "</tt:Name>"
           "<tt:Location>here</tt:Location><tt:Description>d</tt:Description><tt:Address>a</tt:Address></tt:Source>"
           "<tt:Content>c</tt:Content>"
           "<tt:Track><tt:TrackToken>VIDEO001</tt:TrackToken><tt:TrackType>Video</tt:TrackType>"
           "<tt:Description>v</tt:Description><tt:DataFrom>" + from + "</tt:DataFrom><tt:DataTo>" + to + "</tt:DataTo></tt:Track>"
           "<tt:RecordingStatus>" + status + "</tt:RecordingStatus></tt:RecordingInformation>";
}

/** ONVIF camera with the Search and Replay services, answering by operation. */
class FakeProfileGCamera : public QObject
{
public:
    FakeProfileGCamera()
    {
        connect(&server, &QTcpServer::newConnection, this, [this]() {
            while (QTcpSocket* socket = server.nextPendingConnection()) {
                auto* buffer = new QByteArray;
                connect(socket, &QTcpSocket::destroyed, this, [buffer]() { delete buffer; });
                connect(socket, &QTcpSocket::readyRead, this, [this, socket, buffer]() {
                    *buffer += socket->readAll();
                    if (buffer->contains("Envelope>")) {
                        const QByteArray body = answer(*buffer);
                        buffer->clear();
                        socket->write("HTTP/1.1 200 OK\r\n"
                                      "Content-Type: application/soap+xml; charset=utf-8\r\n"
                                      "Content-Length: " + QByteArray::number(body.size()) + "\r\n"
                                      "Connection: close\r\n\r\n" + body);
                        socket->disconnectFromHost();
                    }
                });
            }
        });
        QVERIFY(server.listen(QHostAddress::LocalHost));
    }

    QString host() const { return QStringLiteral("127.0.0.1:%1").arg(server.serverPort()); }

    QStringList operations;
    QByteArray lastRequest;
    bool failSearch = false;

private:
    QByteArray answer(const QByteArray& request)
    {
        lastRequest = request;
        const QByteArray base = "http://" + host().toLatin1();
        QByteArray body;
        auto is = [&](const char* operation) {
            const QRegularExpression element(QStringLiteral("<(\\w+:)?%1[\\s>/]").arg(QLatin1String(operation)));
            if (element.match(QString::fromUtf8(request)).hasMatch()) {
                operations << QString::fromLatin1(operation);
                return true;
            }
            return false;
        };
        if (is("GetServices")) {
            body = "<tds:GetServicesResponse>"
                   "<tds:Service><tds:Namespace>http://www.onvif.org/ver10/search/wsdl</tds:Namespace>"
                   "<tds:XAddr>" + base + "/onvif/search</tds:XAddr>"
                   "<tds:Version><tt:Major>2</tt:Major><tt:Minor>42</tt:Minor></tds:Version></tds:Service>"
                   "<tds:Service><tds:Namespace>http://www.onvif.org/ver10/replay/wsdl</tds:Namespace>"
                   "<tds:XAddr>" + base + "/onvif/replay</tds:XAddr>"
                   "<tds:Version><tt:Major>2</tt:Major><tt:Minor>21</tt:Minor></tds:Version></tds:Service>"
                   "</tds:GetServicesResponse>";
        } else if (is("GetCapabilities")) {
            body = "<tds:GetCapabilitiesResponse><tds:Capabilities/></tds:GetCapabilitiesResponse>";
        } else if (is("FindRecordings")) {
            if (failSearch) {
                return c_envelopeStart + "<s:Fault><s:Code><s:Value>s:Receiver</s:Value></s:Code>"
                       "<s:Reason><s:Text xml:lang=\"en\">No storage</s:Text></s:Reason></s:Fault>" + c_envelopeEnd;
            }
            body = "<tse:FindRecordingsResponse><tse:SearchToken>job-1</tse:SearchToken></tse:FindRecordingsResponse>";
        } else if (is("GetRecordingSearchResults")) {
            // Two pages: one recording while searching, then the other.
            ++m_resultPages;
            body = "<tse:GetRecordingSearchResultsResponse><tse:ResultList>";
            if (m_resultPages == 1) {
                body += "<tt:SearchState>Searching</tt:SearchState>"
                        + recordingXml("REC1", "Front door", "2026-12-17T22:30:00Z", "2026-12-18T10:15:00Z", "Recording");
            } else {
                body += "<tt:SearchState>Completed</tt:SearchState>"
                        + recordingXml("REC2", "Garden", "2026-12-01T00:00:00Z", "2026-12-02T00:00:00Z", "Stopped");
            }
            body += "</tse:ResultList></tse:GetRecordingSearchResultsResponse>";
        } else if (is("EndSearch")) {
            body = "<tse:EndSearchResponse><tse:Endpoint>2026-12-18T10:15:00Z</tse:Endpoint></tse:EndSearchResponse>";
        } else if (is("GetReplayUri")) {
            if (request.contains("BROKEN")) {
                // Firmware that forgets to escape '&' in the URI.
                body = "<trp:GetReplayUriResponse><trp:Uri>rtsp://10.1.2.3:554/replay?ch=1&sub=0</trp:Uri></trp:GetReplayUriResponse>";
            } else {
                body = "<trp:GetReplayUriResponse><trp:Uri>rtsp://10.1.2.3:554/Streaming/tracks/101?a=1&amp;b=2</trp:Uri></trp:GetReplayUriResponse>";
            }
        }
        return c_envelopeStart + body + c_envelopeEnd;
    }

    QTcpServer server;
    int m_resultPages = 0;
};

} // namespace

class OnvifProfileGTest : public QObject
{
    Q_OBJECT
private slots:
    void findsRecordingsOverSeveralPages()
    {
        FakeProfileGCamera camera;
        OnvifDeviceConnection connection;
        connection.setHostname(camera.host());
        connection.setCredentials(QStringLiteral("admin"), QStringLiteral("pw"));
        QSignalSpy available(&connection, &OnvifDeviceConnection::servicesAvailable);
        connection.connectToDevice();
        QTRY_COMPARE(available.count(), 1);
        QVERIFY(connection.getSearchService());
        QVERIFY(connection.getReplayService());

        OnvifSearchService* search = connection.getSearchService();
        QSignalSpy found(search, &OnvifSearchService::recordingsFound);
        search->findRecordings();
        search->findRecordings(); // joins the search in progress
        QTRY_COMPARE(found.count(), 1);
        QCOMPARE(camera.operations.count(QStringLiteral("FindRecordings")), 1);
        QCOMPARE(camera.operations.count(QStringLiteral("GetRecordingSearchResults")), 2);
        QTRY_COMPARE(camera.operations.count(QStringLiteral("EndSearch")), 1);

        const auto recordings = found.first().first().value<QList<OnvifRecordingInfo>>();
        QCOMPARE(recordings.size(), 2);
        QCOMPARE(recordings[0].token, QStringLiteral("REC1"));
        QCOMPARE(recordings[0].sourceName, QStringLiteral("Front door"));
        QCOMPARE(recordings[0].earliest, QDateTime(QDate(2026, 12, 17), QTime(22, 30), QTimeZone::UTC));
        QCOMPARE(recordings[0].latest, QDateTime(QDate(2026, 12, 18), QTime(10, 15), QTimeZone::UTC));
        QVERIFY(recordings[0].isRecording);
        QCOMPARE(recordings[1].token, QStringLiteral("REC2"));
        QVERIFY(!recordings[1].isRecording);

        // A failed search reports, and does not drop the connection.
        camera.failSearch = true;
        QSignalSpy failed(search, &OnvifSearchService::searchFailed);
        search->findRecordings();
        QTRY_COMPARE(failed.count(), 1);
        QVERIFY(failed.first().first().toString().contains(QStringLiteral("No storage")));
        QVERIFY(connection.errorString().isEmpty());
        QCOMPARE(connection.getSearchService(), search);
    }

    void replayUri()
    {
        FakeProfileGCamera camera;
        OnvifDeviceConnection connection;
        connection.setHostname(camera.host());
        connection.setCredentials(QStringLiteral("admin"), QStringLiteral("pw"));
        QSignalSpy available(&connection, &OnvifDeviceConnection::servicesAvailable);
        connection.connectToDevice();
        QTRY_COMPARE(available.count(), 1);

        OnvifReplayService* replay = connection.getReplayService();
        QSignalSpy uris(replay, &OnvifReplayService::replayUriAvailable);
        QSignalSpy failures(replay, &OnvifReplayService::replayUriFailed);
        // Both requested at once: the replies are matched in order.
        replay->requestReplayUri(QStringLiteral("REC1"));
        replay->requestReplayUri(QStringLiteral("BROKEN"));
        QTRY_COMPARE(uris.count(), 2);
        QCOMPARE(failures.count(), 0);

        QCOMPARE(uris[0][0].toString(), QStringLiteral("REC1"));
        const QUrl first = uris[0][1].toUrl();
        QCOMPARE(first.host(), QStringLiteral("10.1.2.3"));
        QCOMPARE(first.path(), QStringLiteral("/Streaming/tracks/101"));
        QCOMPARE(first.query(), QStringLiteral("a=1&b=2"));
        // The device credentials are added for the RTSP client.
        QCOMPARE(first.userName(), QStringLiteral("admin"));
        QCOMPARE(first.password(), QStringLiteral("pw"));

        // Recovered by the lenient parser.
        QCOMPARE(uris[1][0].toString(), QStringLiteral("BROKEN"));
        QCOMPARE(uris[1][1].toUrl().query(), QStringLiteral("ch=1&sub=0"));
        QVERIFY(camera.lastRequest.contains("RTP-Unicast"));
    }
};

QTEST_GUILESS_MAIN(OnvifProfileGTest)
#include "onvifprofilegtest.moc"
