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
import QtMultimedia
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Layouts
import QtQuick.Window

// Plays one recording from the gallery: play/pause, seek bar, sound, and
// stepping to the previous/next recording of the same list. At the end of a
// segment the next part of the same session follows on its own.
Kirigami.Page {
    id: player

    property var recordings: null   // the gallery's RecordingsModel
    property string filePath: ""
    // Set only when the file changes: the row's data is refreshed every few
    // seconds, and re-assigning the source would restart playback.
    property url fileUrl: ""

    // The file's row in the gallery (newest first): rows move as recordings
    // come and go, so it is looked up again whenever the list changes.
    property int row: -1
    readonly property var entry: row >= 0 && recordings ? recordings.get(row) : ({})
    readonly property bool hasNewer: row > 0
    readonly property bool hasOlder: !!recordings && row >= 0 && row < recordings.count - 1

    function updateRow() {
        row = recordings ? recordings.indexOf(filePath) : -1
    }
    // Both are set when the page is pushed, in either order.
    function selectFile() {
        updateRow()
        fileUrl = row >= 0 ? recordings.get(row).fileUrl : ""
    }
    onFilePathChanged: selectFile()
    onRecordingsChanged: selectFile()
    Connections {
        target: player.recordings
        function onModelReset() { player.updateRow() }
        function onRowsRemoved() { player.updateRow() }
        function onDataChanged() { player.updateRow() }
    }

    function openRow(newRow) {
        if (!recordings || newRow < 0 || newRow >= recordings.count)
            return
        filePath = recordings.get(newRow).filePath
        media.play()
    }

    function formatTime(ms) {
        var total = Math.max(0, Math.floor(ms / 1000))
        var h = Math.floor(total / 3600)
        var m = Math.floor((total % 3600) / 60)
        var s = total % 60
        var mm = (h > 0 && m < 10 ? "0" : "") + m
        return (h > 0 ? h + ":" : "") + mm + ":" + (s < 10 ? "0" : "") + s
    }

    function seekBy(ms) {
        if (media.seekable)
            media.position = Math.max(0, Math.min(media.duration, media.position + ms))
    }

    title: entry.startTime
           ? Qt.formatDateTime(entry.startTime, Qt.locale().dateTimeFormat(Locale.ShortFormat))
           : i18n("Recording")
    padding: 0

    actions: [
        Kirigami.Action {
            icon.name: "document-open"
            text: i18n("Open with the default player")
            enabled: player.filePath.length > 0
            onTriggered: {
                media.pause()
                Qt.openUrlExternally(player.fileUrl)
            }
        },
        Kirigami.Action {
            icon.name: "user-trash"
            text: i18n("Move to trash")
            enabled: player.row >= 0
            onTriggered: trashDialog.open()
        }
    ]

    Kirigami.PromptDialog {
        id: trashDialog
        title: i18n("Move to trash?")
        subtitle: i18n("The recording \"%1\" will be moved to the trash.", player.entry.fileName || "")
        standardButtons: Kirigami.Dialog.Ok | Kirigami.Dialog.Cancel
        onAccepted: {
            // Release the file first: Windows cannot move a file that is open.
            media.stop()
            media.source = ""
            if (player.recordings.moveToTrash(player.row)) {
                applicationWindow().pageStack.layers.pop()
            } else {
                media.source = player.fileUrl
                errorMessage.visible = true
            }
        }
    }

    MediaPlayer {
        id: media
        source: player.fileUrl
        videoOutput: videoOutput
        audioOutput: AudioOutput {
            id: audio
        }
        onMediaStatusChanged: {
            // A segmented recording continues with its next part.
            if (mediaStatus === MediaPlayer.EndOfMedia && player.hasNewer) {
                var next = player.recordings.get(player.row - 1)
                if (next.session === player.entry.session && next.part === player.entry.part + 1)
                    player.openRow(player.row - 1)
            }
        }
    }

    Component.onCompleted: media.play()

    Shortcut {
        sequence: "Space"
        onActivated: media.playbackState === MediaPlayer.PlayingState ? media.pause() : media.play()
    }
    Shortcut {
        sequence: "Left"
        onActivated: player.seekBy(-5000)
    }
    Shortcut {
        sequence: "Right"
        onActivated: player.seekBy(5000)
    }

    ColumnLayout {
        anchors.fill: parent
        spacing: 0

        Kirigami.InlineMessage {
            id: errorMessage
            Layout.fillWidth: true
            type: Kirigami.MessageType.Error
            text: i18n("The recording could not be moved to the trash.")
            showCloseButton: true
            visible: false
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            type: Kirigami.MessageType.Error
            text: i18n("This recording cannot be played: %1", media.errorString)
            visible: media.error !== MediaPlayer.NoError
        }

        Rectangle {
            Layout.fillWidth: true
            Layout.fillHeight: true
            color: "black"

            VideoOutput {
                id: videoOutput
                anchors.fill: parent
            }

            TapHandler {
                onTapped: media.playbackState === MediaPlayer.PlayingState ? media.pause() : media.play()
                onDoubleTapped: applicationWindow().visibility =
                    applicationWindow().visibility === Window.FullScreen ? Window.Windowed : Window.FullScreen
            }
        }

        RowLayout {
            Layout.fillWidth: true
            Layout.margins: Kirigami.Units.smallSpacing
            spacing: Kirigami.Units.smallSpacing

            QQC2.ToolButton {
                icon.name: "media-skip-backward"
                text: i18n("Previous recording")
                display: QQC2.AbstractButton.IconOnly
                enabled: player.hasOlder
                onClicked: player.openRow(player.row + 1)
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                readonly property bool playing: media.playbackState === MediaPlayer.PlayingState
                icon.name: playing ? "media-playback-pause" : "media-playback-start"
                text: playing ? i18n("Pause") : i18n("Play")
                display: QQC2.AbstractButton.IconOnly
                onClicked: playing ? media.pause() : media.play()
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
            QQC2.ToolButton {
                icon.name: "media-skip-forward"
                text: i18n("Next recording")
                display: QQC2.AbstractButton.IconOnly
                enabled: player.hasNewer
                onClicked: player.openRow(player.row - 1)
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }

            QQC2.Label {
                text: player.formatTime(media.position)
                font.features: { "tnum": 1 }
            }
            QQC2.Slider {
                id: seekBar
                Layout.fillWidth: true
                from: 0
                to: Math.max(1, media.duration)
                enabled: media.seekable
                onMoved: media.position = value
                // Follows playback, except while the user drags it.
                Binding on value {
                    value: media.position
                    when: !seekBar.pressed
                }
            }
            QQC2.Label {
                text: media.duration > 0 ? player.formatTime(media.duration) : "--:--"
                font.features: { "tnum": 1 }
            }

            QQC2.ToolButton {
                icon.name: audio.muted ? "audio-volume-muted" : "audio-volume-high"
                text: audio.muted ? i18nc("enable preview audio", "Unmute") : i18nc("disable preview audio", "Mute")
                display: QQC2.AbstractButton.IconOnly
                enabled: media.hasAudio
                onClicked: audio.muted = !audio.muted
                QQC2.ToolTip.text: text
                QQC2.ToolTip.visible: hovered
            }
        }
    }
}
