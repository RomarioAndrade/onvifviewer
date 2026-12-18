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

// Plays a recording from a camera's SD card, streamed from the camera. The
// timeline covers the day's part of the recording in clock time; seeking
// asks the camera to play from the chosen moment.
Kirigami.Page {
    id: player

    property OnvifDevice device: null
    property string recordingToken: ""
    // The timeline's span and where playback starts (Date).
    property var rangeStart
    property var rangeEnd
    property var initialTime

    readonly property var view: viewLoader.item
    // The moment on screen: where the stream started plus how far it got.
    readonly property var currentTime: playback.url.toString().length > 0 && view
                                       ? new Date(playback.startTime.getTime() + view.position * 1000)
                                       : initialTime
    property bool ended: false

    function seekTo(time) {
        var ms = Math.max(rangeStart.getTime(), Math.min(rangeEnd.getTime() - 1000, time.getTime()))
        ended = false
        if (view)
            view.paused = false
        playback.play(new Date(ms))
    }

    function formatClock(t) {
        return t ? Qt.formatTime(t, "HH:mm:ss") : "--:--:--"
    }

    function errorText(code) {
        if (code === "not-connected")
            return i18n("The camera is not connected.")
        return code
    }

    // The clock hour around the current moment, within the timeline.
    function downloadCurrentHour() {
        var t = currentTime || initialTime
        var hour = new Date(t.getFullYear(), t.getMonth(), t.getDate(), t.getHours())
        var start = new Date(Math.max(hour.getTime(), rangeStart.getTime()))
        var end = new Date(Math.min(hour.getTime() + 3600 * 1000, rangeEnd.getTime()))
        sdCardDownloader.download(device, recordingToken, start, end, deviceManager.recordingFolder)
    }

    title: initialTime ? initialTime.toLocaleDateString(Qt.locale(), Locale.LongFormat)
                       : i18n("SD card")
    padding: 0

    SdCardPlayback {
        id: playback
        device: player.device
        recordingToken: player.recordingToken
    }

    Component.onCompleted: playback.play(initialTime)
    Component.onDestruction: playback.stop()

    actions: [
        Kirigami.Action {
            icon.name: "download"
            text: i18n("Download this hour")
            enabled: !!player.device
            onTriggered: player.downloadCurrentHour()
        }
    ]

    Shortcut {
        sequence: "Space"
        onActivated: if (player.view) player.view.paused = !player.view.paused
    }
    Shortcut {
        sequence: "Left"
        onActivated: player.seekTo(new Date(player.currentTime.getTime() - 30000))
    }
    Shortcut {
        sequence: "Right"
        onActivated: player.seekTo(new Date(player.currentTime.getTime() + 30000))
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: Kirigami.MessageType.Error
            text: playback.errorString.length > 0
                  ? i18n("The recording cannot be played: %1", player.errorText(playback.errorString))
                  : i18n("The recording cannot be played: %1", player.view ? player.view.errorString : "")
            visible: playback.errorString.length > 0
                     || (!!player.view && player.view.errorString.length > 0 && !player.ended)
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: Kirigami.MessageType.Information
            text: sdCardDownloader.busy
                  ? i18n("Downloading %1 (%2%)", sdCardDownloader.currentLabel,
                         Math.round(sdCardDownloader.progress * 100))
                  : i18n("Saved to %1", sdCardDownloader.lastFile)
            visible: sdCardDownloader.busy || (sdCardDownloader.lastFile.length > 0 && savedTimer.running)
            Timer {
                id: savedTimer
                interval: 8000
            }
            Connections {
                target: sdCardDownloader
                function onDownloadFinished() { savedTimer.restart() }
            }
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "black"

            Loader {
                id: viewLoader
                anchors.fill: parent
                source: mpvAvailable ? "SdCardMpvView.qml" : "SdCardQtView.qml"
                onLoaded: {
                    item.source = Qt.binding(function() { return playback.url })
                    item.muted = Qt.binding(function() { return muteButton.muted })
                }
            }
            Connections {
                target: player.view
                ignoreUnknownSignals: true
                function onEndReached() { player.ended = true }
            }

            QQC2.BusyIndicator {
                anchors.centerIn: parent
                running: visible
                visible: !player.ended && playback.errorString.length === 0
                         && (playback.loading || (!!player.view && !player.view.hasVideo
                                                  && player.view.errorString.length === 0))
            }
            QQC2.Label {
                anchors.centerIn: parent
                visible: player.ended
                color: "white"
                text: i18n("End of the recording")
            }

            TapHandler {
                onTapped: if (player.view) player.view.paused = !player.view.paused
                onDoubleTapped: applicationWindow().visibility =
                    applicationWindow().visibility === Window.FullScreen ? Window.Windowed : Window.FullScreen
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Kirigami.Units.smallSpacing
            spacing: Kirigami.Units.smallSpacing

            QQC2.ToolButton {
                icon.name: "media-seek-backward"
                text: i18n("Back 30 seconds")
                display: QQC2.AbstractButton.IconOnly
                onClicked: player.seekTo(new Date(player.currentTime.getTime() - 30000))
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                readonly property bool playing: !!player.view && !player.view.paused && !player.ended
                icon.name: playing ? "media-playback-pause" : "media-playback-start"
                text: playing ? i18n("Pause") : i18n("Play")
                display: QQC2.AbstractButton.IconOnly
                onClicked: {
                    if (player.ended)
                        player.seekTo(player.currentTime)
                    else
                        player.view.paused = !player.view.paused
                }
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                icon.name: "media-seek-forward"
                text: i18n("Forward 30 seconds")
                display: QQC2.AbstractButton.IconOnly
                onClicked: player.seekTo(new Date(player.currentTime.getTime() + 30000))
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }

            QQC2.Label {
                text: player.formatClock(seekBar.pressed ? new Date(seekBar.value) : player.currentTime)
                font.features: { "tnum": 1 }
            }
            QQC2.Slider {
                id: seekBar
                Layout.fillWidth: true
                from: player.rangeStart ? player.rangeStart.getTime() : 0
                to: player.rangeEnd ? player.rangeEnd.getTime() : 1
                // Seeking reconnects to the camera, so only once let go.
                onPressedChanged: if (!pressed) player.seekTo(new Date(value))
                Binding on value {
                    value: player.currentTime ? player.currentTime.getTime() : 0
                    when: !seekBar.pressed
                }
            }
            QQC2.Label {
                text: player.formatClock(player.rangeEnd)
                font.features: { "tnum": 1 }
                opacity: 0.7
            }

            QQC2.ToolButton {
                id: muteButton
                property bool muted: true
                icon.name: muted ? "audio-volume-muted" : "audio-volume-high"
                text: muted ? i18nc("enable preview audio", "Unmute") : i18nc("disable preview audio", "Mute")
                display: QQC2.AbstractButton.IconOnly
                onClicked: muted = !muted
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
        }
    }
}
