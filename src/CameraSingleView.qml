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
import net.meijn.onvifviewer 1.0
import org.kde.kirigami as Kirigami
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import QtQuick.Window

// One camera large: name and status on top, live video in the middle and the
// pan/tilt/zoom controls always visible below it (no hidden overlays).
Item {
    id: singleView

    readonly property bool isFullScreen: applicationWindow().visibility === Window.FullScreen
    // Preview audio: a Sofia camera plays its audio as soon as it is
    // selected, other cameras start muted; the speaker button toggles it.
    property bool audioMuted: true
    function resetAudioForSelection() {
        audioMuted = !(selectedDevice && selectedDevice.deviceType === "sofia")
    }
    readonly property var audioSelection: selectedDevice
    onAudioSelectionChanged: resetAudioForSelection()
    Component.onCompleted: resetAudioForSelection()

    // Press-and-hold movement: start on press, stop on release.
    component PtzButton: QQC2.ToolButton {
        property real dx: 0
        property real dy: 0
        icon.width: Kirigami.Units.iconSizes.medium
        icon.height: Kirigami.Units.iconSizes.medium
        onPressed: selectedDevice.ptzStartMove(dx, dy)
        onReleased: selectedDevice.ptzStop()
        onCanceled: selectedDevice.ptzStop()
    }

    CameraInfoDialog {
        id: cameraInfoDialog
    }

    // Leave fullscreen with Escape.
    Shortcut {
        sequence: "Esc"
        enabled: singleView.visible && singleView.isFullScreen
        onActivated: applicationWindow().visibility = Window.Windowed
    }

    // Let the user know where recordings go, and surface failures.
    Connections {
        target: selectedDevice
        ignoreUnknownSignals: true
        function onIsRecordingChanged() {
            if (selectedDevice.isRecording)
                showPassiveNotification(i18n("Recording to %1", selectedDevice.recordingFile))
            else if (!selectedDevice.recordingError)
                showPassiveNotification(i18n("Recording saved to %1", selectedDevice.recordingFile))
        }
        function onRecordingErrorChanged() {
            if (selectedDevice.recordingError)
                showPassiveNotification(i18n("Recording error: %1", selectedDevice.recordingError))
        }
    }

    ColumnLayout {
        anchors.fill: parent
        anchors.margins: Kirigami.Units.smallSpacing
        spacing: Kirigami.Units.smallSpacing

        RowLayout {
            Layout.fillWidth: true
            Layout.fillHeight: false
            spacing: Kirigami.Units.smallSpacing

            Kirigami.Heading {
                level: 2
                text: selectedDevice ? (selectedDevice.deviceName || i18n("Camera %1", selectedIndex + 1)) : ""
                elide: Text.ElideRight
                Layout.fillWidth: true
            }
            CameraStatusBadge {
                errorString: selectedDevice ? selectedDevice.errorString : ""
                isLive: !!selectedDevice && !selectedDevice.errorString && viewerItem.isLive
                reconnecting: !!selectedDevice && (selectedDevice.reconnecting
                              || (!selectedDevice.errorString && viewerItem.reconnecting))
            }
            // "● REC 01:23" while recording: a blinking dot and the elapsed time,
            // so it is obvious at a glance that (and for how long) it records.
            RowLayout {
                id: recordingIndicator
                visible: !!selectedDevice && selectedDevice.isRecording
                spacing: Kirigami.Units.smallSpacing

                property double startedAt: 0
                property int elapsedSeconds: 0

                function formatElapsed(seconds) {
                    const h = Math.floor(seconds / 3600)
                    const m = Math.floor(seconds / 60) % 60
                    const s = seconds % 60
                    const pad = n => (n < 10 ? "0" : "") + n
                    return (h > 0 ? h + ":" + pad(m) : pad(m)) + ":" + pad(s)
                }
                function restart() {
                    startedAt = Date.now()
                    elapsedSeconds = 0
                }
                onVisibleChanged: if (visible) restart()

                Timer {
                    running: recordingIndicator.visible
                    interval: 1000
                    repeat: true
                    onTriggered: recordingIndicator.elapsedSeconds =
                                 Math.floor((Date.now() - recordingIndicator.startedAt) / 1000)
                }

                Rectangle {
                    Layout.alignment: Qt.AlignVCenter
                    implicitWidth: Math.round(Kirigami.Units.gridUnit * 0.6)
                    implicitHeight: implicitWidth
                    radius: width / 2
                    color: Kirigami.Theme.negativeTextColor
                    SequentialAnimation on opacity {
                        running: recordingIndicator.visible
                        loops: Animation.Infinite
                        alwaysRunToEnd: true
                        NumberAnimation { from: 1.0; to: 0.2; duration: 600 }
                        NumberAnimation { from: 0.2; to: 1.0; duration: 600 }
                    }
                }
                QQC2.Label {
                    text: i18nc("recording indicator, %1 is the elapsed time (01:23)", "REC %1",
                                recordingIndicator.formatElapsed(recordingIndicator.elapsedSeconds))
                    color: Kirigami.Theme.negativeTextColor
                    font.bold: true
                    font.features: { "tnum": 1 }  // fixed-width digits: the label does not jitter
                }
            }
            QQC2.ToolButton {
                visible: !!selectedDevice
                icon.name: singleView.audioMuted ? "audio-volume-muted" : "audio-volume-high"
                text: singleView.audioMuted ? i18nc("enable preview audio", "Unmute") : i18nc("disable preview audio", "Mute")
                display: QQC2.AbstractButton.IconOnly
                onClicked: singleView.audioMuted = !singleView.audioMuted
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            // Digital zoom/pan. The state is stored per camera, so switching
            // away and back restores the same crop.
            QQC2.ToolButton {
                visible: selectedDevice !== null
                enabled: selectedDevice && selectedDevice.zoomFactor > 1.0001
                icon.name: "zoom-out"
                text: i18n("Zoom out")
                display: QQC2.AbstractButton.IconOnly
                onClicked: viewerItem.zoomBy(1 / 1.25)
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.Label {
                visible: selectedDevice && selectedDevice.zoomFactor > 1.0001
                text: selectedDevice ? Math.round(selectedDevice.zoomFactor * 100) + "%" : ""
                font.bold: true
            }
            QQC2.ToolButton {
                visible: selectedDevice !== null
                enabled: selectedDevice && selectedDevice.zoomFactor < 8
                icon.name: "zoom-in"
                text: i18n("Zoom in")
                display: QQC2.AbstractButton.IconOnly
                onClicked: viewerItem.zoomBy(1.25)
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                visible: selectedDevice && selectedDevice.zoomFactor > 1.0001
                icon.name: "zoom-original"
                text: i18n("Reset zoom and pan")
                display: QQC2.AbstractButton.IconOnly
                onClicked: selectedDevice.resetView()
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            // Labelled (not just an icon) and red, the usual "record" look;
            // icon-only on narrow windows, where the toolbar has no room.
            QQC2.ToolButton {
                id: recordButton
                readonly property bool recording: !!selectedDevice && selectedDevice.isRecording
                visible: !!selectedDevice && selectedDevice.canRecord
                icon.name: recording ? "media-playback-stop" : "media-record"
                icon.color: Kirigami.Theme.negativeTextColor
                text: recording ? i18n("Stop recording") : i18n("Record")
                display: applicationWindow().wideScreen ? QQC2.AbstractButton.TextBesideIcon
                                                        : QQC2.AbstractButton.IconOnly
                // Pressed-in look while recording, so the state is visible on
                // the button itself too.
                checkable: false
                checked: recording
                onClicked: {
                    if (selectedDevice.isRecording)
                        selectedDevice.stopRecording()
                    else
                        selectedDevice.startRecording(deviceManager.recordingFolder, deviceManager.recordingSegmentMinutes * 60, deviceManager.recordSubstream)
                }
                QQC2.ToolTip.text: recording
                    ? i18n("Stop recording and save the video file")
                    : i18n("Record the video of this camera to a file in %1", deviceManager.recordingFolder)
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay
            }
            QQC2.ToolButton {
                icon.name: "folder-video"
                text: i18n("Recordings of this camera")
                display: QQC2.AbstractButton.IconOnly
                visible: !singleView.isFullScreen
                onClicked: applicationWindow().openRecordings(selectedDevice)
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                icon.name: "documentinfo"
                text: i18n("Camera information")
                display: QQC2.AbstractButton.IconOnly
                visible: !singleView.isFullScreen
                onClicked: cameraInfoDialog.openFor(selectedDevice)
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                icon.name: "settings-configure"
                text: i18n("Settings")
                display: QQC2.AbstractButton.IconOnly
                visible: !singleView.isFullScreen
                onClicked: settingsSheet.openFor(false)
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                icon.name: singleView.isFullScreen ? "view-restore" : "view-fullscreen"
                text: singleView.isFullScreen ? i18nc("leave fullscreen", "Exit fullscreen") : i18nc("enter fullscreen", "Fullscreen")
                display: QQC2.AbstractButton.IconOnly
                onClicked: applicationWindow().visibility = singleView.isFullScreen ? Window.Windowed : Window.FullScreen
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
        }

        Rectangle {
            id: previewRectangle
            Layout.fillWidth: true
            implicitHeight: previewContent.height
            color: Kirigami.Theme.highlightColor
            visible: previewDevice && selectedDevice == previewDevice
            RowLayout {
                id: previewContent
                width: parent.width

                Text {
                    text: i18n("This camera is currently only opened as a preview. This means that the device is not loaded the next time you open this application. If you want to save this device, then you need to click the Save button.")
                    wrapMode: Text.Wrap
                    color: Kirigami.Theme.highlightedTextColor
                    Layout.fillWidth: true
                    Layout.margins: Kirigami.Units.gridUnit
                }
                QQC2.ToolButton {
                    icon.name: "document-save"
                    icon.width: Kirigami.Units.iconSizes.medium
                    icon.height: Kirigami.Units.iconSizes.medium
                    icon.color: Kirigami.Theme.highlightedTextColor
                    Layout.margins: Kirigami.Units.gridUnit
                    onClicked: {
                        deviceManager.saveDevices()
                        previewDevice = null
                    }
                }
            }
        }

        Kirigami.PlaceholderMessage {
            visible: selectedDevice && selectedDevice.errorString
            Layout.fillHeight: true
            Layout.fillWidth: true
            Layout.alignment: Qt.AlignCenter
            icon.name: "network-disconnect"
            text: i18n("Cannot reach the camera")
            explanation: !(selectedDevice && selectedDevice.errorString) ? ""
                         : selectedDevice.reconnecting
                           ? i18n("Trying again automatically. Technical details: %1", selectedDevice.errorString)
                           : i18n("Technical details: %1", selectedDevice.errorString)
            helpfulAction: Kirigami.Action {
                text: i18nc("retry connecting to the camera", "Reconnect")
                icon.name: "view-refresh"
                onTriggered: selectedDevice.reconnectToDevice()
            }

            // Cameras that fail here are often the ones that bend the ONVIF
            // rules; offer the report that helps support them.
            QQC2.Button {
                Layout.alignment: Qt.AlignHCenter
                visible: selectedDevice && selectedDevice.deviceType !== "sofia"
                         && selectedDevice.hostName.length > 0
                text: i18n("Create diagnostic report…")
                icon.name: "tools-report-bug"
                flat: true
                onClicked: applicationWindow().openDiagnosticReport(selectedDevice)
            }
        }

        OnvifCameraViewer {
            id: viewerItem
            objectName: "cameraViewer"
            camera: selectedDevice
            muted: singleView.audioMuted
            loadStream: singleView.visible
            interactive: true
            visible: selectedDevice && !selectedDevice.errorString
            Layout.fillHeight: true
            Layout.fillWidth: true
        }

        // PTZ bar: a directional pad plus zoom, centered under the video.
        RowLayout {
            visible: selectedDevice && !selectedDevice.errorString &&
                     (selectedDevice.isPanTiltSupported || selectedDevice.isZoomSupported)
            Layout.alignment: Qt.AlignHCenter
            // Nested layouts default to expanding; the video above gets the space.
            Layout.fillHeight: false
            spacing: Kirigami.Units.gridUnit

            GridLayout {
                visible: selectedDevice && selectedDevice.isPanTiltSupported
                columns: 3
                rowSpacing: 0
                columnSpacing: 0

                PtzButton {
                    Layout.row: 0; Layout.column: 1
                    icon.name: "go-up"
                    dy: 0.1
                }
                PtzButton {
                    Layout.row: 1; Layout.column: 0
                    icon.name: "go-previous"
                    dx: -0.1
                }
                QQC2.ToolButton {
                    Layout.row: 1; Layout.column: 1
                    visible: selectedDevice && selectedDevice.isPtzHomeSupported
                    icon.name: "go-home"
                    icon.width: Kirigami.Units.iconSizes.medium
                    icon.height: Kirigami.Units.iconSizes.medium
                    onClicked: selectedDevice.ptzHome()
                    onPressAndHold: {
                        selectedDevice.ptzSaveHomePosition()
                        showPassiveNotification(i18n("Saving current position as home"))
                    }
                }
                PtzButton {
                    Layout.row: 1; Layout.column: 2
                    icon.name: "go-next"
                    dx: 0.1
                }
                PtzButton {
                    Layout.row: 2; Layout.column: 1
                    icon.name: "go-down"
                    dy: -0.1
                }
            }

            Kirigami.Separator {
                visible: selectedDevice && selectedDevice.isPanTiltSupported &&
                         selectedDevice.isZoomSupported
                Layout.fillHeight: true
            }

            ColumnLayout {
                visible: selectedDevice && selectedDevice.isZoomSupported
                spacing: 0
                QQC2.ToolButton {
                    icon.name: "zoom-in"
                    icon.width: Kirigami.Units.iconSizes.medium
                    icon.height: Kirigami.Units.iconSizes.medium
                    onPressed: selectedDevice.ptzStartZoom(1)
                    onReleased: selectedDevice.ptzStop()
                    onCanceled: selectedDevice.ptzStop()
                }
                QQC2.ToolButton {
                    icon.name: "zoom-out"
                    icon.width: Kirigami.Units.iconSizes.medium
                    icon.height: Kirigami.Units.iconSizes.medium
                    onPressed: selectedDevice.ptzStartZoom(-1)
                    onReleased: selectedDevice.ptzStop()
                    onCanceled: selectedDevice.ptzStop()
                }
            }
        }
    }
}
