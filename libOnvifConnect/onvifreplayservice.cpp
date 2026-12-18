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
#include "onvifreplayservice.h"

#include "onvifdeviceconnection_p.h"
#include <QDebug>
#include <QStringList>
#include "wsdl_replay.h"

using namespace OnvifSoapReplay;

class OnvifReplayServicePrivate
{
    Q_DISABLE_COPY(OnvifReplayServicePrivate)
    Q_DECLARE_PUBLIC(OnvifReplayService)
private:
    OnvifReplayServicePrivate(OnvifReplayService* service, OnvifDeviceConnection* device) :
        q_ptr(service),
        device(device)
    {;}

    OnvifReplayService* const q_ptr;
    OnvifDeviceConnection* device;
    ReplayBindingService soapService;

    // A reply does not say which recording it is for, so the requests go out
    // one at a time; the head of the queue is the one in flight.
    QStringList queue;

    void sendNext();
    void succeed(QUrl uri);
    void getReplayUriError(const KDSoapMessage& fault);
};

OnvifReplayService::OnvifReplayService(const QString& endpointAddress, OnvifDeviceConnection* parent) :
    QObject(parent),
    d_ptr(new OnvifReplayServicePrivate(this, parent))
{
    Q_D(OnvifReplayService);
    d->soapService.setEndPoint(endpointAddress);
    d->device->d_ptr->applyRequestTimeout(d->soapService.clientInterface());

    connect(&d->soapService, &ReplayBindingService::getReplayUriDone,
    this, [d](const TRP__GetReplayUriResponse& parameters) {
        d->succeed(QUrl(parameters.uri()));
    });
    connect(&d->soapService, &ReplayBindingService::getReplayUriError,
    this, [d](const KDSoapMessage& fault) {
        d->getReplayUriError(fault);
    });
}

OnvifReplayService::~OnvifReplayService() = default;

void OnvifReplayService::requestReplayUri(const QString& recordingToken)
{
    Q_D(OnvifReplayService);
    d->queue.append(recordingToken);
    if (d->queue.size() == 1) {
        d->sendNext();
    }
}

void OnvifReplayServicePrivate::sendNext()
{
    if (queue.isEmpty()) {
        return;
    }
    TT__Transport transport;
    transport.setProtocol(TT__TransportProtocol(TT__TransportProtocol::RTSP));
    TT__StreamSetup setup;
    setup.setStream(TT__StreamType(TT__StreamType::RTP_Unicast));
    setup.setTransport(transport);

    TRP__GetReplayUri request;
    request.setStreamSetup(setup);
    request.setRecordingToken(TT__ReferenceToken(queue.first()));
    device->d_ptr->updateSoapCredentials(soapService.clientInterface());
    soapService.asyncGetReplayUri(request);
}

void OnvifReplayServicePrivate::succeed(QUrl uri)
{
    Q_Q(OnvifReplayService);
    if (queue.isEmpty()) {
        return;
    }
    const QString token = queue.takeFirst();
    device->d_ptr->updateUrlHost(&uri);
    if (uri.userInfo().isEmpty()) {
        device->d_ptr->updateUrlCredentials(&uri);
    }
    emit q->replayUriAvailable(token, uri);
    sendNext();
}

static QString xmlEscape(QString text)
{
    text.replace(QLatin1Char('&'), QLatin1String("&amp;"));
    text.replace(QLatin1Char('<'), QLatin1String("&lt;"));
    text.replace(QLatin1Char('>'), QLatin1String("&gt;"));
    return text;
}

void OnvifReplayServicePrivate::getReplayUriError(const KDSoapMessage& fault)
{
    Q_Q(OnvifReplayService);
    if (queue.isEmpty()) {
        return;
    }
    // As for stream URIs: some firmware answers with an unescaped '&' in the
    // URI, which KDSoap refuses to parse. Ask again and read it leniently.
    const QString token = queue.first();
    const QString body = QStringLiteral(
        "<GetReplayUri xmlns=\"http://www.onvif.org/ver10/replay/wsdl\">"
        "<StreamSetup>"
        "<Stream xmlns=\"http://www.onvif.org/ver10/schema\">RTP-Unicast</Stream>"
        "<Transport xmlns=\"http://www.onvif.org/ver10/schema\"><Protocol>RTSP</Protocol></Transport>"
        "</StreamSetup>"
        "<RecordingToken>%1</RecordingToken>"
        "</GetReplayUri>").arg(xmlEscape(token));
    const QString faultString = fault.faultAsString();
    device->d_ptr->fetchUriWithLeniency(
        soapService.clientInterface()->endPoint(), body,
        [this](const QUrl& url) { succeed(url); },
        [this, q, faultString]() {
            if (queue.isEmpty()) {
                return;
            }
            const QString failedToken = queue.takeFirst();
            qWarning() << "ONVIF GetReplayUri failed for" << failedToken << ":" << faultString;
            emit q->replayUriFailed(failedToken, faultString);
            sendNext();
        });
}
