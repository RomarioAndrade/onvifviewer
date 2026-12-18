/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "onvifreportsanitizer.h"

#include <QJsonArray>
#include <QJsonObject>
#include <QTest>

class OnvifReportSanitizerTest : public QObject
{
    Q_OBJECT
private slots:
    void secrets();
    void urlCredentials();
    void addresses();
    void keepsHarmlessValues();
    void identifyingElements();
    void json();
};

void OnvifReportSanitizerTest::secrets()
{
    OnvifReportSanitizer s;
    s.addSecret(QStringLiteral("s3cr3tpw"), QStringLiteral("[PASSWORD]"));
    s.addSecret(QStringLiteral("admin"), QStringLiteral("[USERNAME]"), OnvifReportSanitizer::Match::WholeWord);
    s.addSecret(QStringLiteral("ab"), QStringLiteral("[SHORT]"));  // below the minimum length: ignored
    QCOMPARE(s.sanitize(QStringLiteral("pw s3cr3tpw, xs3cr3tpwx")),
             QStringLiteral("pw [PASSWORD], x[PASSWORD]x"));
    QCOMPARE(s.sanitize(QStringLiteral("<Username>admin</Username> Administrator admins")),
             QStringLiteral("<Username>[USERNAME]</Username> Administrator admins"));
    QCOMPARE(s.sanitize(QStringLiteral("abc")), QStringLiteral("abc"));
}

void OnvifReportSanitizerTest::urlCredentials()
{
    OnvifReportSanitizer s;
    QCOMPARE(s.sanitize(QStringLiteral("rtsp://admin:pw@cam.example/stream")),
             QStringLiteral("rtsp://[CREDENTIALS]@cam.example/stream"));
    // XiongMai style, as XML-escaped in a reply.
    QCOMPARE(s.sanitize(QStringLiteral("/user=admin&amp;password=1234&amp;channel=1&amp;stream=0.sdp")),
             QStringLiteral("/user=[REMOVED]&amp;password=[REMOVED]&amp;channel=1&amp;stream=0.sdp"));
    // An empty password reveals nothing and stays visible (useful to know).
    QCOMPARE(s.sanitize(QStringLiteral("?user=admin&password=&channel=1")),
             QStringLiteral("?user=[REMOVED]&password=&channel=1"));
}

void OnvifReportSanitizerTest::addresses()
{
    OnvifReportSanitizer s;
    QCOMPARE(s.sanitize(QStringLiteral("http://192.168.1.10:8899/onvif rtsp://192.168.1.10:554 10.0.0.5")),
             QStringLiteral("http://[IP-1]:8899/onvif rtsp://[IP-1]:554 [IP-2]"));
    // Consistent across calls on the same sanitizer.
    QCOMPARE(s.sanitize(QStringLiteral("10.0.0.5")), QStringLiteral("[IP-2]"));
    QCOMPARE(s.sanitize(QStringLiteral("mac 00:12:41:AB:cd:EF and 00-12-41-ab-cd-ef")),
             QStringLiteral("mac [MAC-1] and [MAC-1]"));
    QCOMPARE(s.sanitize(QStringLiteral("http://[fe80::1ff:fe23:4567:890a]/ 2001:db8:0:0:1:0:0:1")),
             QStringLiteral("http://[[IPV6-1]]/ [IPV6-2]"));
    QCOMPARE(s.sanitize(QStringLiteral("urn:uuid:3f2504e0-4f89-11d3-9a0c-0305e82c3301")),
             QStringLiteral("urn:uuid:[UUID-1]"));
}

void OnvifReportSanitizerTest::keepsHarmlessValues()
{
    OnvifReportSanitizer s;
    const QString text = QStringLiteral(
        "<tt:Time><tt:Hour>10</tt:Hour></tt:Time> 2026-12-16T10:20:30Z mask 255.255.255.0 any 0.0.0.0 "
        "firmware V4.02.1.3 version 1.2 <tt:Encoding>H264</tt:Encoding> ::1 127.0.0.1");
    QCOMPARE(s.sanitize(text), text);
}

void OnvifReportSanitizerTest::identifyingElements()
{
    OnvifReportSanitizer s;
    QCOMPARE(s.sanitize(QStringLiteral("<tds:SerialNumber>ABC123XYZ</tds:SerialNumber>")),
             QStringLiteral("<tds:SerialNumber>[REMOVED]</tds:SerialNumber>"));
    QCOMPARE(s.sanitize(QStringLiteral("<s:Header><wsse:Security a=\"1\"><wsse:Username>u</wsse:Username>"
                                       "</wsse:Security></s:Header>")),
             QStringLiteral("<s:Header><Security>[REMOVED]</Security></s:Header>"));
}

void OnvifReportSanitizerTest::json()
{
    OnvifReportSanitizer s;
    s.addSecret(QStringLiteral("hunter22"), QStringLiteral("[PASSWORD]"));
    const QJsonObject input{
        {QStringLiteral("192.168.0.2"), QStringLiteral("key is kept")},
        {QStringLiteral("list"), QJsonArray{QStringLiteral("hunter22"), 42, true}},
        {QStringLiteral("nested"), QJsonObject{{QStringLiteral("ip"), QStringLiteral("192.168.0.2")}}},
    };
    const QJsonObject out = s.sanitize(QJsonValue(input)).toObject();
    QCOMPARE(out.value(QStringLiteral("192.168.0.2")).toString(), QStringLiteral("key is kept"));
    QCOMPARE(out.value(QStringLiteral("list")).toArray(),
             (QJsonArray{QStringLiteral("[PASSWORD]"), 42, true}));
    QCOMPARE(out.value(QStringLiteral("nested")).toObject().value(QStringLiteral("ip")).toString(),
             QStringLiteral("[IP-1]"));
}

QTEST_GUILESS_MAIN(OnvifReportSanitizerTest)
#include "onvifreportsanitizertest.moc"
