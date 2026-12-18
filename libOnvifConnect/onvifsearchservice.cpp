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
#include "onvifsearchservice.h"

#include "onvifdeviceconnection_p.h"
#include <QDebug>
#include "wsdl_search.h"

using namespace OnvifSoapSearch;

namespace {
// How long the camera keeps a search alive between our requests, and how long
// it may hold one GetRecordingSearchResults before answering. Both stay well
// below the SOAP request timeout.
const QString c_keepAliveTime = QStringLiteral("PT30S");
const QString c_waitTime = QStringLiteral("PT5S");
// A camera that never reports "Completed" must not keep us polling forever.
constexpr int c_maxResultRequests = 20;

QDateTime toUtc(const KDDateTime& value)
{
    const QDateTime dateTime(value);
    return dateTime.isValid() ? dateTime.toUTC() : QDateTime();
}
}

class OnvifSearchServicePrivate
{
    Q_DISABLE_COPY(OnvifSearchServicePrivate)
    Q_DECLARE_PUBLIC(OnvifSearchService)
private:
    OnvifSearchServicePrivate(OnvifSearchService* service, OnvifDeviceConnection* device) :
        q_ptr(service),
        device(device)
    {;}

    OnvifSearchService* const q_ptr;
    OnvifDeviceConnection* device;
    SearchBindingService soapService;

    // The search in progress: its job token, the recordings collected so far
    // and how many result requests it has taken.
    QString searchToken;
    QList<OnvifRecordingInfo> found;
    int resultRequests = 0;
    bool searching = false;

    void requestResults();
    void finish();
    void fail(const QString& what, const KDSoapMessage& fault);
    void endSearch();

    void findRecordingsDone(const TSE__FindRecordingsResponse& parameters);
    void getRecordingSearchResultsDone(const TSE__GetRecordingSearchResultsResponse& parameters);
};

OnvifSearchService::OnvifSearchService(const QString& endpointAddress, OnvifDeviceConnection* parent) :
    QObject(parent),
    d_ptr(new OnvifSearchServicePrivate(this, parent))
{
    Q_D(OnvifSearchService);
    d->soapService.setEndPoint(endpointAddress);
    d->device->d_ptr->applyRequestTimeout(d->soapService.clientInterface());

    connect(&d->soapService, &SearchBindingService::findRecordingsDone,
    this, [d](const TSE__FindRecordingsResponse& parameters) {
        d->findRecordingsDone(parameters);
    });
    connect(&d->soapService, &SearchBindingService::findRecordingsError,
    this, [d](const KDSoapMessage& fault) {
        d->fail(QStringLiteral("FindRecordings"), fault);
    });
    connect(&d->soapService, &SearchBindingService::getRecordingSearchResultsDone,
    this, [d](const TSE__GetRecordingSearchResultsResponse& parameters) {
        d->getRecordingSearchResultsDone(parameters);
    });
    connect(&d->soapService, &SearchBindingService::getRecordingSearchResultsError,
    this, [d](const KDSoapMessage& fault) {
        d->fail(QStringLiteral("GetRecordingSearchResults"), fault);
    });
    // EndSearch only frees the job on the camera; nothing waits for it.
    connect(&d->soapService, &SearchBindingService::endSearchError,
    this, [](const KDSoapMessage& fault) {
        qDebug() << "ONVIF EndSearch failed (ignored):" << fault.faultAsString();
    });
}

OnvifSearchService::~OnvifSearchService() = default;

void OnvifSearchService::findRecordings()
{
    Q_D(OnvifSearchService);
    if (d->searching) {
        // The search in progress answers this request too.
        return;
    }
    d->searching = true;
    d->searchToken.clear();
    d->found.clear();
    d->resultRequests = 0;

    TSE__FindRecordings request;
    // An empty scope matches every recording on the device.
    request.setScope(TT__SearchScope());
    request.setKeepAliveTime(c_keepAliveTime);
    d->device->d_ptr->updateSoapCredentials(d->soapService.clientInterface());
    d->soapService.asyncFindRecordings(request);
}

void OnvifSearchServicePrivate::findRecordingsDone(const TSE__FindRecordingsResponse& parameters)
{
    if (!searching) {
        return;
    }
    searchToken = parameters.searchToken().value().value();
    requestResults();
}

void OnvifSearchServicePrivate::requestResults()
{
    ++resultRequests;
    TSE__GetRecordingSearchResults request;
    request.setSearchToken(TT__JobToken(TT__ReferenceToken(searchToken)));
    request.setWaitTime(c_waitTime);
    device->d_ptr->updateSoapCredentials(soapService.clientInterface());
    soapService.asyncGetRecordingSearchResults(request);
}

void OnvifSearchServicePrivate::getRecordingSearchResultsDone(const TSE__GetRecordingSearchResultsResponse& parameters)
{
    if (!searching) {
        return;
    }
    const TT__FindRecordingResultList results = parameters.resultList();
    const auto informationList = results.recordingInformation();
    for (const TT__RecordingInformation& information : informationList) {
        OnvifRecordingInfo info;
        info.token = information.recordingToken().value().value();
        info.sourceName = information.source().name().value();
        if (info.sourceName.isEmpty()) {
            info.sourceName = information.source().sourceId();
        }
        info.earliest = toUtc(information.earliestRecording());
        info.latest = toUtc(information.latestRecording());
        // Some cameras leave the recording-wide span out and only give it
        // per track: take the widest span of those.
        const auto tracks = information.track();
        for (const TT__TrackInformation& track : tracks) {
            const QDateTime from = toUtc(track.dataFrom());
            const QDateTime to = toUtc(track.dataTo());
            if (from.isValid() && (!info.earliest.isValid() || from < info.earliest)) {
                info.earliest = from;
            }
            if (to.isValid() && (!info.latest.isValid() || to > info.latest)) {
                info.latest = to;
            }
        }
        info.isRecording = information.recordingStatus().type() == TT__RecordingStatus::Recording;
        if (info.token.isEmpty()) {
            continue;
        }
        // A repeated result (some cameras resend them) replaces the old one.
        bool replaced = false;
        for (OnvifRecordingInfo& existing : found) {
            if (existing.token == info.token) {
                existing = info;
                replaced = true;
            }
        }
        if (!replaced) {
            found.append(info);
        }
    }

    if (results.searchState().type() == TT__SearchState::Completed
            || resultRequests >= c_maxResultRequests) {
        finish();
    } else {
        requestResults();
    }
}

void OnvifSearchServicePrivate::finish()
{
    Q_Q(OnvifSearchService);
    endSearch();
    emit q->recordingsFound(found);
}

void OnvifSearchServicePrivate::fail(const QString& what, const KDSoapMessage& fault)
{
    Q_Q(OnvifSearchService);
    if (!searching) {
        return;
    }
    // Recordings already collected are still useful when a camera breaks off
    // a search half way.
    if (!found.isEmpty()) {
        qWarning() << "ONVIF" << what << "failed; keeping the recordings found so far:"
                   << fault.faultAsString();
        finish();
        return;
    }
    endSearch();
    qWarning() << "ONVIF" << what << "failed:" << fault.faultAsString();
    emit q->searchFailed(fault.faultAsString());
}

void OnvifSearchServicePrivate::endSearch()
{
    searching = false;
    if (searchToken.isEmpty()) {
        return;
    }
    TSE__EndSearch request;
    request.setSearchToken(TT__JobToken(TT__ReferenceToken(searchToken)));
    searchToken.clear();
    device->d_ptr->updateSoapCredentials(soapService.clientInterface());
    soapService.asyncEndSearch(request);
}
