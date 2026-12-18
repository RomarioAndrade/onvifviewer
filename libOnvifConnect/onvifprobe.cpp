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
#include "onvifprobe.h"
#include "onvifreportsanitizer.h"

#include <QAuthenticator>
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QElapsedTimer>
#include <QFile>
#include <QHostAddress>
#include <QJsonDocument>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QSysInfo>
#include <QTimeZone>
#include <QXmlStreamReader>
#include <memory>
#include <vector>

namespace {

const QString c_nsDevice = QStringLiteral("http://www.onvif.org/ver10/device/wsdl");
const QString c_nsMedia = QStringLiteral("http://www.onvif.org/ver10/media/wsdl");
const QString c_nsMedia2 = QStringLiteral("http://www.onvif.org/ver20/media/wsdl");
const QString c_nsPtz = QStringLiteral("http://www.onvif.org/ver20/ptz/wsdl");

// Replies are kept whole up to this size; anything an ONVIF camera sends for
// these read-only calls is far below it.
constexpr qsizetype c_maxStoredResponse = 256 * 1024;
// Profiles beyond the first two (main/sub stream) rarely behave differently
// and would only make the probe slower on cameras that are slow to answer.
constexpr int c_maxProbedProfiles = 2;
constexpr int c_requestTimeoutMs = 10000;
constexpr qint64 c_clockSkewWarningSeconds = 5;

// A minimal element tree: enough to read ONVIF replies by local name without
// caring which prefixes the camera chose.
struct XmlElement {
    QString name;
    QHash<QString, QString> attributes;
    QString text;
    std::vector<XmlElement> children;

    const XmlElement* child(QStringView localName) const
    {
        for (const auto& c : children) {
            if (c.name == localName) {
                return &c;
            }
        }
        return nullptr;
    }

    QString childText(QStringView localName) const
    {
        const XmlElement* c = child(localName);
        return c ? c->text.trimmed() : QString();
    }

    // Follows a path of local names below this element.
    const XmlElement* path(std::initializer_list<QStringView> names) const
    {
        const XmlElement* current = this;
        for (const auto& n : names) {
            current = current->child(n);
            if (!current) {
                return nullptr;
            }
        }
        return current;
    }

    void findAll(QStringView localName, QList<const XmlElement*>* out) const
    {
        for (const auto& c : children) {
            if (c.name == localName) {
                out->append(&c);
            }
            c.findAll(localName, out);
        }
    }

    const XmlElement* find(QStringView localName) const
    {
        for (const auto& c : children) {
            if (c.name == localName) {
                return &c;
            }
            if (const XmlElement* found = c.find(localName)) {
                return found;
            }
        }
        return nullptr;
    }
};

void readElement(QXmlStreamReader& reader, XmlElement* element)
{
    element->name = reader.name().toString();
    for (const auto& attribute : reader.attributes()) {
        element->attributes.insert(attribute.name().toString(), attribute.value().toString());
    }
    while (!reader.atEnd()) {
        const auto token = reader.readNext();
        if (token == QXmlStreamReader::StartElement) {
            element->children.emplace_back();
            readElement(reader, &element->children.back());
        } else if (token == QXmlStreamReader::Characters) {
            element->text += reader.text();
        } else if (token == QXmlStreamReader::EndElement) {
            return;
        }
    }
}

bool parseXml(const QString& xml, XmlElement* root, QString* error)
{
    QXmlStreamReader reader(xml);
    bool haveRoot = false;
    while (!reader.atEnd()) {
        if (reader.readNext() == QXmlStreamReader::StartElement && !haveRoot) {
            readElement(reader, root);
            haveRoot = true;
        }
    }
    if (reader.hasError()) {
        *error = QStringLiteral("line %1, column %2: %3")
                     .arg(reader.lineNumber()).arg(reader.columnNumber()).arg(reader.errorString());
        return false;
    }
    if (!haveRoot) {
        *error = QStringLiteral("empty document");
        return false;
    }
    return true;
}

// The same repair the normal connection applies (see fetchUriWithLeniency):
// XiongMai-based firmware puts unescaped '&' in stream URLs.
QString repairXml(const QString& xml)
{
    static const QRegularExpression strayAmp(
        QStringLiteral("&(?!(?:amp|lt|gt|quot|apos|#[0-9]+|#x[0-9a-fA-F]+);)"));
    QString repaired = xml;
    repaired.replace(strayAmp, QStringLiteral("&amp;"));
    return repaired;
}

QString xmlEscape(const QString& in)
{
    QString out = in;
    out.replace(QLatin1Char('&'), QLatin1String("&amp;"));
    out.replace(QLatin1Char('<'), QLatin1String("&lt;"));
    out.replace(QLatin1Char('>'), QLatin1String("&gt;"));
    out.replace(QLatin1Char('"'), QLatin1String("&quot;"));
    return out;
}

QString hostOf(const QString& hostname)
{
    return QUrl(QStringLiteral("http://%1/").arg(hostname)).host();
}

bool isNotAuthorized(const QJsonObject& result)
{
    if (result.value(QLatin1String("httpStatus")).toInt() == 401) {
        return true;
    }
    const QJsonObject fault = result.value(QLatin1String("soapFault")).toObject();
    for (const auto& key : {QLatin1String("code"), QLatin1String("subcode"), QLatin1String("reason")}) {
        const QString value = fault.value(key).toString();
        if (value.contains(QLatin1String("NotAuthorized"), Qt::CaseInsensitive)
                || value.contains(QLatin1String("not authorized"), Qt::CaseInsensitive)
                || value.contains(QLatin1String("FailedAuthentication"), Qt::CaseInsensitive)) {
            return true;
        }
    }
    return false;
}

QJsonObject videoEncoderSummary(const XmlElement* encoder)
{
    QJsonObject out;
    if (!encoder) {
        return out;
    }
    out.insert(QStringLiteral("encoding"), encoder->childText(u"Encoding"));
    if (const XmlElement* resolution = encoder->child(u"Resolution")) {
        out.insert(QStringLiteral("resolution"), QStringLiteral("%1x%2")
                   .arg(resolution->childText(u"Width"), resolution->childText(u"Height")));
    }
    if (const XmlElement* rate = encoder->child(u"RateControl")) {
        const QString fps = rate->childText(u"FrameRateLimit");
        if (!fps.isEmpty()) {
            out.insert(QStringLiteral("frameRateLimit"), fps);
        }
        const QString bitrate = rate->childText(u"BitrateLimit");
        if (!bitrate.isEmpty()) {
            out.insert(QStringLiteral("bitrateLimit"), bitrate);
        }
    }
    return out;
}

} // namespace

OnvifProbe::OnvifProbe(QObject* parent) :
    QObject(parent),
    m_nam(new QNetworkAccessManager(this))
{
    // HTTP Digest/Basic: answer the first challenge of each reply with the
    // camera's credentials. Not answering a second one makes a wrong password
    // end in a 401 instead of an endless loop.
    connect(m_nam, &QNetworkAccessManager::authenticationRequired, this,
    [this](QNetworkReply* reply, QAuthenticator* authenticator) {
        if (reply->property("onvifProbeAuthTried").toBool() || m_username.isEmpty()) {
            return;
        }
        reply->setProperty("onvifProbeAuthTried", true);
        authenticator->setUser(m_username);
        authenticator->setPassword(m_password);
    });
}

OnvifProbe::~OnvifProbe()
{
    cancel();
}

bool OnvifProbe::isRunning() const
{
    return m_running;
}

int OnvifProbe::completedSteps() const
{
    return m_completedSteps;
}

QString OnvifProbe::currentStep() const
{
    return m_currentStep;
}

QString OnvifProbe::report() const
{
    return m_report;
}

QVariantMap OnvifProbe::summary() const
{
    return m_summary;
}

void OnvifProbe::start(const QString& hostname, const QString& username, const QString& password)
{
    cancel();

    m_hostname = hostname.trimmed();
    m_username = username;
    m_password = password;
    m_deviceEndpoint = QStringLiteral("http://%1/onvif/device_service").arg(m_hostname);

    m_steps = QJsonArray();
    m_findings = QJsonArray();
    m_camera = QJsonObject();
    m_services = QJsonArray();
    m_endpoints.clear();
    m_endpoints.insert(QStringLiteral("device"), m_deviceEndpoint);
    m_mediaProfiles.clear();
    m_media2Profiles.clear();
    m_serialNumber.clear();
    m_clockSkewSeconds = 0;
    m_clockKnown = false;
    m_usedHttpAuth = false;
    m_wsSecurityRejected = false;
    m_completedSteps = 0;
    m_report.clear();
    m_summary.clear();
    emit reportChanged();

    m_running = true;
    emit runningChanged();

    // ONVIF allows GetSystemDateAndTime and GetServices without credentials
    // ("pre-auth"); asking for them first also tells us the camera's clock,
    // which WS-UsernameToken authentication depends on.
    enqueue({QStringLiteral("GetSystemDateAndTime"), QStringLiteral("device"), QString(),
             QStringLiteral("GetSystemDateAndTime"), c_nsDevice, QString(), false,
    [this](bool ok, const QString& xml) {
        if (!ok) {
            return;
        }
        XmlElement root;
        QString error;
        if (!parseXml(xml, &root, &error)) {
            return;
        }
        const XmlElement* utc = root.find(u"UTCDateTime");
        if (!utc) {
            addFinding(QStringLiteral("clock-no-utc"), QStringLiteral("info"),
                       QStringLiteral("GetSystemDateAndTime did not include UTCDateTime."));
            return;
        }
        const XmlElement* date = utc->child(u"Date");
        const XmlElement* time = utc->child(u"Time");
        if (!date || !time) {
            return;
        }
        const QDateTime cameraTime(QDate(date->childText(u"Year").toInt(), date->childText(u"Month").toInt(),
                                         date->childText(u"Day").toInt()),
                                   QTime(time->childText(u"Hour").toInt(), time->childText(u"Minute").toInt(),
                                         time->childText(u"Second").toInt()),
                                   QTimeZone::utc());
        if (!cameraTime.isValid()) {
            return;
        }
        m_clockSkewSeconds = QDateTime::currentDateTimeUtc().secsTo(cameraTime);
        m_clockKnown = true;
        if (qAbs(m_clockSkewSeconds) > c_clockSkewWarningSeconds) {
            addFinding(QStringLiteral("clock-skew"), QStringLiteral("warning"),
                       QStringLiteral("The camera clock differs %1 s from this computer. WS-UsernameToken "
                                      "authentication can fail on cameras that check the token time; the "
                                      "probe compensates for it, the normal connection does not.")
                           .arg(m_clockSkewSeconds));
        }
    }});

    enqueue({QStringLiteral("GetServices"), QStringLiteral("device"), QString(),
             QStringLiteral("GetServices"), c_nsDevice,
             QStringLiteral("<m:IncludeCapability>true</m:IncludeCapability>"), false,
    [this](bool ok, const QString& xml) {
        if (!ok) {
            addFinding(QStringLiteral("getservices-failed"), QStringLiteral("warning"),
                       QStringLiteral("GetServices failed. The camera is probably ONVIF 1.x or does not "
                                      "implement it; the app falls back to GetCapabilities."));
            return;
        }
        XmlElement root;
        QString error;
        if (!parseXml(xml, &root, &error)) {
            return;
        }
        QList<const XmlElement*> services;
        root.findAll(u"Service", &services);
        const QString reachedHost = hostOf(m_hostname);
        for (const XmlElement* service : std::as_const(services)) {
            const QString ns = service->childText(u"Namespace");
            const QString xAddr = service->childText(u"XAddr");
            QString version;
            if (const XmlElement* v = service->child(u"Version")) {
                version = QStringLiteral("%1.%2").arg(v->childText(u"Major"), v->childText(u"Minor"));
            }
            m_services.append(QJsonObject{{QStringLiteral("namespace"), ns},
                                          {QStringLiteral("version"), version},
                                          {QStringLiteral("xAddr"), xAddr}});

            QString key;
            if (ns == c_nsDevice) {
                key = QStringLiteral("device");
            } else if (ns == c_nsMedia) {
                key = QStringLiteral("media");
            } else if (ns == c_nsMedia2) {
                key = QStringLiteral("media2");
            } else if (ns == c_nsPtz) {
                key = QStringLiteral("ptz");
            }
            QUrl url(xAddr);
            if (url.isValid() && !url.host().isEmpty() && url.host() != reachedHost) {
                addFinding(QStringLiteral("xaddr-host-mismatch"), QStringLiteral("warning"),
                           QStringLiteral("Service %1 reports the address %2, but the camera was reached "
                                          "at %3. The app rewrites the host.")
                               .arg(ns, xAddr, m_hostname));
                url.setHost(reachedHost);
            }
            if (!key.isEmpty() && key != QLatin1String("device") && url.isValid()) {
                m_endpoints.insert(key, url.toString());
            }
        }
        if (services.isEmpty()) {
            addFinding(QStringLiteral("getservices-empty"), QStringLiteral("warning"),
                       QStringLiteral("GetServices answered without any Service element."));
        }
    }});

    enqueue({QStringLiteral("GetCapabilities"), QStringLiteral("device"), QString(),
             QStringLiteral("GetCapabilities"), c_nsDevice,
             QStringLiteral("<m:Category>All</m:Category>"), true,
    [this](bool ok, const QString& xml) {
        if (!ok) {
            return;
        }
        XmlElement root;
        QString error;
        if (!parseXml(xml, &root, &error)) {
            return;
        }
        const XmlElement* capabilities = root.find(u"Capabilities");
        if (!capabilities) {
            return;
        }
        const QString reachedHost = hostOf(m_hostname);
        const QList<QPair<QString, QString>> mapping = {
            {QStringLiteral("Media"), QStringLiteral("media")},
            {QStringLiteral("PTZ"), QStringLiteral("ptz")},
        };
        for (const auto& [element, key] : mapping) {
            const XmlElement* service = capabilities->child(element);
            if (!service) {
                continue;
            }
            QUrl url(service->childText(u"XAddr"));
            if (!url.isValid() || url.host().isEmpty()) {
                continue;
            }
            if (url.host() != reachedHost) {
                url.setHost(reachedHost);
            }
            if (!m_endpoints.contains(key)) {
                m_endpoints.insert(key, url.toString());
            }
        }
    }});

    enqueue({QStringLiteral("GetDeviceInformation"), QStringLiteral("device"), QString(),
             QStringLiteral("GetDeviceInformation"), c_nsDevice, QString(), true,
    [this](bool ok, const QString& xml) {
        if (ok) {
            XmlElement root;
            QString error;
            if (parseXml(xml, &root, &error)) {
                if (const XmlElement* info = root.find(u"GetDeviceInformationResponse")) {
                    m_camera.insert(QStringLiteral("manufacturer"), info->childText(u"Manufacturer"));
                    m_camera.insert(QStringLiteral("model"), info->childText(u"Model"));
                    m_camera.insert(QStringLiteral("firmwareVersion"), info->childText(u"FirmwareVersion"));
                    m_camera.insert(QStringLiteral("hardwareId"), info->childText(u"HardwareId"));
                    m_serialNumber = info->childText(u"SerialNumber");
                }
            }
        }
        planAfterServices();
    }});

    runNext();
}

void OnvifProbe::planAfterServices()
{
    if (!m_endpoints.contains(QStringLiteral("media")) && !m_endpoints.contains(QStringLiteral("media2"))) {
        // Neither GetServices nor GetCapabilities told us where the media
        // service lives. Many cheap cameras serve everything on one endpoint,
        // so try that rather than give up.
        addFinding(QStringLiteral("media-endpoint-unknown"), QStringLiteral("warning"),
                   QStringLiteral("No media service address was reported; trying the device service "
                                  "address instead."));
        m_endpoints.insert(QStringLiteral("media"), m_deviceEndpoint);
    }
    if (m_endpoints.contains(QStringLiteral("media"))) {
        planMedia();
    }
    if (m_endpoints.contains(QStringLiteral("media2"))) {
        planMedia2();
    }
    if (m_endpoints.contains(QStringLiteral("ptz"))) {
        planPtz();
    }
}

void OnvifProbe::planMedia()
{
    enqueue({QStringLiteral("Media: GetProfiles"), QStringLiteral("media"), QString(),
             QStringLiteral("GetProfiles"), c_nsMedia, QString(), true,
    [this](bool ok, const QString& xml) {
        if (!ok) {
            return;
        }
        XmlElement root;
        QString error;
        if (!parseXml(xml, &root, &error)) {
            return;
        }
        QList<const XmlElement*> profiles;
        root.findAll(u"Profiles", &profiles);
        QJsonArray summaries;
        for (const XmlElement* profile : std::as_const(profiles)) {
            const QString token = profile->attributes.value(QStringLiteral("token"));
            if (token.isEmpty()) {
                continue;
            }
            m_mediaProfiles.append(token);
            QJsonObject summary = videoEncoderSummary(profile->child(u"VideoEncoderConfiguration"));
            summary.insert(QStringLiteral("token"), token);
            summary.insert(QStringLiteral("name"), profile->childText(u"Name"));
            summary.insert(QStringLiteral("hasPtzConfiguration"), profile->child(u"PTZConfiguration") != nullptr);
            summary.insert(QStringLiteral("hasAudioEncoder"), profile->child(u"AudioEncoderConfiguration") != nullptr);
            summaries.append(summary);
        }
        m_camera.insert(QStringLiteral("mediaProfiles"), summaries);
        if (m_mediaProfiles.isEmpty()) {
            addFinding(QStringLiteral("no-media-profiles"), QStringLiteral("warning"),
                       QStringLiteral("Media GetProfiles returned no profile with a token."));
            return;
        }

        const QList<QPair<QString, QString>> transports = {
            {QStringLiteral("UDP"), QStringLiteral("UDP (RTP unicast)")},
            {QStringLiteral("RTSP"), QStringLiteral("RTSP (TCP)")},
            {QStringLiteral("HTTP"), QStringLiteral("RTSP over HTTP")},
        };
        for (const QString& token : m_mediaProfiles.mid(0, c_maxProbedProfiles)) {
            const QString escapedToken = xmlEscape(token);
            for (const auto& [protocol, label] : transports) {
                enqueue({QStringLiteral("Media: GetStreamUri %1, %2").arg(token, label),
                         QStringLiteral("media"), QString(), QStringLiteral("GetStreamUri"), c_nsMedia,
                         QStringLiteral("<m:StreamSetup><tt:Stream>RTP-Unicast</tt:Stream>"
                                        "<tt:Transport><tt:Protocol>%1</tt:Protocol></tt:Transport>"
                                        "</m:StreamSetup><m:ProfileToken>%2</m:ProfileToken>")
                             .arg(protocol, escapedToken),
                         true, nullptr});
            }
            enqueue({QStringLiteral("Media: GetSnapshotUri %1").arg(token), QStringLiteral("media"), QString(),
                     QStringLiteral("GetSnapshotUri"), c_nsMedia,
                     QStringLiteral("<m:ProfileToken>%1</m:ProfileToken>").arg(escapedToken), true, nullptr});
        }
        if (m_endpoints.contains(QStringLiteral("ptz"))) {
            enqueue({QStringLiteral("PTZ: GetStatus %1").arg(m_mediaProfiles.first()), QStringLiteral("ptz"),
                     QString(), QStringLiteral("GetStatus"), c_nsPtz,
                     QStringLiteral("<m:ProfileToken>%1</m:ProfileToken>").arg(xmlEscape(m_mediaProfiles.first())),
                     true, nullptr});
        }
    }});
}

void OnvifProbe::planMedia2()
{
    enqueue({QStringLiteral("Media2: GetProfiles"), QStringLiteral("media2"), QString(),
             QStringLiteral("GetProfiles"), c_nsMedia2, QStringLiteral("<m:Type>All</m:Type>"), true,
    [this](bool ok, const QString& xml) {
        if (!ok) {
            return;
        }
        XmlElement root;
        QString error;
        if (!parseXml(xml, &root, &error)) {
            return;
        }
        QList<const XmlElement*> profiles;
        root.findAll(u"Profiles", &profiles);
        QJsonArray summaries;
        for (const XmlElement* profile : std::as_const(profiles)) {
            const QString token = profile->attributes.value(QStringLiteral("token"));
            if (token.isEmpty()) {
                continue;
            }
            m_media2Profiles.append(token);
            QJsonObject summary = videoEncoderSummary(profile->path({u"Configurations", u"VideoEncoder"}));
            summary.insert(QStringLiteral("token"), token);
            summary.insert(QStringLiteral("name"), profile->childText(u"Name"));
            summaries.append(summary);
        }
        m_camera.insert(QStringLiteral("media2Profiles"), summaries);

        for (const QString& token : m_media2Profiles.mid(0, c_maxProbedProfiles)) {
            const QString escapedToken = xmlEscape(token);
            for (const QString& protocol : {QStringLiteral("RtspUnicast"), QStringLiteral("RTSP")}) {
                enqueue({QStringLiteral("Media2: GetStreamUri %1, %2").arg(token, protocol),
                         QStringLiteral("media2"), QString(), QStringLiteral("GetStreamUri"), c_nsMedia2,
                         QStringLiteral("<m:Protocol>%1</m:Protocol><m:ProfileToken>%2</m:ProfileToken>")
                             .arg(protocol, escapedToken),
                         true, nullptr});
            }
            enqueue({QStringLiteral("Media2: GetSnapshotUri %1").arg(token), QStringLiteral("media2"), QString(),
                     QStringLiteral("GetSnapshotUri"), c_nsMedia2,
                     QStringLiteral("<m:ProfileToken>%1</m:ProfileToken>").arg(escapedToken), true, nullptr});
        }
    }});
}

void OnvifProbe::planPtz()
{
    enqueue({QStringLiteral("PTZ: GetNodes"), QStringLiteral("ptz"), QString(),
             QStringLiteral("GetNodes"), c_nsPtz, QString(), true,
    [this](bool ok, const QString& xml) {
        if (!ok) {
            return;
        }
        XmlElement root;
        QString error;
        if (!parseXml(xml, &root, &error)) {
            return;
        }
        QList<const XmlElement*> nodes;
        root.findAll(u"PTZNode", &nodes);
        QJsonArray summaries;
        for (const XmlElement* node : std::as_const(nodes)) {
            QJsonObject summary;
            summary.insert(QStringLiteral("token"), node->attributes.value(QStringLiteral("token")));
            QJsonArray spaces;
            if (const XmlElement* supported = node->child(u"SupportedPTZSpaces")) {
                for (const auto& space : supported->children) {
                    if (!spaces.contains(space.name)) {
                        spaces.append(space.name);
                    }
                }
            }
            summary.insert(QStringLiteral("supportedSpaces"), spaces);
            summary.insert(QStringLiteral("homeSupported"), node->childText(u"HomeSupported"));
            summary.insert(QStringLiteral("maximumNumberOfPresets"), node->childText(u"MaximumNumberOfPresets"));
            summaries.append(summary);
        }
        m_camera.insert(QStringLiteral("ptzNodes"), summaries);
    }});
    enqueue({QStringLiteral("PTZ: GetConfigurations"), QStringLiteral("ptz"), QString(),
             QStringLiteral("GetConfigurations"), c_nsPtz, QString(), true, nullptr});
}

void OnvifProbe::cancel()
{
    ++m_generation;
    m_queue.clear();
    if (m_reply) {
        m_reply->abort();
        m_reply = nullptr;
    }
    if (m_running) {
        m_running = false;
        m_currentStep.clear();
        emit progressChanged();
        emit runningChanged();
    }
}

void OnvifProbe::enqueue(Step step)
{
    m_queue.append(std::move(step));
}

void OnvifProbe::runNext()
{
    if (!m_running) {
        return;
    }
    if (m_queue.isEmpty()) {
        finishProbe();
        return;
    }
    Step step = m_queue.takeFirst();
    step.endpoint = serviceEndpoint(step.service);
    m_currentStep = step.name;
    emit progressChanged();
    sendStep(step, step.authenticate && !m_username.isEmpty());
}

QString OnvifProbe::serviceEndpoint(const QString& service) const
{
    return m_endpoints.value(service, m_deviceEndpoint);
}

QString OnvifProbe::wsSecurityHeader() const
{
    QByteArray nonce(16, Qt::Uninitialized);
    QRandomGenerator::global()->fillRange(reinterpret_cast<quint32*>(nonce.data()), 4);
    // Use the camera's clock when we know it: the probe should see past a
    // wrong camera clock (that is reported as a finding instead).
    const QDateTime now = QDateTime::currentDateTimeUtc().addSecs(m_clockKnown ? m_clockSkewSeconds : 0);
    const QByteArray created = now.toString(Qt::ISODate).toUtf8();
    const QByteArray digest = QCryptographicHash::hash(QByteArray(nonce + created + m_password.toUtf8()),
                                                       QCryptographicHash::Sha1).toBase64();
    return QStringLiteral(
        "<s:Header><Security s:mustUnderstand=\"1\" "
        "xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd\">"
        "<UsernameToken><Username>%1</Username>"
        "<Password Type=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0#PasswordDigest\">%2</Password>"
        "<Nonce EncodingType=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0#Base64Binary\">%3</Nonce>"
        "<Created xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd\">%4</Created>"
        "</UsernameToken></Security></s:Header>")
        .arg(xmlEscape(m_username), QString::fromLatin1(digest),
             QString::fromLatin1(nonce.toBase64()), QString::fromLatin1(created));
}

void OnvifProbe::sendStep(const Step& step, bool withWsSecurity)
{
    const QString operation = QStringLiteral(
        "<m:%1 xmlns:m=\"%2\" xmlns:tt=\"http://www.onvif.org/ver10/schema\">%3</m:%1>")
        .arg(step.operation, step.serviceNamespace, step.body);
    const QByteArray envelope = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\">%1<s:Body>%2</s:Body></s:Envelope>")
        .arg(withWsSecurity ? wsSecurityHeader() : QString(), operation).toUtf8();

    QNetworkRequest request((QUrl(step.endpoint)));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/soap+xml; charset=utf-8; action=\"%1/%2\"")
                          .arg(step.serviceNamespace, step.operation));
    request.setTransferTimeout(c_requestTimeoutMs);

    QNetworkReply* reply = m_nam->post(request, envelope);
    reply->setProperty("onvifProbeWsSecurity", withWsSecurity);
    m_reply = reply;

    auto timer = std::make_shared<QElapsedTimer>();
    timer->start();
    const quint64 generation = m_generation;
    connect(reply, &QNetworkReply::finished, this, [this, reply, step, timer, generation]() {
        reply->deleteLater();
        if (generation != m_generation) {
            return;  // cancelled or restarted meanwhile
        }
        m_reply = nullptr;
        finishStep(step, reply, timer->elapsed(), reply->property("onvifProbeAuthTried").toBool());
    });
}

void OnvifProbe::finishStep(const Step& step, QNetworkReply* reply, qint64 elapsedMs, bool httpAuthChallenged)
{
    const bool usedWsSecurity = reply->property("onvifProbeWsSecurity").toBool();
    const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
    const QByteArray raw = reply->readAll();
    const QString response = QString::fromUtf8(raw);

    QJsonObject result;
    result.insert(QStringLiteral("name"), step.name);
    result.insert(QStringLiteral("service"), step.service);
    result.insert(QStringLiteral("operation"), step.operation);
    result.insert(QStringLiteral("endpoint"), step.endpoint);
    result.insert(QStringLiteral("requestBody"), step.body);
    result.insert(QStringLiteral("authentication"),
                  usedWsSecurity ? QStringLiteral("ws-usernametoken") : QStringLiteral("none"));
    result.insert(QStringLiteral("httpAuthChallenge"), httpAuthChallenged);
    result.insert(QStringLiteral("durationMs"), elapsedMs);
    result.insert(QStringLiteral("httpStatus"), httpStatus);
    result.insert(QStringLiteral("contentType"),
                  reply->header(QNetworkRequest::ContentTypeHeader).toString());
    if (reply->error() != QNetworkReply::NoError) {
        result.insert(QStringLiteral("networkError"), reply->errorString());
    }
    result.insert(QStringLiteral("response"), response.left(c_maxStoredResponse));
    if (response.size() > c_maxStoredResponse) {
        result.insert(QStringLiteral("responseTruncatedFrom"), response.size());
    }
    if (httpAuthChallenged) {
        m_usedHttpAuth = true;
    }

    // Parse strictly first, the way KDSoap would; then with the repair the app
    // applies, so the report shows whether that repair is enough.
    XmlElement root;
    QString parseError;
    QString usableXml;
    bool wellFormed = false;
    if (!raw.isEmpty()) {
        wellFormed = parseXml(response, &root, &parseError);
        if (wellFormed) {
            usableXml = response;
        } else {
            const QString repaired = repairXml(response);
            QString repairError;
            root = XmlElement();
            const bool repairedOk = parseXml(repaired, &root, &repairError);
            result.insert(QStringLiteral("xmlError"), parseError);
            result.insert(QStringLiteral("recoveredByLenientParser"), repairedOk);
            if (repairedOk) {
                usableXml = repaired;
            }
            addFinding(QStringLiteral("invalid-xml"), QStringLiteral("warning"),
                       repairedOk ? QStringLiteral("The reply is not well-formed XML; escaping stray '&' "
                                                   "characters repairs it (see xmlError in the step).")
                                  : QStringLiteral("The reply is not well-formed XML, and escaping stray '&' "
                                                   "characters does not repair it (see xmlError in the step)."),
                       step.name);
        }
    }
    result.insert(QStringLiteral("xmlWellFormed"), wellFormed);

    if (!usableXml.isEmpty()) {
        if (const XmlElement* fault = root.find(u"Fault")) {
            QJsonObject faultObject;
            // SOAP 1.2
            if (const XmlElement* code = fault->child(u"Code")) {
                faultObject.insert(QStringLiteral("code"), code->childText(u"Value"));
                if (const XmlElement* subcode = code->child(u"Subcode")) {
                    QString sub = subcode->childText(u"Value");
                    if (const XmlElement* inner = subcode->child(u"Subcode")) {
                        sub += QStringLiteral(" / ") + inner->childText(u"Value");
                    }
                    faultObject.insert(QStringLiteral("subcode"), sub);
                }
            }
            if (const XmlElement* reason = fault->child(u"Reason")) {
                faultObject.insert(QStringLiteral("reason"), reason->childText(u"Text"));
            }
            // SOAP 1.1
            if (fault->child(u"faultcode")) {
                faultObject.insert(QStringLiteral("code"), fault->childText(u"faultcode"));
                faultObject.insert(QStringLiteral("reason"), fault->childText(u"faultstring"));
                addFinding(QStringLiteral("soap11-fault"), QStringLiteral("info"),
                           QStringLiteral("SOAP 1.1 fault returned for a SOAP 1.2 request."), step.name);
            }
            result.insert(QStringLiteral("soapFault"), faultObject);
        }
        const QString contentType = result.value(QLatin1String("contentType")).toString();
        if (contentType.startsWith(QLatin1String("text/xml"), Qt::CaseInsensitive)) {
            addFinding(QStringLiteral("content-type-text-xml"), QStringLiteral("info"),
                       QStringLiteral("Reply uses Content-Type text/xml (SOAP 1.1) instead of "
                                      "application/soap+xml."), step.name);
        }
    }

    QString outcome;
    if (result.contains(QLatin1String("soapFault"))) {
        outcome = QStringLiteral("soap-fault");
    } else if (reply->error() != QNetworkReply::NoError) {
        outcome = httpStatus > 0 ? QStringLiteral("http-error") : QStringLiteral("network-error");
    } else if (usableXml.isEmpty()) {
        outcome = QStringLiteral("invalid-xml");
    } else {
        outcome = QStringLiteral("ok");
    }
    result.insert(QStringLiteral("outcome"), outcome);
    const bool ok = outcome == QLatin1String("ok");

    // Inspect URIs handed out for streams and snapshots.
    if (ok && (step.operation == QLatin1String("GetStreamUri") || step.operation == QLatin1String("GetSnapshotUri"))) {
        // Media2 puts the URI directly in <Uri>; Media1 in <MediaUri><Uri>.
        const XmlElement* uriElement = root.find(u"Uri");
        const QString uri = uriElement ? uriElement->text.trimmed() : QString();
        result.insert(QStringLiteral("uri"), uri);
        if (uri.isEmpty()) {
            addFinding(QStringLiteral("empty-uri"), QStringLiteral("warning"),
                       QStringLiteral("The request succeeded but returned no URI."), step.name);
        } else {
            const QUrl url(uri);
            if (!url.host().isEmpty() && url.host() != hostOf(m_hostname)) {
                addFinding(QStringLiteral("uri-host-mismatch"), QStringLiteral("warning"),
                           QStringLiteral("The returned URI points to host %1 instead of the camera address "
                                          "%2. The app rewrites the host.")
                               .arg(url.host(), hostOf(m_hostname)),
                           step.name);
            }
            static const QRegularExpression queryCredentials(
                QStringLiteral("\\b(user|username|password|pwd)="), QRegularExpression::CaseInsensitiveOption);
            if (uri.contains(queryCredentials)) {
                addFinding(QStringLiteral("uri-embedded-credentials"), QStringLiteral("info"),
                           QStringLiteral("The returned URI carries credentials in its path or query "
                                          "(XiongMai style)."), step.name);
            }
        }
    }

    // ONVIF lets GetSystemDateAndTime and GetServices run without credentials.
    // Cameras that insist on them are non-compliant, but usually work when the
    // credentials are sent anyway: retry once to find out.
    const bool retryWithCredentials = !ok && !step.authenticate && !m_username.isEmpty()
            && isNotAuthorized(result);

    if (!ok && !retryWithCredentials) {
        const QJsonObject fault = result.value(QLatin1String("soapFault")).toObject();
        QString detail = fault.value(QLatin1String("reason")).toString();
        if (detail.isEmpty()) {
            detail = fault.value(QLatin1String("subcode")).toString();
        }
        if (detail.isEmpty()) {
            detail = result.value(QLatin1String("networkError")).toString();
        }
        if (detail.isEmpty()) {
            detail = outcome;
        }
        addFinding(QStringLiteral("step-failed"), QStringLiteral("warning"),
                   QStringLiteral("Request failed: %1").arg(detail), step.name);
    }

    m_steps.append(result);
    ++m_completedSteps;
    emit progressChanged();

    if (retryWithCredentials) {
        addFinding(QStringLiteral("preauth-requires-auth"), QStringLiteral("warning"),
                   QStringLiteral("Requires authentication, although ONVIF allows it without "
                                  "credentials."), step.name);
        Step retry = step;
        retry.name = step.name + QStringLiteral(" (with credentials)");
        retry.authenticate = true;
        m_queue.prepend(retry);
        runNext();
        return;
    }
    if (!ok && usedWsSecurity && isNotAuthorized(result)) {
        m_wsSecurityRejected = true;
    }

    if (step.onDone) {
        step.onDone(ok, usableXml);
    }
    runNext();
}

void OnvifProbe::addFinding(const QString& id, const QString& severity, const QString& message,
                            const QString& stepName)
{
    // The same problem usually shows up on every profile and transport; list
    // it once with the affected steps instead of repeating it.
    for (qsizetype i = 0; i < m_findings.size(); ++i) {
        QJsonObject object = m_findings.at(i).toObject();
        if (object.value(QLatin1String("id")).toString() != id
                || object.value(QLatin1String("message")).toString() != message) {
            continue;
        }
        if (!stepName.isEmpty()) {
            QJsonArray steps = object.value(QLatin1String("steps")).toArray();
            if (!steps.contains(stepName)) {
                steps.append(stepName);
            }
            object.insert(QStringLiteral("steps"), steps);
            m_findings.replace(i, object);
        }
        return;
    }
    QJsonObject finding{{QStringLiteral("id"), id},
                        {QStringLiteral("severity"), severity},
                        {QStringLiteral("message"), message}};
    if (!stepName.isEmpty()) {
        finding.insert(QStringLiteral("steps"), QJsonArray{stepName});
    }
    m_findings.append(finding);
}

QJsonObject OnvifProbe::environment() const
{
    return QJsonObject{
        {QStringLiteral("application"), QCoreApplication::applicationName()},
        {QStringLiteral("applicationVersion"), QCoreApplication::applicationVersion()},
        {QStringLiteral("qtVersion"), QString::fromLatin1(qVersion())},
        {QStringLiteral("operatingSystem"), QSysInfo::prettyProductName()},
        {QStringLiteral("kernel"), QString(QSysInfo::kernelType() + QLatin1Char(' ') + QSysInfo::kernelVersion())},
        {QStringLiteral("cpuArchitecture"), QSysInfo::currentCpuArchitecture()},
    };
}

void OnvifProbe::finishProbe()
{
    if (m_usedHttpAuth) {
        addFinding(QStringLiteral("http-auth"), QStringLiteral("info"),
                   QStringLiteral("The camera asked for HTTP authentication (Digest/Basic) on at least "
                                  "one request."));
    }
    if (m_wsSecurityRejected) {
        addFinding(QStringLiteral("ws-security-rejected"), QStringLiteral("warning"),
                   QStringLiteral("At least one request with WS-UsernameToken credentials was rejected as "
                                  "not authorized. Check the ONVIF username and password."));
    }

    int succeeded = 0;
    int failed = 0;
    for (const auto& step : std::as_const(m_steps)) {
        if (step.toObject().value(QLatin1String("outcome")).toString() == QLatin1String("ok")) {
            ++succeeded;
        } else {
            ++failed;
        }
    }

    QJsonObject clock{{QStringLiteral("known"), m_clockKnown}};
    if (m_clockKnown) {
        clock.insert(QStringLiteral("skewSeconds"), m_clockSkewSeconds);
    }

    QJsonObject report{
        {QStringLiteral("reportFormat"), QStringLiteral("onvifviewer-diagnostic-report")},
        {QStringLiteral("reportVersion"), 1},
        {QStringLiteral("generatedAt"), QDateTime::currentDateTimeUtc().toString(Qt::ISODate)},
        {QStringLiteral("environment"), environment()},
        {QStringLiteral("camera"), m_camera},
        {QStringLiteral("clock"), clock},
        {QStringLiteral("services"), m_services},
        {QStringLiteral("findings"), m_findings},
        {QStringLiteral("stepsSucceeded"), succeeded},
        {QStringLiteral("stepsFailed"), failed},
        {QStringLiteral("steps"), m_steps},
    };

    OnvifReportSanitizer sanitizer;
    sanitizer.addSecret(m_password, QStringLiteral("[PASSWORD]"));
    sanitizer.addSecret(m_username, QStringLiteral("[USERNAME]"), OnvifReportSanitizer::Match::WholeWord);
    sanitizer.addSecret(m_serialNumber, QStringLiteral("[SERIAL]"), OnvifReportSanitizer::Match::Substring, 4);
    const QString host = hostOf(m_hostname);
    if (QHostAddress(host).isNull()) {
        // A name such as "frontdoor.home.lan"; IP addresses are handled generically.
        sanitizer.addSecret(host, QStringLiteral("[CAMERA-HOST]"));
    }
    const QJsonObject sanitized = sanitizer.sanitize(QJsonValue(report)).toObject();

    m_report = QString::fromUtf8(QJsonDocument(sanitized).toJson(QJsonDocument::Indented));

    const QJsonObject camera = sanitized.value(QLatin1String("camera")).toObject();
    m_summary = QVariantMap{
        {QStringLiteral("manufacturer"), camera.value(QLatin1String("manufacturer")).toString()},
        {QStringLiteral("model"), camera.value(QLatin1String("model")).toString()},
        {QStringLiteral("firmwareVersion"), camera.value(QLatin1String("firmwareVersion")).toString()},
        {QStringLiteral("stepsSucceeded"), succeeded},
        {QStringLiteral("stepsFailed"), failed},
        {QStringLiteral("findings"), sanitized.value(QLatin1String("findings")).toArray().toVariantList()},
    };

    // Drop the credentials as soon as they are no longer needed.
    m_password.clear();
    m_username.clear();

    m_running = false;
    m_currentStep.clear();
    emit progressChanged();
    emit reportChanged();
    emit runningChanged();
    emit finished();
}

QString OnvifProbe::saveReport(const QUrl& fileUrl) const
{
    const QString path = fileUrl.isLocalFile() ? fileUrl.toLocalFile() : fileUrl.toString();
    if (m_report.isEmpty() || path.isEmpty()) {
        return QString();
    }
    QFile file(path);
    if (!file.open(QIODevice::WriteOnly | QIODevice::Truncate)) {
        return QString();
    }
    const QByteArray data = m_report.toUtf8();
    if (file.write(data) != data.size()) {
        return QString();
    }
    return QDir::toNativeSeparators(path);
}

QString OnvifProbe::suggestedFileName() const
{
    static const QRegularExpression unsafe(QStringLiteral("[^A-Za-z0-9_-]+"));
    QStringList parts{QStringLiteral("onvif-report")};
    for (const auto& key : {QStringLiteral("manufacturer"), QStringLiteral("model")}) {
        QString value = m_summary.value(key).toString();
        value.replace(unsafe, QStringLiteral("-"));
        value = value.left(40);
        if (!value.isEmpty() && value != QLatin1String("-")) {
            parts.append(value);
        }
    }
    parts.append(QDate::currentDate().toString(QStringLiteral("yyyyMMdd")));
    return parts.join(QLatin1Char('-')) + QStringLiteral(".json");
}
