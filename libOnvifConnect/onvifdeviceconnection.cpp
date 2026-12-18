/* Copyright (C) 2018 Casper Meijn <casper@meijn.net>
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
#include "onvifdeviceconnection_p.h"

#include <KDSoapClient/KDSoapAuthentication.h>
#include "onvifdeviceservice.h"
#include "onvifmediaservice.h"
#include "onvifmedia2service.h"
#include "onvifptzservice.h"
#include "onvifreplayservice.h"
#include "onvifsearchservice.h"
#include <QCryptographicHash>
#include <QDateTime>
#include <QDebug>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QRandomGenerator>
#include <QRegularExpression>
#include <QUrl>
#include <QXmlStreamReader>
#include <type_traits>
#include "wsdl_devicemgmt.h"
#include "wsdl_media.h"
#include "wsdl_media2.h"
#include "wsdl_ptz.h"

using namespace OnvifSoapDevicemgmt;

#define Q_FUNC_INFO_AS_STRING (QString(static_cast<const char*>(Q_FUNC_INFO)))

const QString OnvifDeviceConnectionPrivate::c_baseEndpointURI = QLatin1String("http://%1/onvif/device_service");

OnvifDeviceConnectionPrivate::OnvifDeviceConnectionPrivate(OnvifDeviceConnection* connection) :
    q_ptr(connection)
{;}

OnvifDeviceConnection::OnvifDeviceConnection(QObject* parent) :
    QObject(parent),
    d_ptr(new OnvifDeviceConnectionPrivate(this))
{
    Q_D(OnvifDeviceConnection);
    connect(&d->soapService, &DeviceBindingService::getServicesDone,
    [d](const OnvifSoapDevicemgmt::TDS__GetServicesResponse & parameters) {
        d->getServicesDone(parameters);
    });
    connect(&d->soapService, &DeviceBindingService::getServicesError,
    [d](const KDSoapMessage & fault) {
        d->getServicesError(fault);
    });
    connect(&d->soapService, &DeviceBindingService::getCapabilitiesDone,
    [d](const OnvifSoapDevicemgmt::TDS__GetCapabilitiesResponse & parameters) {
        d->getCapabilitiesDone(parameters);
    });
    connect(&d->soapService, &DeviceBindingService::getCapabilitiesError,
    [d](const KDSoapMessage & fault) {
        d->getCapabilitiesError(fault);
    });
}

OnvifDeviceConnection::~OnvifDeviceConnection() = default;

void OnvifDeviceConnection::setHostname(const QString& hostname)
{
    Q_D(OnvifDeviceConnection);
    d->hostname = hostname;
    d->soapService.setEndPoint(OnvifDeviceConnectionPrivate::c_baseEndpointURI.arg(hostname));
    d->applyRequestTimeout(d->soapService.clientInterface());
}

void OnvifDeviceConnection::setCredentials(const QString& username, const QString& password)
{
    Q_D(OnvifDeviceConnection);
    d->username = username;
    d->password = password;
}

QString OnvifDeviceConnection::errorString() const
{
    Q_D(const OnvifDeviceConnection);
    return d->errorString;
}

bool OnvifDeviceConnection::isErrorRetryable() const
{
    Q_D(const OnvifDeviceConnection);
    return !d->errorString.isEmpty() && d->errorRetryable;
}

void OnvifDeviceConnection::setRequestTimeout(int msecs)
{
    Q_D(OnvifDeviceConnection);
    d->requestTimeoutMs = msecs;
    d->applyRequestTimeout(d->soapService.clientInterface());
}

void OnvifDeviceConnection::connectToDevice()
{
    Q_D(OnvifDeviceConnection);
    // ONVIF Profile S mandates WS-UsernameToken authentication, therfore we can
    //    assume this is supported unless the GetServiceCapabilities tells otherwise
    d->isUsernameTokenSupported = true;
    d->isHttpDigestSupported = false;

    d->isGetCapabilitiesFinished = false;
    d->isGetServicesFinished = false;

    TDS__GetServices request;
    request.setIncludeCapability(true);
    // Access level pre-auth => no credentials needed.
    // GetCapabilities is issued only once GetServices returns (see
    // getServicesDone/getServicesError): firing both at once is two concurrent
    // requests, and fragile cameras reset the excess.
    d->soapService.asyncGetServices(request);

    d->errorString.clear();
    emit errorStringChanged(d->errorString);
}

void OnvifDeviceConnection::disconnectFromDevice()
{
    Q_D(OnvifDeviceConnection);
    d->isGetCapabilitiesFinished = false;
    d->isGetServicesFinished = false;

    // Drop any pending serialized bring-up steps; they capture service pointers
    // that are about to be deleted.
    d->connectSteps.clear();
    d->connectStepIndex = 0;

    if (d->deviceService) {
        d->deviceService->deleteLater();
    }
    d->deviceService = nullptr;

    if (d->mediaService) {
        d->mediaService->deleteLater();
    }
    d->mediaService = nullptr;

    if (d->media2Service) {
        d->media2Service->deleteLater();
    }
    d->media2Service = nullptr;

    if (d->ptzService) {
        d->ptzService->deleteLater();
    }
    d->ptzService = nullptr;

    if (d->searchService) {
        d->searchService->deleteLater();
    }
    d->searchService = nullptr;

    if (d->replayService) {
        d->replayService->deleteLater();
    }
    d->replayService = nullptr;
}

void OnvifDeviceConnectionPrivate::getServicesDone(const TDS__GetServicesResponse& parameters)
{
    Q_Q(OnvifDeviceConnection);
    const auto& serviceList = parameters.service();
    for (auto& service : serviceList) {
        QUrl xAddrUrl(service.xAddr());
        updateUrlHost(&xAddrUrl);
        if (service.namespace_() == "http://www.onvif.org/ver10/device/wsdl") {
            if (QUrl(service.xAddr()) != QUrl(OnvifDeviceConnectionPrivate::c_baseEndpointURI.arg(hostname))) {
                qWarning() << "Warning: The recieved address of the device service doesn't match the address of the initial connection.";
                qWarning() << "Recieved address:" << QUrl(service.xAddr()).toString();
                qWarning() << "Initial connection:" << QUrl(OnvifDeviceConnectionPrivate::c_baseEndpointURI.arg(hostname)).toString();
            }
            OnvifSoapDevicemgmt::TDS__DeviceServiceCapabilities capabilities;
            capabilities.deserialize(service.capabilities().any());
            isUsernameTokenSupported = capabilities.security().usernameToken();
            isHttpDigestSupported = capabilities.security().httpDigest();
            if (!deviceService) {
                deviceService = new OnvifDeviceService(xAddrUrl.toString(), q);
            }
        } else if (service.namespace_() == "http://www.onvif.org/ver10/media/wsdl") {
            if (!mediaService) {
                mediaService = new OnvifMediaService(xAddrUrl.toString(), q);
            }
            OnvifSoapMedia::TRT__Capabilities capabilities;
            capabilities.deserialize(service.capabilities().any());
            mediaService->setServiceCapabilities(capabilities);
        } else if (service.namespace_() == "http://www.onvif.org/ver20/media/wsdl") {
            if (!media2Service) {
                OnvifSoapMedia2::TR2__Capabilities2 capabilities;
                capabilities.deserialize(service.capabilities().any());
                media2Service = new OnvifMedia2Service(xAddrUrl.toString(), capabilities, q);
            }
        } else if (service.namespace_() == "http://www.onvif.org/ver20/ptz/wsdl") {
            if (!ptzService) {
                ptzService = new OnvifPtzService(xAddrUrl.toString(), q);
            }
            OnvifSoapPtz::TPTZ__Capabilities capabilities;
            capabilities.deserialize(service.capabilities().any());
            ptzService->setServiceCapabilities(capabilities);
        } else if (service.namespace_() == "http://www.onvif.org/ver10/search/wsdl") {
            if (!searchService) {
                searchService = new OnvifSearchService(xAddrUrl.toString(), q);
            }
        } else if (service.namespace_() == "http://www.onvif.org/ver10/replay/wsdl") {
            if (!replayService) {
                replayService = new OnvifReplayService(xAddrUrl.toString(), q);
            }
        }
    }

    isGetServicesFinished = true;
    // Now that GetServices is done, issue GetCapabilities (serialized, not
    // concurrent) and let getCapabilitiesDone/Error trigger checkServicesAvailable.
    soapService.asyncGetCapabilities(TDS__GetCapabilities());
}

namespace {
// KDSoap reports transport failures with the QNetworkReply error as the fault
// code; a real SOAP fault has a textual code ("s:Sender"), which reads as 0.
// SOAP 1.1 keeps the code in <faultcode>, SOAP 1.2 in <Code><Value>.
int faultCodeOf(const KDSoapMessage& fault)
{
    const KDSoapValue soap11 = fault.childValues().child(QLatin1String("faultcode"));
    if (!soap11.isNull()) {
        return soap11.value().toInt();
    }
    return fault.childValues().child(QLatin1String("Code")).childValues()
            .child(QLatin1String("Value")).value().toInt();
}

// No usable answer at all: unreachable, refused, dropped or timed out. Code 5
// (operation canceled) is excluded because old KDSoap versions report a
// refused login that way; KDSoap's own time-out is only recognisable by text.
bool isTransportFailure(const KDSoapMessage& fault)
{
    const int code = faultCodeOf(fault);
    return (code > 0 && code < 100 && code != QNetworkReply::OperationCanceledError)
            || fault.faultAsString().contains(QLatin1String("timed out"), Qt::CaseInsensitive);
}
}

void OnvifDeviceConnectionPrivate::getServicesError(const KDSoapMessage& fault)
{
    if (isTransportFailure(fault)) {
        // The camera did not answer at all; GetCapabilities would only wait
        // for the same time-out again.
        handleSoapError(fault, Q_FUNC_INFO_AS_STRING);
        return;
    }
    // Some older devices don't support the GetServices call, only the GetCapabilities call
    // Therefore we mark the service finished and ignore any error
    isGetServicesFinished = true;
    qDebug() << "The GetServices call failed; this is expected for older ONVIF devices:" << fault.faultAsString();
    // Issue GetCapabilities now (serialized after GetServices).
    soapService.asyncGetCapabilities(TDS__GetCapabilities());
}

void OnvifDeviceConnectionPrivate::getCapabilitiesDone(const TDS__GetCapabilitiesResponse& parameters)
{
    Q_Q(OnvifDeviceConnection);
    if (parameters.capabilities().analytics().xAddr().size()) {
        // Not yet supported
    }
    if (parameters.capabilities().device().xAddr().size()) {
        if (!deviceService) {
            QUrl xAddrUrl(parameters.capabilities().device().xAddr());
            updateUrlHost(&xAddrUrl);
            deviceService = new OnvifDeviceService(xAddrUrl.toString(), q);
        }
        // isUsernameTokenSupported and isHttpDigestSupported are not reported by the GetCapabilities call
    }
    if (parameters.capabilities().events().xAddr().size()) {
        // Not yet supported
    }
    if (parameters.capabilities().imaging().xAddr().size()) {
        // Not yet supported
    }
    if (parameters.capabilities().media().xAddr().size()) {
        if (!mediaService) {
            QUrl xAddrUrl(parameters.capabilities().media().xAddr());
            updateUrlHost(&xAddrUrl);
            mediaService = new OnvifMediaService(xAddrUrl.toString(), q);
        }
        mediaService->setServiceCapabilities(parameters.capabilities().media());
    }
    if (parameters.capabilities().pTZ().xAddr().size()) {
        if (!ptzService) {
            QUrl xAddrUrl(parameters.capabilities().pTZ().xAddr());
            updateUrlHost(&xAddrUrl);
            ptzService = new OnvifPtzService(xAddrUrl.toString(), q);
        }
        ptzService->setServiceCapabilities(parameters.capabilities().pTZ());
    }
    // Profile G services, for devices that only list them here.
    const TT__CapabilitiesExtension extension = parameters.capabilities().extension();
    if (!searchService && !extension.search().xAddr().isEmpty()) {
        QUrl xAddrUrl(extension.search().xAddr());
        updateUrlHost(&xAddrUrl);
        searchService = new OnvifSearchService(xAddrUrl.toString(), q);
    }
    if (!replayService && !extension.replay().xAddr().isEmpty()) {
        QUrl xAddrUrl(extension.replay().xAddr());
        updateUrlHost(&xAddrUrl);
        replayService = new OnvifReplayService(xAddrUrl.toString(), q);
    }

    isGetCapabilitiesFinished = true;
    checkServicesAvailable();
}

void OnvifDeviceConnectionPrivate::getCapabilitiesError(const KDSoapMessage& fault)
{
    handleSoapError(fault, Q_FUNC_INFO_AS_STRING);
}

void OnvifDeviceConnectionPrivate::checkServicesAvailable()
{
    Q_Q(OnvifDeviceConnection);
    if (isGetServicesFinished && isGetCapabilitiesFinished) {
        // Bring the services up one at a time instead of all at once: cheap
        // cameras (hsoap/XiongMai) reset connections when flooded with
        // concurrent ONVIF requests. Each step starts a service and the next
        // step only runs once that service emits connectToServiceFinished.
        // The media services go last because selecting a profile issues extra
        // requests (stream/snapshot URI); keeping them at the tail avoids
        // overlapping those with another service's start-up burst.
        connectSteps.clear();
        connectStepIndex = 0;

        auto addStep = [this, q](auto* service) {
            if (!service) {
                return;
            }
            connectSteps.append([this, q, service]() {
                using ServiceType = std::remove_pointer_t<decltype(service)>;
                QObject::connect(service, &ServiceType::connectToServiceFinished,
                                 q, [this]() { startNextServiceConnect(); },
                                 Qt::SingleShotConnection);
                service->connectToService();
            });
        };

        addStep(deviceService);
        addStep(ptzService);
        addStep(mediaService);
        addStep(media2Service);

        // Emit before the first request fires so the app has wired up its
        // per-service signal handlers by the time replies arrive.
        emit q->servicesAvailable();
        startNextServiceConnect();
    }
}

void OnvifDeviceConnectionPrivate::startNextServiceConnect()
{
    if (connectStepIndex < connectSteps.size()) {
        const auto step = connectSteps.at(connectStepIndex);
        ++connectStepIndex;
        step();
    }
}

OnvifDeviceService* OnvifDeviceConnection::getDeviceService() const
{
    Q_D(const OnvifDeviceConnection);
    return d->deviceService;
}

OnvifMediaService* OnvifDeviceConnection::getMediaService() const
{
    Q_D(const OnvifDeviceConnection);
    return d->mediaService;
}

OnvifMedia2Service* OnvifDeviceConnection::getMedia2Service() const
{
    Q_D(const OnvifDeviceConnection);
    return d->media2Service;
}

OnvifPtzService* OnvifDeviceConnection::getPtzService() const
{
    Q_D(const OnvifDeviceConnection);
    return d->ptzService;
}

OnvifSearchService* OnvifDeviceConnection::getSearchService() const
{
    Q_D(const OnvifDeviceConnection);
    return d->searchService;
}

OnvifReplayService* OnvifDeviceConnection::getReplayService() const
{
    Q_D(const OnvifDeviceConnection);
    return d->replayService;
}

void OnvifDeviceConnectionPrivate::updateUrlHost(QUrl* url)
{
    if (url->scheme() == "http") {
        QUrl origUrl(OnvifDeviceConnectionPrivate::c_baseEndpointURI.arg(hostname));
        if (url->host() != origUrl.host()) {
            // Some cameras report a wrong/internal host in the URL (e.g. their
            // LAN IP behind NAT), so point it back at the host we actually
            // reached. Keep the URL's own port though: services like the
            // snapshot webserver often live on a different port (typically 80)
            // than the ONVIF endpoint (here 8899); forcing the ONVIF port broke
            // the snapshot download.
            url->setHost(origUrl.host());
        }
    }
}

void OnvifDeviceConnectionPrivate::applyRequestTimeout(KDSoapClientInterface* clientInterface) const
{
    clientInterface->setTimeout(requestTimeoutMs);
}

void OnvifDeviceConnectionPrivate::updateSoapCredentials(KDSoapClientInterface* clientInterface)
{
    applyRequestTimeout(clientInterface);
    if (isHttpDigestSupported || isUsernameTokenSupported) {
        KDSoapAuthentication auth;
        auth.setUser(username);
        auth.setPassword(password);
        auth.setUseWSUsernameToken(isUsernameTokenSupported);
        clientInterface->setAuthentication(auth);
    }
    // Some camera's don't require authentication and therefore don't ask for any
}

void OnvifDeviceConnectionPrivate::updateUrlCredentials(QUrl* url)
{
    Q_ASSERT(url);
    url->setUserName(username);
    url->setPassword(password);
}

static QString onvifXmlEscape(const QString& in)
{
    QString out = in;
    out.replace(QLatin1Char('&'), QLatin1String("&amp;"));
    out.replace(QLatin1Char('<'), QLatin1String("&lt;"));
    out.replace(QLatin1Char('>'), QLatin1String("&gt;"));
    out.replace(QLatin1Char('"'), QLatin1String("&quot;"));
    return out;
}

void OnvifDeviceConnectionPrivate::fetchUriWithLeniency(
        const QString& endpoint, const QString& requestBody,
        const std::function<void(const QUrl&)>& onSuccess,
        const std::function<void()>& onFailure)
{
    if (!leniencyNam) {
        leniencyNam = new QNetworkAccessManager(q_ptr);
    }

    // Re-create the same WS-Security UsernameToken (PasswordDigest) header that
    // KDSoap sent, so cameras that require authentication still answer us.
    QString header;
    if (isUsernameTokenSupported && !username.isEmpty()) {
        QByteArray nonce(16, Qt::Uninitialized);
        QRandomGenerator::global()->fillRange(reinterpret_cast<quint32*>(nonce.data()), 4);
        const QByteArray created = QDateTime::currentDateTimeUtc().toString(Qt::ISODate).toUtf8();
        const QByteArray digestInput = nonce + created + password.toUtf8();
        const QByteArray digest = QCryptographicHash::hash(digestInput,
                                                           QCryptographicHash::Sha1).toBase64();
        header = QStringLiteral(
            "<s:Header><Security s:mustUnderstand=\"1\" "
            "xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-secext-1.0.xsd\">"
            "<UsernameToken><Username>%1</Username>"
            "<Password Type=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-username-token-profile-1.0#PasswordDigest\">%2</Password>"
            "<Nonce EncodingType=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-soap-message-security-1.0#Base64Binary\">%3</Nonce>"
            "<Created xmlns=\"http://docs.oasis-open.org/wss/2004/01/oasis-200401-wss-wssecurity-utility-1.0.xsd\">%4</Created>"
            "</UsernameToken></Security></s:Header>")
            .arg(onvifXmlEscape(username), QString::fromLatin1(digest),
                 QString::fromLatin1(nonce.toBase64()), QString::fromLatin1(created));
    }

    const QByteArray envelope = QStringLiteral(
        "<?xml version=\"1.0\" encoding=\"UTF-8\"?>"
        "<s:Envelope xmlns:s=\"http://www.w3.org/2003/05/soap-envelope\">%1<s:Body>%2</s:Body></s:Envelope>")
        .arg(header, requestBody).toUtf8();

    QNetworkRequest request((QUrl(endpoint)));
    request.setHeader(QNetworkRequest::ContentTypeHeader,
                      QStringLiteral("application/soap+xml; charset=utf-8"));
    request.setTransferTimeout(10000);
    QNetworkReply* reply = leniencyNam->post(request, envelope);

    QObject::connect(reply, &QNetworkReply::finished, reply, [reply, onSuccess, onFailure]() {
        reply->deleteLater();
        if (reply->error() != QNetworkReply::NoError) {
            onFailure();
            return;
        }
        QString xml = QString::fromUtf8(reply->readAll());
        // Escape stray ampersands that are not part of a valid XML entity.
        static const QRegularExpression strayAmp(
            QStringLiteral("&(?!(?:amp|lt|gt|quot|apos|#[0-9]+|#x[0-9a-fA-F]+);)"));
        xml.replace(strayAmp, QStringLiteral("&amp;"));

        QString uri;
        QXmlStreamReader reader(xml);
        while (!reader.atEnd()) {
            if (reader.readNext() == QXmlStreamReader::StartElement
                    && reader.name() == QLatin1String("Uri")) {
                uri = reader.readElementText().trimmed();
                break;
            }
        }
        if (uri.isEmpty()) {
            onFailure();
        } else {
            onSuccess(QUrl(uri));
        }
    });
}

void OnvifDeviceConnectionPrivate::handleSoapError(const KDSoapMessage& fault, const QString& location)
{
    Q_Q(OnvifDeviceConnection);
    errorString = "";
    const int faultCode = faultCodeOf(fault);
    const QString faultString = fault.faultAsString();
    // Network failures and HTTP server errors (e.g. a camera still booting)
    // may go away by themselves; SOAP faults and rejected logins do not.
    errorRetryable = isTransportFailure(fault)
            || (faultCode >= QNetworkReply::InternalServerError && faultCode <= QNetworkReply::UnknownServerError);
    if (faultCode == QNetworkReply::OperationCanceledError) {
        errorString = "A possible authentication error. Please install a more recent version of KDSoap for more detailed error message.";
    } else if (faultCode == QNetworkReply::AuthenticationRequiredError
               || faultString.contains(QLatin1String("NotAuthorized"), Qt::CaseInsensitive)) {
        // ter:NotAuthorized is the SOAP-level rejection a camera returns when the
        // WS-UsernameToken credentials don't match. Without this branch it fell
        // through to the raw-fault dump below, which is opaque to the user. Many
        // devices keep a separate ONVIF account, so its password can differ from
        // the web/app login (on some models the ONVIF password is even blank);
        // hint at that instead.
        errorString = "Authentication failed: the camera rejected the credentials. "
                      "Check the username and password. Many cameras use a separate "
                      "ONVIF account, so the ONVIF password may differ from the web/app "
                      "login (on some models it is blank).";
        if (!isHttpDigestSupported && !isUsernameTokenSupported) {
            errorString = "None of the authentication methods are available";
        }
    } else {
        errorString = location + ": " + faultString;
    }
    qCritical() << errorString << "(SOAP fault:" << faultString << ")";
    q->disconnectFromDevice();
    emit q->errorStringChanged(errorString);
}
