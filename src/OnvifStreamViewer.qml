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
import QtMultimedia
import QtQuick

Item {
    id: viewer
    clip: true

    property alias streamUri: video.source
    // Preview audio, off by default. ONVIF RTSP streams carry the camera's
    // audio track; the caller flips this to let the user hear it.
    property bool muted: true
    property bool hasError: video.error !== MediaPlayer.NoError
    // Display correction for cameras mounted sideways or upside down.
    // Rotation is clockwise in 90 degree steps; the flips happen afterwards,
    // in screen coordinates.
    property int displayRotation: 0
    property bool flipHorizontal: false
    property bool flipVertical: false
    // Digital zoom and pan. panX/panY are normalised: +/-1 reaches the edge of
    // the zoomed frame. maxPan* is the pixel translation that corresponds to
    // the edge, taking letterboxing into account.
    property real zoomFactor: 1.0
    property real panX: 0.0
    property real panY: 0.0
    readonly property real maxPanX: Math.max(0,
        (videoOutput.contentRect.width * viewer.zoomFactor - videoOutput.width) / 2)
    readonly property real maxPanY: Math.max(0,
        (videoOutput.contentRect.height * viewer.zoomFactor - videoOutput.height) / 2)

    function isStreamAvailable() {
        return video.playbackState === MediaPlayer.PlayingState && video.hasVideo && video.source != ""
    }

    onVisibleChanged: {
        if(viewer.visible)
            video.play()
        else
            video.stop()
    }

    MediaPlayer {
        id: video
        videoOutput: videoOutput
        audioOutput: AudioOutput {
            muted: viewer.muted
        }
        onSourceChanged: {
            if (source != "")
                play()
        }
    }

    VideoOutput {
        id: videoOutput
        anchors.fill: parent
        // VideoOutput rotates the frame itself, so PreserveAspectFit still sees
        // the correct (transposed) dimensions for 90/270 degree rotations.
        orientation: viewer.displayRotation
        // QML applies transforms first-to-last, so the flips happen first,
        // then the zoom about the item centre, and finally the pan in screen
        // pixels. This keeps the pan from being scaled by the zoom.
        transform: [
            Scale {
                origin.x: videoOutput.width / 2
                origin.y: videoOutput.height / 2
                xScale: viewer.flipHorizontal ? -1 : 1
                yScale: viewer.flipVertical ? -1 : 1
            },
            Scale {
                origin.x: videoOutput.width / 2
                origin.y: videoOutput.height / 2
                xScale: viewer.zoomFactor
                yScale: viewer.zoomFactor
            },
            Translate {
                x: viewer.panX * viewer.maxPanX
                y: viewer.panY * viewer.maxPanY
            }
        ]
    }
}
