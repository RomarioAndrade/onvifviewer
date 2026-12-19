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
#ifndef ONVIFDEVICE_H
#define ONVIFDEVICE_H

#include "onvifdeviceconnection.h"
#include "onvifmediaprofile.h"
#include "onvifdeviceinformation.h"
#include "onvifsnapshotdownloader.h"
#include "onvifrecorder.h"
#include <QHash>
#include <QElapsedTimer>
#include <QTimer>
#include <QObject>
#include <QUrl>
#include <QVariantList>

class SofiaConnection;
class SofiaMediaServer;

class OnvifDevice : public QObject
{
    Q_OBJECT
    // "onvif" (default) or "sofia" — selects the camera backend. Sofia is the
    // native XiongMai/DVRIP protocol for cameras with no working ONVIF.
    Q_PROPERTY(QString deviceType READ deviceType WRITE setDeviceType NOTIFY deviceTypeChanged)
    Q_PROPERTY(QString deviceName READ deviceName WRITE setDeviceName NOTIFY deviceNameChanged)
    Q_PROPERTY(QString hostName READ hostName WRITE setHostName NOTIFY hostNameChanged)
    Q_PROPERTY(QString userName READ userName WRITE setUserName NOTIFY userNameChanged)
    Q_PROPERTY(QString password READ password WRITE setPassword NOTIFY passwordChanged)
    Q_PROPERTY(bool preferContinuousMove READ preferContinuousMove WRITE setPreferContinuousMove NOTIFY preferContinuousMoveChanged)
    // Reverse the PTZ direction per axis, for cameras mounted upside down or
    // whose firmware moves the opposite way from the arrow pressed.
    Q_PROPERTY(bool invertPan READ invertPan WRITE setInvertPan NOTIFY invertPanChanged)
    Q_PROPERTY(bool invertTilt READ invertTilt WRITE setInvertTilt NOTIFY invertTiltChanged)
    Q_PROPERTY(QString preferredVideoStreamProtocol READ preferredVideoStreamProtocol WRITE setPreferredVideoStreamProtocol NOTIFY preferredVideoStreamProtocolChanged)
    Q_PROPERTY(QString manualStreamUri READ manualStreamUri WRITE setManualStreamUri NOTIFY manualStreamUriChanged)
    Q_PROPERTY(bool showInMosaic READ showInMosaic WRITE setShowInMosaic NOTIFY showInMosaicChanged)
    // Display correction for cameras mounted sideways or upside down. The
    // rotation is clockwise in 90 degree steps; the flips are applied after
    // the rotation, in screen coordinates.
    Q_PROPERTY(int displayRotation READ displayRotation WRITE setDisplayRotation NOTIFY displayRotationChanged)
    Q_PROPERTY(bool flipHorizontal READ flipHorizontal WRITE setFlipHorizontal NOTIFY flipHorizontalChanged)
    Q_PROPERTY(bool flipVertical READ flipVertical WRITE setFlipVertical NOTIFY flipVerticalChanged)
    // Digital zoom and pan of the displayed feed, per camera. zoomFactor is
    // 1.0 (whole frame) to 8.0; panX/panY are normalised offsets in the range
    // -1..1, where +/-1 reaches the edge of the zoomed frame.
    Q_PROPERTY(qreal zoomFactor READ zoomFactor WRITE setZoomFactor NOTIFY zoomFactorChanged)
    Q_PROPERTY(qreal panX READ panX WRITE setPanX NOTIFY panXChanged)
    Q_PROPERTY(qreal panY READ panY WRITE setPanY NOTIFY panYChanged)
    Q_PROPERTY(QString errorString READ errorString NOTIFY errorStringChanged)
    // True while the connection is lost and the device retries on its own
    // (network failures only; a rejected login is not retried). errorString
    // keeps the last error until the camera is back.
    Q_PROPERTY(bool reconnecting READ reconnecting NOTIFY reconnectingChanged)
    Q_PROPERTY(OnvifDeviceInformation* deviceInformation READ deviceInformation NOTIFY deviceInformationChanged)
    Q_PROPERTY(bool supportsSnapshotUri READ supportsSnapshotUri NOTIFY supportsSnapshotUriChanged)
    Q_PROPERTY(QUrl snapshotUri READ snapshotUri NOTIFY snapshotUriChanged)
    Q_PROPERTY(QUrl streamUri READ streamUri NOTIFY streamUriChanged)
    Q_PROPERTY(bool isPanTiltSupported READ isPanTiltSupported NOTIFY ptzCapabilitiesChanged)
    Q_PROPERTY(bool isPtzHomeSupported READ isPtzHomeSupported NOTIFY ptzCapabilitiesChanged)
    Q_PROPERTY(bool isZoomSupported READ isZoomSupported NOTIFY ptzCapabilitiesChanged)
    Q_PROPERTY(OnvifSnapshotDownloader* snapshotDownloader READ snapshotDownloader NOTIFY snapshotDownloaderChanged)
    Q_PROPERTY(QVariantList profiles READ profiles NOTIFY profilesChanged)
    Q_PROPERTY(QString selectedProfileToken READ selectedProfileToken WRITE setSelectedProfileToken NOTIFY selectedProfileTokenChanged)
    // Recording (ONVIF only): drives an ffmpeg subprocess that stream-copies the
    // RTSP feed to a file. canRecord gates the UI to connected ONVIF cameras.
    Q_PROPERTY(bool canRecord READ canRecord NOTIFY canRecordChanged)
    Q_PROPERTY(bool isRecording READ isRecording NOTIFY isRecordingChanged)
    Q_PROPERTY(QString recordingFile READ recordingFile NOTIFY recordingFileChanged)
    Q_PROPERTY(QString recordingError READ recordingError NOTIFY recordingErrorChanged)
    // The camera offers the recordings on its own storage (SD card) through
    // ONVIF Profile G (Search and Replay services). ONVIF cameras only.
    Q_PROPERTY(bool supportsSdCard READ supportsSdCard NOTIFY supportsSdCardChanged)
    // Camera system information for the "Camera information" dialog, filled
    // by requestSystemInfo(). A list of {key, value} maps in display order;
    // the UI translates known keys and shows unknown ones as they are. Sofia
    // reports many more fields than ONVIF's GetDeviceInformation.
    // systemInfoError is "not-connected", "timeout" or a technical message.
    Q_PROPERTY(QVariantList systemInfo READ systemInfo NOTIFY systemInfoChanged)
    Q_PROPERTY(bool systemInfoLoading READ systemInfoLoading NOTIFY systemInfoChanged)
    Q_PROPERTY(QString systemInfoError READ systemInfoError NOTIFY systemInfoChanged)
public:
    explicit OnvifDevice(QObject* parent = nullptr);

    Q_INVOKABLE void connectToDevice();
    Q_INVOKABLE void reconnectToDevice();

    QString deviceType() const;
    void setDeviceType(const QString& deviceType);

    OnvifDeviceInformation* deviceInformation() const;
    OnvifSnapshotDownloader* snapshotDownloader() const;
    bool supportsSnapshotUri() const;
    QUrl snapshotUri() const;
    QUrl streamUri() const;
    QString errorString() const;
    bool reconnecting() const;

    QString deviceName() const;
    void setDeviceName(const QString& deviceName);

    QString hostName() const;
    void setHostName(const QString& hostName);

    QString userName() const;
    void setUserName(const QString& userName);

    QString password() const;
    void setPassword(const QString& password);

    bool isPanTiltSupported() const;
    bool isPtzHomeSupported() const;
    bool isZoomSupported() const;

    bool preferContinuousMove() const;
    void setPreferContinuousMove(bool preferContinuousMove);

    bool invertPan() const;
    void setInvertPan(bool invertPan);
    bool invertTilt() const;
    void setInvertTilt(bool invertTilt);

    QString preferredVideoStreamProtocol() const;
    void setPreferredVideoStreamProtocol(const QString& preferredVideoStreamProtocol);

    QString manualStreamUri() const;
    void setManualStreamUri(const QString& manualStreamUri);

    bool showInMosaic() const;
    void setShowInMosaic(bool showInMosaic);

    int displayRotation() const;
    void setDisplayRotation(int displayRotation);

    bool flipHorizontal() const;
    void setFlipHorizontal(bool flipHorizontal);

    bool flipVertical() const;
    void setFlipVertical(bool flipVertical);

    qreal zoomFactor() const;
    void setZoomFactor(qreal zoomFactor);

    qreal panX() const;
    void setPanX(qreal panX);

    qreal panY() const;
    void setPanY(qreal panY);

    // Return to the unzoomed, centred view.
    Q_INVOKABLE void resetView();

    QVariantList profiles() const;
    QString selectedProfileToken() const;
    void setSelectedProfileToken(const QString& token);

    bool canRecord() const;
    bool isRecording() const;
    QString recordingFile() const;
    QString recordingError() const;

    bool supportsSdCard() const;
    // The ONVIF connection, for the SD card classes. Not for QML.
    OnvifDeviceConnection* connection() { return &m_connection; }

    // Start recording into `folder` (empty = default Movies folder).
    // `segmentSeconds` > 0 splits the capture into files of that length. When
    // `preferSubstream` is set, the lowest-resolution profile is recorded (its
    // stream URI is resolved on demand) so the file is smaller than the live
    // preview; it falls back to the current stream if there is no distinct
    // substream or its URI cannot be resolved. No-op for Sofia devices.
    Q_INVOKABLE void startRecording(const QString& folder = QString(), int segmentSeconds = 0,
                                    bool preferSubstream = false);
    Q_INVOKABLE void stopRecording();
    // The camera part of this device's recording file names, for finding its
    // recordings in the folder.
    Q_INVOKABLE QString recordingBaseName() const;

    QVariantList systemInfo() const;
    bool systemInfoLoading() const;
    QString systemInfoError() const;
    // ONVIF: shows what GetDeviceInformation reported on connect. Sofia: asks
    // the camera for its SystemInfo over the native protocol.
    Q_INVOKABLE void requestSystemInfo();

    void initByUrl(const QUrl& url);

signals:
    void deviceTypeChanged(const QString& deviceType);
    void deviceNameChanged(const QString& deviceName);
    void hostNameChanged(const QString& hostName);
    void userNameChanged(const QString& userName);
    void passwordChanged(const QString& password);
    void preferContinuousMoveChanged(bool preferContinuousMove);
    void invertPanChanged(bool invertPan);
    void invertTiltChanged(bool invertTilt);
    void preferredVideoStreamProtocolChanged(const QString& preferredVideoStreamProtocol);
    void manualStreamUriChanged(const QString& manualStreamUri);
    void showInMosaicChanged(bool showInMosaic);
    void displayRotationChanged(int displayRotation);
    void flipHorizontalChanged(bool flipHorizontal);
    void flipVerticalChanged(bool flipVertical);
    void zoomFactorChanged(qreal zoomFactor);
    void panXChanged(qreal panX);
    void panYChanged(qreal panY);
    void errorStringChanged(const QString& errorString);
    void reconnectingChanged(bool reconnecting);
    void deviceInformationChanged(OnvifDeviceInformation* deviceInformation);
    void supportsSnapshotUriChanged(bool supportsSnapshotUri);
    void snapshotUriChanged(const QUrl& url);
    void streamUriChanged(const QUrl& url);
    void snapshotDownloaderChanged(OnvifSnapshotDownloader* snapshotDownloader);
    void ptzCapabilitiesChanged();
    void profilesChanged();
    void selectedProfileTokenChanged(const QString& token);
    void canRecordChanged(bool canRecord);
    void isRecordingChanged(bool isRecording);
    void recordingFileChanged(const QString& recordingFile);
    void recordingErrorChanged(const QString& recordingError);
    void supportsSdCardChanged();
    void systemInfoChanged();

public slots:
    void ptzUp();
    void ptzDown();
    void ptzLeft();
    void ptzRight();
    void ptzMove(float xFraction, float yFraction);
    void ptzStartMove(float xFraction, float yFraction);
    void ptzStartZoom(float direction);
    void ptzHome();
    void ptzSaveHomePosition();
    void ptzStop();
    void ptzZoomIn();
    void ptzZoomOut();

private slots:
    void servicesAvailable();
    void deviceInformationAvailable(const OnvifDeviceInformation& deviceInformation);
    void profileListAvailable(const QList<OnvifMediaProfile>& profileList);
    void onRecordStreamUriReady(const QUrl& streamUri);
    void onRecordStreamUriFailed();

private:
    bool isSofia() const { return m_deviceType == QLatin1String("sofia"); }
    QString sofiaStreamType() const;
    void ensureSofia();
    void sofiaPtz(const QString& command, bool hold = false);

    // Automatic reconnection (see the reconnecting property).
    QString currentConnectionError() const;
    void onConnectionErrorChanged();
    void connectionRestored();
    void scheduleReconnect();
    void stopAutoReconnect();
    void attemptReconnect();
    void setReconnecting(bool reconnecting);

    // Pick the lowest-resolution profile (the substream); returns an empty
    // profile when there is no distinct one to switch to.
    OnvifMediaProfile substreamProfile() const;
    // Hand `uri` to the recorder with the pending folder/segment settings.
    void beginRecording(const QUrl& uri);

    OnvifDeviceConnection m_connection;
    QString m_deviceType = QStringLiteral("onvif");
    SofiaConnection* m_sofia = nullptr;       // native PTZ/control (lazy)
    SofiaMediaServer* m_sofiaMedia = nullptr; // native video → local HTTP (lazy)
    QString m_sofiaLastPtz;                    // command to send Stop for
    bool m_ptzActive = false;                  // a continuous move needs a Stop
    QString m_deviceName;
    QString m_hostName;
    QString m_userName;
    QString m_password;
    bool m_preferContinuousMove;
    bool m_invertPan = false;
    bool m_invertTilt = false;
    QString m_preferredVideoStreamProtocol;
    QString m_manualStreamUri;
    bool m_showInMosaic = false;
    int m_displayRotation = 0;
    bool m_flipHorizontal = false;
    bool m_flipVertical = false;
    qreal m_zoomFactor = 1.0;
    qreal m_panX = 0.0;
    qreal m_panY = 0.0;
    QList<OnvifMediaProfile> m_profileList;
    QString m_preferredProfileToken;
    OnvifMediaProfile m_selectedMediaProfile;

    // Substream recording: resolved stream URIs cached per profile token, plus
    // the request/params in flight while an on-demand URI is being fetched.
    QHash<QString, QUrl> m_recordUriCache;
    QString m_pendingRecordFolder;
    int m_pendingRecordSegmentSeconds = 0;
    QString m_pendingRecordProfileToken;
    bool m_recordRequestInFlight = false;

    void setSystemInfo(const QVariantList& info, const QString& error);
    void updateOnvifSystemInfo();
    QVariantList m_systemInfo;
    bool m_systemInfoLoading = false;
    QString m_systemInfoError;
    QTimer* m_systemInfoTimeout = nullptr;

    QTimer* m_reconnectTimer = nullptr;
    int m_reconnectAttempt = 0;
    bool m_reconnecting = false;
    QString m_lastConnectionError;
    // Since when the camera has been answering; a connection that holds for a
    // while resets the back-off, one that drops again at once does not.
    QElapsedTimer m_connectedSince;

    void applyProfile(const OnvifMediaProfile& profile);
    OnvifDeviceInformation* m_cachedDeviceInformation;
    QTimer m_ptzStopTimer;
    OnvifSnapshotDownloader* m_cachedSnapshotDownloader;
    OnvifRecorder* m_recorder;
};

#endif // ONVIFDEVICE_H
