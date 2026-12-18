/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtMultimedia
import QtQuick

// SD card playback through Qt Multimedia, for builds without mpv. Same
// interface as SdCardMpvView.
Item {
    id: view

    property alias source: media.source
    property bool muted: true
    property bool paused: false
    readonly property double position: media.position / 1000
    readonly property bool hasVideo: media.hasVideo
    readonly property string errorString: media.error !== MediaPlayer.NoError ? media.errorString : ""
    signal endReached()

    onPausedChanged: paused ? media.pause() : media.play()

    MediaPlayer {
        id: media
        videoOutput: output
        audioOutput: AudioOutput {
            muted: view.muted
        }
        onSourceChanged: {
            if (source != "")
                play()
        }
        onMediaStatusChanged: {
            if (mediaStatus === MediaPlayer.EndOfMedia)
                view.endReached()
        }
    }

    VideoOutput {
        id: output
        anchors.fill: parent
    }
}
