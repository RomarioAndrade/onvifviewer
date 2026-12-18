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

// The recordings on a camera's SD card (ONVIF Profile G), one day at a time,
// as hour-long pieces. A piece plays in SdCardPlayerPage or is downloaded
// into the recording folder, where the gallery lists it.
Kirigami.ScrollablePage {
    id: page

    property OnvifDevice device: null

    // The cameras that offer their SD card, for the camera menu.
    readonly property var sdDevices: {
        var list = []
        var devices = deviceManager.deviceList
        for (var i = 0; i < devices.length; ++i) {
            if (devices[i] && devices[i].supportsSdCard)
                list.push(devices[i])
        }
        return list
    }

    function deviceLabel(d) {
        return d ? (d.deviceName || d.hostName) : ""
    }

    function formatDuration(ms) {
        var total = Math.round(ms / 1000)
        var h = Math.floor(total / 3600)
        var m = Math.floor((total % 3600) / 60)
        var s = total % 60
        var mm = (h > 0 && m < 10 ? "0" : "") + m
        return (h > 0 ? h + ":" : "") + mm + ":" + (s < 10 ? "0" : "") + s
    }

    function formatTime(t) {
        return Qt.formatTime(t, Qt.locale().timeFormat(Locale.ShortFormat))
    }

    function openPlayer(row) {
        var entry = sdModel.get(row)
        applicationWindow().pageStack.layers.push(playerComponent, {
            device: page.device,
            recordingToken: entry.recordingToken,
            rangeStart: entry.dayStart,
            rangeEnd: entry.dayEnd,
            initialTime: entry.startTime
        })
    }

    function download(row) {
        var entry = sdModel.get(row)
        sdCardDownloader.download(page.device, entry.recordingToken, entry.startTime, entry.endTime,
                                  deviceManager.recordingFolder)
    }

    title: i18n("SD card")

    SdCardRecordingsModel {
        id: sdModel
        device: page.device
    }

    Component {
        id: playerComponent
        SdCardPlayerPage {}
    }

    actions: [
        Kirigami.Action {
            icon.name: "view-refresh"
            text: i18n("Refresh")
            displayHint: Kirigami.DisplayHint.IconOnly
            enabled: !sdModel.loading
            onTriggered: sdModel.refresh()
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
                    Layout.minimumWidth: Kirigami.Units.gridUnit * 10
                    model: page.sdDevices.map(function(d) { return page.deviceLabel(d) })
                    currentIndex: page.sdDevices.indexOf(page.device)
                    onActivated: (index) => page.device = page.sdDevices[index]
                }
                Item { Layout.fillWidth: true }
                QQC2.ToolButton {
                    icon.name: "go-previous"
                    text: i18n("Previous day")
                    display: QQC2.AbstractButton.IconOnly
                    enabled: sdModel.canGoBack
                    onClicked: sdModel.stepDay(-1)
                    QQC2.ToolTip.text: text
                    QQC2.ToolTip.visible: hovered
                }
                QQC2.Label {
                    text: sdModel.hasRecordings ? sdModel.dateText : ""
                    font.weight: Font.DemiBold
                    horizontalAlignment: Text.AlignHCenter
                    Layout.minimumWidth: Kirigami.Units.gridUnit * 10
                }
                QQC2.ToolButton {
                    icon.name: "go-next"
                    text: i18n("Next day")
                    display: QQC2.AbstractButton.IconOnly
                    enabled: sdModel.canGoForward
                    onClicked: sdModel.stepDay(1)
                    QQC2.ToolTip.text: text
                    QQC2.ToolTip.visible: hovered
                }
                QQC2.ToolButton {
                    icon.name: "go-last"
                    text: i18n("Newest day")
                    display: QQC2.AbstractButton.IconOnly
                    enabled: sdModel.canGoForward
                    onClicked: sdModel.goToNewest()
                    QQC2.ToolTip.text: text
                    QQC2.ToolTip.visible: hovered
                    Layout.rightMargin: Kirigami.Units.smallSpacing
                }
            }
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: Kirigami.MessageType.Error
            text: i18n("Could not list the recordings on the SD card: %1", sdModel.errorString)
            visible: sdModel.errorString.length > 0
        }

        // Download progress, shown while the queue is busy and after a failure.
        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: sdCardDownloader.busy ? Kirigami.MessageType.Information
                                        : Kirigami.MessageType.Error
            visible: sdCardDownloader.busy || sdCardDownloader.lastError.length > 0
            text: sdCardDownloader.busy
                  ? (sdCardDownloader.queued > 0
                     ? i18np("Downloading %2 (%3%), 1 more waiting", "Downloading %2 (%3%), %1 more waiting",
                             sdCardDownloader.queued, sdCardDownloader.currentLabel,
                             Math.round(sdCardDownloader.progress * 100))
                     : i18n("Downloading %1 (%2%)", sdCardDownloader.currentLabel,
                            Math.round(sdCardDownloader.progress * 100)))
                  : i18n("Download failed: %1", sdCardDownloader.lastError)
            actions: [
                Kirigami.Action {
                    text: i18n("Cancel")
                    icon.name: "dialog-cancel"
                    visible: sdCardDownloader.busy
                    onTriggered: sdCardDownloader.cancelAll()
                }
            ]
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
            icon.name: "download"
            text: i18n("Download to the recording folder")
            onTriggered: page.download(contextMenu.row)
        }
    }

    GridView {
        id: grid

        readonly property int columns: Math.max(1, Math.floor(width / (Kirigami.Units.gridUnit * 12)))
        cellWidth: Math.floor(width / columns)
        cellHeight: Kirigami.Units.gridUnit * 5
        model: sdModel

        QQC2.BusyIndicator {
            anchors.centerIn: parent
            visible: sdModel.loading && sdModel.count === 0
            running: visible
        }

        Kirigami.PlaceholderMessage {
            anchors.centerIn: parent
            width: parent.width - Kirigami.Units.gridUnit * 4
            visible: sdModel.count === 0 && !sdModel.loading && sdModel.errorString.length === 0
            icon.name: "media-flash-sd-mmc"
            text: !page.device || !page.device.supportsSdCard
                  ? i18n("No camera with an SD card is connected")
                  : sdModel.hasRecordings ? i18n("No recordings on this day")
                                          : i18n("The SD card has no recordings")
            explanation: !page.device || !page.device.supportsSdCard
                         ? i18n("Cameras that support ONVIF Profile G (recording search and playback) show their SD card here once connected.")
                         : ""
        }

        delegate: Item {
            width: grid.cellWidth
            height: grid.cellHeight

            QQC2.ItemDelegate {
                id: card
                anchors.fill: parent
                anchors.margins: Kirigami.Units.smallSpacing
                onClicked: page.openPlayer(model.index)

                readonly property bool downloading: {
                    // Re-evaluated when the queue changes.
                    sdCardDownloader.queued; sdCardDownloader.busy
                    return sdCardDownloader.isQueued(page.device, model.recordingToken, model.startTime)
                }

                background: Rectangle {
                    color: card.hovered || card.pressed ? Kirigami.Theme.hoverColor : Kirigami.Theme.alternateBackgroundColor
                    radius: Kirigami.Units.smallSpacing
                }

                contentItem: RowLayout {
                    spacing: Kirigami.Units.largeSpacing

                    Kirigami.Icon {
                        source: "video-x-generic"
                        Layout.preferredWidth: Kirigami.Units.iconSizes.medium
                        Layout.preferredHeight: Kirigami.Units.iconSizes.medium
                    }
                    ColumnLayout {
                        Layout.fillWidth: true
                        spacing: 0
                        QQC2.Label {
                            Layout.fillWidth: true
                            text: i18nc("start time – end time", "%1 – %2",
                                        page.formatTime(model.startTime), page.formatTime(model.endTime))
                            font.weight: Font.DemiBold
                            elide: Text.ElideRight
                        }
                        QQC2.Label {
                            Layout.fillWidth: true
                            text: model.inProgress ? i18nc("a recording still being written", "Recording")
                                                   : model.sourceName.length > 0
                                                     ? i18nc("duration · video source", "%1 · %2",
                                                             page.formatDuration(model.durationMs), model.sourceName)
                                                     : page.formatDuration(model.durationMs)
                            color: model.inProgress ? Kirigami.Theme.negativeTextColor : Kirigami.Theme.textColor
                            opacity: model.inProgress ? 1 : 0.7
                            elide: Text.ElideRight
                        }
                    }
                    QQC2.ToolButton {
                        icon.name: card.downloading ? "content-loading-symbolic" : "download"
                        text: card.downloading ? i18n("Downloading") : i18n("Download to the recording folder")
                        display: QQC2.AbstractButton.IconOnly
                        enabled: !card.downloading
                        onClicked: page.download(model.index)
                        QQC2.ToolTip.text: text
                        QQC2.ToolTip.visible: hovered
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
