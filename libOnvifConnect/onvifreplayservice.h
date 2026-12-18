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
#ifndef ONVIFREPLAYSERVICE_H
#define ONVIFREPLAYSERVICE_H

#include "onvifconnect_export.h"
#include <QObject>
#include <QUrl>

class OnvifDeviceConnection;

class OnvifReplayServicePrivate;
class ONVIFCONNECT_EXPORT OnvifReplayService : public QObject
{
    Q_OBJECT
    Q_DECLARE_PRIVATE(OnvifReplayService)
    QScopedPointer<OnvifReplayServicePrivate> const d_ptr;
public:
    explicit OnvifReplayService(const QString& endpointAddress, OnvifDeviceConnection* parent);
    ~OnvifReplayService() override;

    // Asks for the RTSP URI that plays back `recordingToken` (GetReplayUri,
    // RTP over RTSP). The URI carries the device credentials. Playing it needs
    // the ONVIF replay extensions to RTSP (see OnvifReplayProxy). Errors here
    // never drop the device connection.
    void requestReplayUri(const QString& recordingToken);

signals:
    void replayUriAvailable(const QString& recordingToken, const QUrl& uri);
    void replayUriFailed(const QString& recordingToken, const QString& errorString);
};

#endif // ONVIFREPLAYSERVICE_H
