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

// Gallery of the recordings in the recording folder, newest first, with a
// thumbnail, start time, duration and size each. Opening one plays it in
// RecordingPlayerPage.
Kirigami.ScrollablePage {
    id: page

    // Only this camera's recordings (OnvifDevice.recordingBaseName()), or all.
    property string cameraFilter: ""

    title: i18n("Recordings")

    // Keep the menu in step when the filter is set from outside.
    onCameraFilterChanged: cameraBox.currentIndex = Math.max(0, cameraBox.indexOfValue(cameraFilter))

    RecordingsModel {
        id: recordings
        folder: deviceManager.recordingFolder
        cameraFilter: page.cameraFilter
        // Rescan while on screen, so a recording in progress keeps growing.
        active: page.visible
    }

    // The configured name of the camera that records under `base`, or the
    // name from the file itself when no camera matches any more.
    function cameraLabel(base) {
        for (var i = 0; i < deviceManager.size; ++i) {
            var device = deviceManager.at(i)
            if (device && device.recordingBaseName() === base)
                return device.deviceName || device.hostName
        }
        return base
    }

    function formatDuration(ms) {
        if (ms < 0)
            return ""
        var total = Math.round(ms / 1000)
        var h = Math.floor(total / 3600)
        var m = Math.floor((total % 3600) / 60)
        var s = total % 60
        var mm = (h > 0 && m < 10 ? "0" : "") + m
        return (h > 0 ? h + ":" : "") + mm + ":" + (s < 10 ? "0" : "") + s
    }

    function formatStart(startTime, part) {
        var when = Qt.formatDateTime(startTime, Qt.locale().dateTimeFormat(Locale.ShortFormat))
        return part >= 0 ? i18nc("recording start time, then its segment number", "%1 (part %2)", when, part + 1)
                         : when
    }

    function openPlayer(row) {
        applicationWindow().pageStack.layers.push(playerComponent, {
            recordings: recordings,
            filePath: recordings.get(row).filePath
        })
    }

    Component {
        id: playerComponent
        RecordingPlayerPage {}
    }

    // Connected cameras that offer their SD card (ONVIF Profile G).
    readonly property var sdDevices: {
        var list = []
        var devices = deviceManager.deviceList
        for (var i = 0; i < devices.length; ++i) {
            if (devices[i] && devices[i].supportsSdCard)
                list.push(devices[i])
        }
        return list
    }

    // Opens the SD card of the filtered camera, or of the first one.
    function openSdCard() {
        var device = sdDevices[0]
        for (var i = 0; i < sdDevices.length; ++i) {
            if (sdDevices[i].recordingBaseName() === page.cameraFilter)
                device = sdDevices[i]
        }
        applicationWindow().pageStack.layers.push(sdCardComponent, { device: device })
    }

    Component {
        id: sdCardComponent
        SdCardPage {}
    }

    actions: [
        Kirigami.Action {
            icon.name: "media-flash-sd-mmc"
            text: i18n("SD card")
            tooltip: i18n("Recordings stored on the camera's SD card")
            visible: page.sdDevices.length > 0
            onTriggered: page.openSdCard()
        },
        Kirigami.Action {
            icon.name: "folder-open"
            text: i18n("Open folder")
            onTriggered: Qt.openUrlExternally(deviceManager.recordingFolderUrl)
        },
        Kirigami.Action {
            icon.name: "view-refresh"
            text: i18n("Refresh")
            displayHint: Kirigami.DisplayHint.IconOnly
            onTriggered: recordings.refresh()
        }
    ]

    header: ColumnLayout {
        spacing: 0

        QQC2.ToolBar {
            Layout.fillWidth: true
            RowLayout {
                anchors.fill: parent
                spacing: Kirigami.Units.smallSpacing
                QQC2.Label {
                    text: i18n("Camera:")
                    Layout.leftMargin: Kirigami.Units.smallSpacing
                }
                QQC2.ComboBox {
                    id: cameraBox
                    textRole: "text"
                    valueRole: "value"
                    Layout.minimumWidth: Kirigami.Units.gridUnit * 12
                    model: {
                        var items = [{ text: i18n("All cameras"), value: "" }]
                        var names = recordings.cameras.slice()
                        if (page.cameraFilter.length > 0 && names.indexOf(page.cameraFilter) < 0)
                            names.push(page.cameraFilter)
                        for (var i = 0; i < names.length; ++i)
                            items.push({ text: page.cameraLabel(names[i]), value: names[i] })
                        return items
                    }
                    onModelChanged: currentIndex = Math.max(0, indexOfValue(page.cameraFilter))
                    Component.onCompleted: currentIndex = Math.max(0, indexOfValue(page.cameraFilter))
                    onActivated: page.cameraFilter = currentValue
                }
                Item { Layout.fillWidth: true }
                QQC2.Label {
                    text: i18np("1 recording", "%1 recordings", recordings.count)
                    opacity: 0.7
                    Layout.rightMargin: Kirigami.Units.smallSpacing
                }
            }
        }

        Kirigami.InlineMessage {
            id: errorMessage
            Layout.fillWidth: true
            type: Kirigami.MessageType.Error
            text: i18n("The recording could not be moved to the trash.")
            showCloseButton: true
            visible: false
        }
    }

    Kirigami.PromptDialog {
        id: trashDialog
        property int row: -1
        title: i18n("Move to trash?")
        subtitle: row >= 0 ? i18n("The recording \"%1\" will be moved to the trash.",
                                  recordings.get(row).fileName || "") : ""
        standardButtons: Kirigami.Dialog.Ok | Kirigami.Dialog.Cancel
        onAccepted: {
            if (!recordings.moveToTrash(row))
                errorMessage.visible = true
        }
    }

    QQC2.Menu {
        id: contextMenu
        property int row: -1
        QQC2.MenuItem {
            icon.name: "media-playback-start"
            text: i18n("Play")
            onTriggered: page.openPlayer(contextMenu.row)
        }
        QQC2.MenuItem {
            icon.name: "document-open"
            text: i18n("Open with the default player")
            onTriggered: Qt.openUrlExternally(recordings.get(contextMenu.row).fileUrl)
        }
        QQC2.MenuItem {
            icon.name: "user-trash"
            text: i18n("Move to trash")
            onTriggered: {
                trashDialog.row = contextMenu.row
                trashDialog.open()
            }
        }
    }

    GridView {
        id: grid

        readonly property int columns: Math.max(1, Math.floor(width / (Kirigami.Units.gridUnit * 14)))
        cellWidth: Math.floor(width / columns)
        cellHeight: Math.round((cellWidth - Kirigami.Units.largeSpacing) * 9 / 16) + Kirigami.Units.gridUnit * 4
        model: recordings

        Kirigami.PlaceholderMessage {
            anchors.centerIn: parent
            width: parent.width - Kirigami.Units.gridUnit * 4
            visible: recordings.count === 0
            icon.name: "folder-video"
            text: page.cameraFilter.length > 0 ? i18n("No recordings of this camera yet")
                                               : i18n("No recordings yet")
            explanation: i18n("Videos recorded with the Record button are saved in %1.",
                              deviceManager.recordingFolder)
        }

        delegate: Item {
            width: grid.cellWidth
            height: grid.cellHeight

            QQC2.ItemDelegate {
                id: card
                anchors.fill: parent
                anchors.margins: Kirigami.Units.smallSpacing
                onClicked: page.openPlayer(model.index)

                QQC2.ToolTip.text: model.fileName
                QQC2.ToolTip.visible: hovered
                QQC2.ToolTip.delay: Kirigami.Units.toolTipDelay

                contentItem: ColumnLayout {
                    spacing: Kirigami.Units.smallSpacing

                    Rectangle {
                        Layout.fillWidth: true
                        Layout.preferredHeight: Math.round(width * 9 / 16)
                        color: "black"
                        radius: Kirigami.Units.smallSpacing
                        clip: true

                        Image {
                            id: thumbnail
                            anchors.fill: parent
                            source: model.thumbnail
                            fillMode: Image.PreserveAspectFit
                            asynchronous: true
                            cache: false
                        }
                        Kirigami.Icon {
                            anchors.centerIn: parent
                            width: Kirigami.Units.iconSizes.large
                            height: width
                            source: "video-x-generic"
                            color: "white"
                            visible: thumbnail.status !== Image.Ready
                        }

                        // Duration, or a red "Recording" tag while it is written.
                        Rectangle {
                            anchors.right: parent.right
                            anchors.bottom: parent.bottom
                            anchors.margins: Kirigami.Units.smallSpacing
                            radius: Kirigami.Units.smallSpacing
                            color: model.inProgress ? Kirigami.Theme.negativeTextColor : Qt.rgba(0, 0, 0, 0.65)
                            visible: badge.text.length > 0
                            implicitWidth: badge.implicitWidth + Kirigami.Units.largeSpacing
                            implicitHeight: badge.implicitHeight + Kirigami.Units.smallSpacing
                            QQC2.Label {
                                id: badge
                                anchors.centerIn: parent
                                color: "white"
                                font.features: { "tnum": 1 }
                                text: model.inProgress ? i18nc("a recording still being written", "Recording")
                                                       : page.formatDuration(model.durationMs)
                            }
                        }
                    }

                    QQC2.Label {
                        Layout.fillWidth: true
                        text: page.formatStart(model.startTime, model.part)
                        elide: Text.ElideRight
                        font.weight: Font.DemiBold
                    }
                    QQC2.Label {
                        Layout.fillWidth: true
                        text: page.cameraFilter.length > 0
                              ? model.sizeText
                              : i18nc("camera name · file size", "%1 · %2",
                                      page.cameraLabel(model.camera), model.sizeText)
                        elide: Text.ElideRight
                        opacity: 0.7
                    }
                }

                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: {
                        contextMenu.row = model.index
                        contextMenu.popup()
                    }
                }
                onPressAndHold: {
                    contextMenu.row = model.index
                    contextMenu.popup()
                }
            }
        }
    }
}
