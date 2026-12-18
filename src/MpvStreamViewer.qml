/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import net.meijn.onvifviewer 1.0

Item {
    id: viewer
    clip: true

    property alias streamUri: video.source
    property alias muted: video.muted
    property alias rtspTransport: video.rtspTransport
    readonly property bool hasError: video.hasError
    // The stream was lost and the player is retrying on its own.
    readonly property bool reconnecting: video.reconnecting

    // Same display correction and digital zoom/pan as OnvifStreamViewer:
    // rotation is clockwise in 90 degree steps, the flips happen afterwards in
    // screen coordinates, and panX/panY are normalised so that +/-1 reaches
    // the edge of the zoomed frame. maxPan* is that edge in pixels.
    property int displayRotation: 0
    property bool flipHorizontal: false
    property bool flipVertical: false
    property real zoomFactor: 1.0
    property real panX: 0.0
    property real panY: 0.0

    // The letterboxed picture at zoom 1, after rotation.
    readonly property bool quarterTurn: (displayRotation % 180) !== 0
    readonly property real sourceWidth: quarterTurn ? video.videoHeight : video.videoWidth
    readonly property real sourceHeight: quarterTurn ? video.videoWidth : video.videoHeight
    readonly property real fitScale: sourceWidth > 0 && sourceHeight > 0
                                     ? Math.min(width / sourceWidth, height / sourceHeight) : 0
    readonly property real contentWidth: sourceWidth * fitScale
    readonly property real contentHeight: sourceHeight * fitScale
    readonly property real maxPanX: Math.max(0, (contentWidth * zoomFactor - width) / 2)
    readonly property real maxPanY: Math.max(0, (contentHeight * zoomFactor - height) / 2)

    function isStreamAvailable() {
        return video.playing && video.hasVideo && String(video.source).length > 0
    }

    onVisibleChanged: {
        if (visible)
            video.play()
        else
            video.stop()
    }

    MpvVideo {
        id: video
        anchors.fill: parent
        visible: viewer.visible
        // mpv rotates, zooms and pans the frame itself, at the camera's full
        // resolution. Its pan unit is the zoomed picture's size. The flips
        // below mirror mpv's output, pan included, so the pan is mirrored
        // back beforehand.
        videoRotation: viewer.displayRotation
        videoZoom: viewer.zoomFactor
        videoPanX: viewer.contentWidth > 0
                   ? (viewer.flipHorizontal ? -1 : 1) * viewer.panX * viewer.maxPanX
                     / (viewer.contentWidth * viewer.zoomFactor)
                   : 0
        videoPanY: viewer.contentHeight > 0
                   ? (viewer.flipVertical ? -1 : 1) * viewer.panY * viewer.maxPanY
                     / (viewer.contentHeight * viewer.zoomFactor)
                   : 0
        transform: Scale {
            origin.x: video.width / 2
            origin.y: video.height / 2
            xScale: viewer.flipHorizontal ? -1 : 1
            yScale: viewer.flipVertical ? -1 : 1
        }
    }
}
