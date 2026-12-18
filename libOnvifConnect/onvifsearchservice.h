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
#ifndef ONVIFSEARCHSERVICE_H
#define ONVIFSEARCHSERVICE_H

#include "onvifconnect_export.h"
#include <QDateTime>
#include <QList>
#include <QObject>
#include <QString>

class OnvifDeviceConnection;

// One recording on the camera's own storage (usually its SD card), as the
// ONVIF Search service (Profile G) reports it. A camera typically keeps one
// recording per video source that spans everything on the card.
struct ONVIFCONNECT_EXPORT OnvifRecordingInfo {
    QString token;
    QString sourceName;
    // Span of the recorded data, in UTC. Gaps inside it are not reported.
    QDateTime earliest;
    QDateTime latest;
    bool isRecording = false; // the camera is still writing to it
};

class OnvifSearchServicePrivate;
class ONVIFCONNECT_EXPORT OnvifSearchService : public QObject
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(OnvifSearchService)
    QScopedPointer<OnvifSearchServicePrivate> const d_ptr;
public:
    explicit OnvifSearchService(const QString& endpointAddress, OnvifDeviceConnection* parent);
    ~OnvifSearchService() override;

    // Lists every recording on the device (FindRecordings, then
    // GetRecordingSearchResults until the search completes). The answer
    // arrives through recordingsFound or searchFailed; a call while a search
    // is running waits for that one. Errors here never drop the connection.
    void findRecordings();

signals:
    void recordingsFound(const QList<OnvifRecordingInfo>& recordings);
    void searchFailed(const QString& errorString);
};

#endif // ONVIFSEARCHSERVICE_H
