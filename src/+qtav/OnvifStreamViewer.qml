/* Copyright (C) 2018-2019 Casper Meijn <casper@meijn.net>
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
import QtAV 1.7
import QtQuick 2.9

Item {
    id: viewer
    clip: true

    property alias streamUri: video.source
    // Preview audio, off by default; the caller flips this to unmute.
    property bool muted: true
    property bool hasError: video.error !== MediaPlayer.NoError
    // Display correction: clockwise rotation in 90 degree steps, followed by
    // screen-space flips. Kept in sync with the QtMultimedia backend.
    property int displayRotation: 0
    property bool flipHorizontal: false
    property bool flipVertical: false
    property real zoomFactor: 1.0
    property real panX: 0.0
    property real panY: 0.0

    // Rotating a 16:9 item by a quarter turn makes it 9:16, so shrink it to
    // fit the original bounds again.
    readonly property real rotationScale: (displayRotation % 180) !== 0
        ? Math.min(width / Math.max(height, 1), height / Math.max(width, 1))
        : 1
    readonly property real maxPanX: Math.max(0, (width * zoomFactor - width) / 2)
    readonly property real maxPanY: Math.max(0, (height * zoomFactor - height) / 2)

    function isStreamAvailable() {
        return video.playbackState === MediaPlayer.PlayingState && video.hasVideo && video.source
    }

    onVisibleChanged: {
        if(viewer.visible)
            video.play()
        else
            video.stop()
    }

    Video {
        id: video
        muted: viewer.muted
        anchors.fill: parent

        autoLoad: true
        autoPlay: true

        // Applied first-to-last: rotation, flips, zoom, pan, then the fit
        // scale for quarter turns.
        transform: [
            Rotation {
                origin.x: video.width / 2
                origin.y: video.height / 2
                angle: viewer.displayRotation
            },
            Scale {
                origin.x: video.width / 2
                origin.y: video.height / 2
                xScale: viewer.flipHorizontal ? -1 : 1
                yScale: viewer.flipVertical ? -1 : 1
            },
            Scale {
                origin.x: video.width / 2
                origin.y: video.height / 2
                xScale: viewer.zoomFactor
                yScale: viewer.zoomFactor
            },
            Translate {
                x: viewer.panX * viewer.maxPanX
                y: viewer.panY * viewer.maxPanY
            },
            Scale {
                origin.x: video.width / 2
                origin.y: video.height / 2
                xScale: viewer.rotationScale
                yScale: viewer.rotationScale
            }
        ]
    }
}

