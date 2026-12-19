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
#ifndef ONVIFDEVICEMANAGER_H
#define ONVIFDEVICEMANAGER_H

#include <QObject>
#include <QSet>
#include <QTimer>
#include <QUrl>

class OnvifDevice;

class OnvifDeviceManager : public QObject
{
    Q_OBJECT
    Q_PROPERTY(QList<OnvifDevice*> deviceList READ deviceList NOTIFY deviceListChanged)
    Q_PROPERTY(int size READ size NOTIFY deviceListChanged)
    // Folder where recordings are written, shared by all cameras. Persisted in
    // QSettings; defaults to the user's Movies location.
    Q_PROPERTY(QString recordingFolder READ recordingFolder WRITE setRecordingFolder NOTIFY recordingFolderChanged)
    Q_PROPERTY(QUrl recordingFolderUrl READ recordingFolderUrl NOTIFY recordingFolderChanged)
    // Length of each recording segment in minutes, shared by all cameras.
    // Persisted in QSettings; 0 means "don't split" (one continuous file).
    Q_PROPERTY(int recordingSegmentMinutes READ recordingSegmentMinutes WRITE setRecordingSegmentMinutes NOTIFY recordingSegmentMinutesChanged)
    // Record the camera's substream (lowest-resolution profile) instead of the
    // previewed stream, for smaller files. Shared by all cameras; persisted.
    Q_PROPERTY(bool recordSubstream READ recordSubstream WRITE setRecordSubstream NOTIFY recordSubstreamChanged)
public:
    explicit OnvifDeviceManager(QObject* parent = nullptr);

    QList<OnvifDevice*> deviceList() const;
    Q_INVOKABLE OnvifDevice* at(int i);
    Q_INVOKABLE int appendDevice();
    Q_INVOKABLE void removeDevice(int i);
    Q_INVOKABLE int indexOf(OnvifDevice* device);
    // Moves a camera to another position in the list (sidebar drag and
    // drop); the grid and the saved order follow.
    Q_INVOKABLE void moveDevice(int from, int to);
    int size();

    QString recordingFolder() const;
    QUrl recordingFolderUrl() const;
    void setRecordingFolder(const QString& folder);

    int recordingSegmentMinutes() const;
    void setRecordingSegmentMinutes(int minutes);

    bool recordSubstream() const;
    void setRecordSubstream(bool enabled);

    OnvifDevice* createNewDevice();

signals:
    void deviceListChanged(const QList<OnvifDevice*>& deviceList);
    // A move keeps every device, so views move their rows instead of
    // resetting (which would restart every video stream).
    void deviceAboutToBeMoved(int from, int to);
    void deviceMoved(int from, int to);
    void recordingFolderChanged(const QString& recordingFolder);
    void recordingSegmentMinutesChanged(int recordingSegmentMinutes);
    void recordSubstreamChanged(bool recordSubstream);

public slots:
    void loadDevices();
    void saveDevices();

private slots:
    // Zoom/pan change on every wheel notch and drag step; coalesce the
    // QSettings writes instead of saving the whole device list each time.
    void scheduleSaveDevices();

private:
    // Write only devices the user has already persisted (loaded from settings
    // or explicitly saved). This keeps auto-save from persisting an unsaved
    // preview camera.
    void savePersistedDevices();

    QList<OnvifDevice*> m_deviceList;
    QSet<OnvifDevice*> m_persistedDevices;
    QString m_recordingFolder;
    int m_recordingSegmentMinutes = 15;
    bool m_recordSubstream = false;
    QTimer m_saveTimer;
};

#endif // ONVIFDEVICEMANAGER_H
