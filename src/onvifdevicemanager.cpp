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
#include "onvifdevice.h"
#include "onvifdevicemanager.h"
#include "onvifdeviceservice.h"
#include "onvifmediaservice.h"

#ifdef WITH_KF5_XML_GUI
#include <KAboutApplicationDialog>
#include <KAboutData>
#endif
#include <QPointer>
#include <QSettings>
#include <QStandardPaths>
#include <QUrl>
#include <QQmlContext>

OnvifDeviceManager::OnvifDeviceManager(QObject* parent) :
    QObject(parent)
{
    qRegisterMetaType<QList<OnvifDevice*>> ("QList<OnvifDevice*>");

    QSettings settings;
    m_recordingFolder = settings.value("recording/folder",
        QStandardPaths::writableLocation(QStandardPaths::MoviesLocation)).toString();
    m_recordingSegmentMinutes = settings.value("recording/segmentMinutes", 15).toInt();
    m_recordSubstream = settings.value("recording/substream", false).toBool();

    m_saveTimer.setSingleShot(true);
    m_saveTimer.setInterval(500);
    connect(&m_saveTimer, &QTimer::timeout, this, &OnvifDeviceManager::savePersistedDevices);
}

void OnvifDeviceManager::scheduleSaveDevices()
{
    m_saveTimer.start();
}

QString OnvifDeviceManager::recordingFolder() const
{
    return m_recordingFolder;
}

QUrl OnvifDeviceManager::recordingFolderUrl() const
{
    return QUrl::fromLocalFile(m_recordingFolder);
}

void OnvifDeviceManager::setRecordingFolder(const QString& folder)
{
    QString path = folder;
    // FolderDialog returns a URL. QUrl handles Windows drive letters and UNC
    // paths correctly, unlike manually removing a "file://" prefix.
    const QUrl folderUrl(folder);
    if (folderUrl.isLocalFile()) {
        path = folderUrl.toLocalFile();
    }
    if (m_recordingFolder == path) {
        return;
    }
    m_recordingFolder = path;
    QSettings settings;
    settings.setValue("recording/folder", path);
    emit recordingFolderChanged(m_recordingFolder);
}

int OnvifDeviceManager::recordingSegmentMinutes() const
{
    return m_recordingSegmentMinutes;
}

void OnvifDeviceManager::setRecordingSegmentMinutes(int minutes)
{
    if (minutes < 0) {
        minutes = 0;
    }
    if (m_recordingSegmentMinutes == minutes) {
        return;
    }
    m_recordingSegmentMinutes = minutes;
    QSettings settings;
    settings.setValue("recording/segmentMinutes", minutes);
    emit recordingSegmentMinutesChanged(m_recordingSegmentMinutes);
}

bool OnvifDeviceManager::recordSubstream() const
{
    return m_recordSubstream;
}

void OnvifDeviceManager::setRecordSubstream(bool enabled)
{
    if (m_recordSubstream == enabled) {
        return;
    }
    m_recordSubstream = enabled;
    QSettings settings;
    settings.setValue("recording/substream", enabled);
    emit recordSubstreamChanged(m_recordSubstream);
}

void OnvifDeviceManager::loadDevices()
{
    Q_ASSERT(m_deviceList.isEmpty());

    QSettings settings;
    int size = settings.beginReadArray("devices");
    for (int i = 0; i < size; i++) {
        settings.setArrayIndex(i);
        OnvifDevice* device = createNewDevice();
        device->setDeviceType(settings.value("deviceType", "onvif").toString());
        device->setDeviceName(settings.value("deviceName").toString());
        device->setHostName(settings.value("hostName").toString());
        device->setUserName(settings.value("userName").toString());
        device->setPassword(settings.value("password").toString());
        device->setPreferContinuousMove(settings.value("preferContinuousMove").toBool());
        device->setInvertPan(settings.value("invertPan", false).toBool());
        device->setInvertTilt(settings.value("invertTilt", false).toBool());
        device->setPreferredVideoStreamProtocol(settings.value("preferredVideoStreamProtocol").toString());
        device->setManualStreamUri(settings.value("manualStreamUri").toString());
        device->setShowInMosaic(settings.value("showInMosaic").toBool());
        device->setDisplayRotation(settings.value("displayRotation", 0).toInt());
        device->setFlipHorizontal(settings.value("flipHorizontal", false).toBool());
        device->setFlipVertical(settings.value("flipVertical", false).toBool());
        device->setZoomFactor(settings.value("zoomFactor", 1.0).toDouble());
        device->setPanX(settings.value("panX", 0.0).toDouble());
        device->setPanY(settings.value("panY", 0.0).toDouble());
        device->setSelectedProfileToken(settings.value("profileToken").toString());
        // Loaded devices are already persisted, so interactive changes to
        // their zoom/pan may be auto-saved.
        m_persistedDevices.insert(device);
        device->connectToDevice();
    }
    settings.endArray();
}

void OnvifDeviceManager::saveDevices()
{
    // An explicit save persists every device in the list, including a preview
    // camera the user chose to keep.
    for (OnvifDevice* device : m_deviceList) {
        m_persistedDevices.insert(device);
    }
    savePersistedDevices();
}

void OnvifDeviceManager::savePersistedDevices()
{
    int persistedCount = 0;
    for (OnvifDevice* device : m_deviceList) {
        if (m_persistedDevices.contains(device)) {
            ++persistedCount;
        }
    }

    QSettings settings;
    settings.beginWriteArray("devices", persistedCount);
    int index = 0;
    for (OnvifDevice* device : m_deviceList) {
        if (!m_persistedDevices.contains(device)) {
            continue;
        }
        settings.setArrayIndex(index++);
        settings.setValue("deviceType", device->deviceType());
        settings.setValue("deviceName", device->deviceName());
        settings.setValue("hostName", device->hostName());
        settings.setValue("userName", device->userName());
        settings.setValue("password", device->password());
        settings.setValue("preferContinuousMove", device->preferContinuousMove());
        settings.setValue("invertPan", device->invertPan());
        settings.setValue("invertTilt", device->invertTilt());
        settings.setValue("preferredVideoStreamProtocol", device->preferredVideoStreamProtocol());
        settings.setValue("manualStreamUri", device->manualStreamUri());
        settings.setValue("showInMosaic", device->showInMosaic());
        settings.setValue("displayRotation", device->displayRotation());
        settings.setValue("flipHorizontal", device->flipHorizontal());
        settings.setValue("flipVertical", device->flipVertical());
        settings.setValue("zoomFactor", device->zoomFactor());
        settings.setValue("panX", device->panX());
        settings.setValue("panY", device->panY());
        settings.setValue("profileToken", device->selectedProfileToken());
    }
    settings.endArray();
}

OnvifDevice* OnvifDeviceManager::createNewDevice()
{
    auto* device = new OnvifDevice(this);
    // Zoom/pan are adjusted interactively (outside the settings sheet), so
    // persist them whenever they change, coalesced by m_saveTimer. A device
    // that is not persisted yet (a preview opened from the command line or an
    // unsaved new camera) must not trigger the auto-save.
    auto autoSaveIfPersisted = [this, device]() {
        if (m_persistedDevices.contains(device)) {
            scheduleSaveDevices();
        }
    };
    connect(device, &OnvifDevice::zoomFactorChanged, this, autoSaveIfPersisted);
    connect(device, &OnvifDevice::panXChanged, this, autoSaveIfPersisted);
    connect(device, &OnvifDevice::panYChanged, this, autoSaveIfPersisted);

    m_deviceList.append(device);
    emit deviceListChanged(m_deviceList);
    return device;
}

QList<OnvifDevice*> OnvifDeviceManager::deviceList() const
{
    return m_deviceList;
}

OnvifDevice* OnvifDeviceManager::at(int i)
{
    // The UI uses -1 for "no camera selected" (grid view); be lenient.
    if (i < 0 || i >= m_deviceList.size()) {
        return nullptr;
    }
    return m_deviceList.at(i);
}

int OnvifDeviceManager::appendDevice()
{
    createNewDevice();
    return m_deviceList.count() - 1;
}

void OnvifDeviceManager::removeDevice(int i)
{
    OnvifDevice* device = m_deviceList.takeAt(i);
    m_persistedDevices.remove(device);
    emit deviceListChanged(m_deviceList);
    device->deleteLater();
}

void OnvifDeviceManager::moveDevice(int from, int to)
{
    const int count = static_cast<int>(m_deviceList.size());
    if (from < 0 || from >= count || to < 0 || to >= count || from == to) {
        return;
    }
    emit deviceAboutToBeMoved(from, to);
    m_deviceList.move(from, to);
    emit deviceMoved(from, to);
    scheduleSaveDevices();
}

int OnvifDeviceManager::indexOf(OnvifDevice* device)
{
    return m_deviceList.indexOf(device);
}

int OnvifDeviceManager::size()
{
    return m_deviceList.size();
}

#ifdef WITH_KF5_XML_GUI
void iconLoaderWorkaround()
{
    //TODO: For some reason it is needed to link the KF5::XmlGui library for the theme icons to be loaded correctly in flatpak
    new KAboutApplicationDialog(KAboutData::applicationData(), nullptr);
}
#endif
