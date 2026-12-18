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
import QtQuick.Controls as QQC2
import net.meijn.onvifviewer 1.0

Item {
    id: viewer

    property OnvifDevice camera
    property int snapshotInterval: 1000
    // Width / height of the displayed frame. A quarter turn swaps the source
    // dimensions, so report the transposed ratio for 90/270 degrees.
    property real aspectRatio: {
        var raw = snapshotViewer.aspectRatio
        if (!raw)
            return 0
        return (snapshotViewer.displayRotation % 180) !== 0 ? 1 / raw : raw
    }
    property bool loadStream: true
    // Enables wheel-zoom and drag-pan; only the single-camera view turns this
    // on so clicking a grid tile still selects the camera.
    property bool interactive: false
    // Preview audio, off by default (kept muted in the grid; the single view
    // exposes a toggle). Only the ONVIF backend carries an audio track.
    property bool muted: true

    readonly property bool useMpv: camera && camera.deviceType === "sofia" && mpvAvailable
    readonly property var activeStreamViewer: useMpv ? mpvStreamViewer : streamViewer
    // Pixel translation at the edge of the zoomed frame, from whichever player
    // shows the video (0 when it cannot tell).
    readonly property real maxPanX: activeStreamViewer && activeStreamViewer.maxPanX ? activeStreamViewer.maxPanX : 0
    readonly property real maxPanY: activeStreamViewer && activeStreamViewer.maxPanY ? activeStreamViewer.maxPanY : 0

    readonly property real minZoom: 1.0
    readonly property real maxZoom: 8.0

    function clamp(value, lower, upper) {
        return Math.max(lower, Math.min(upper, value))
    }

    // Zoom while keeping the frame point under (anchorX, anchorY) fixed.
    function zoomTo(newZoom, anchorX, anchorY) {
        if (!camera)
            return
        var z0 = camera.zoomFactor
        var z1 = clamp(newZoom, minZoom, maxZoom)
        if (Math.abs(z1 - z0) < 0.0001)
            return

        var cX = anchorX - width / 2
        var cY = anchorY - height / 2
        var t0x = camera.panX * viewer.maxPanX
        var t0y = camera.panY * viewer.maxPanY
        var t1x = cX - z1 * (cX - t0x) / z0
        var t1y = cY - z1 * (cY - t0y) / z0

        camera.zoomFactor = z1
        // maxPan* depends on the new zoom, so read it after setting zoom.
        camera.panX = viewer.maxPanX > 0 ? clamp(t1x / viewer.maxPanX, -1, 1) : 0
        camera.panY = viewer.maxPanY > 0 ? clamp(t1y / viewer.maxPanY, -1, 1) : 0
    }

    function zoomBy(factor) {
        if (camera)
            zoomTo(camera.zoomFactor * factor, width / 2, height / 2)
    }

    // The stream sits at the bottom of the stack and must stay "visible" (part
    // of the scene) even before the first frame arrives. Qt6 only runs the
    // decode pipeline of a VideoOutput while its item is visible, so gating the
    // visibility on playback would deadlock: invisible → no frames → never
    // playing → never visible. The snapshot/label above cover it until it plays.
    OnvifStreamViewer {
        id: streamViewer
        anchors.fill: parent
        streamUri: (!useMpv && loadStream && camera) ? camera.streamUri : ""
        muted: viewer.muted
        displayRotation: camera ? camera.displayRotation : 0
        flipHorizontal: camera ? camera.flipHorizontal : false
        flipVertical: camera ? camera.flipVertical : false
        zoomFactor: camera ? camera.zoomFactor : 1.0
        panX: camera ? camera.panX : 0.0
        panY: camera ? camera.panY : 0.0
        visible: !useMpv && loadStream && String(streamUri).length > 0
    }

    Loader {
        id: mpvLoader
        anchors.fill: parent
        active: useMpv
        source: "SofiaMpvViewer.qml"
        onLoaded: {
            item.streamUri = Qt.binding(function() {
                return (viewer.loadStream && viewer.camera) ? viewer.camera.streamUri : ""
            })
            item.muted = Qt.binding(function() { return viewer.muted })
        }
    }

    readonly property var mpvStreamViewer: mpvLoader.item

    OnvifSnapshotViewer {
        id: snapshotViewer
        anchors.fill: parent
        // Hidden viewers must not keep polling snapshots either.
        interval: !loadStream ? -1
                : activeStreamViewer && activeStreamViewer.isStreamAvailable() ? -1
                : activeStreamViewer && activeStreamViewer.hasError ? 0 : snapshotInterval
        downloader: camera ? camera.snapshotDownloader : null
        displayRotation: camera ? camera.displayRotation : 0
        flipHorizontal: camera ? camera.flipHorizontal : false
        flipVertical: camera ? camera.flipVertical : false
        zoomFactor: camera ? camera.zoomFactor : 1.0
        panX: camera ? camera.panX : 0.0
        panY: camera ? camera.panY : 0.0
        visible: snapshotViewer.isSnapShotAvailable &&
                 !(activeStreamViewer && activeStreamViewer.isStreamAvailable())
    }

    QQC2.Label {
        id: loadingLabel
        readonly property string snapshotError: (camera && camera.snapshotDownloader) ? camera.snapshotDownloader.error : ""
        text: snapshotError ? i18n("Snapshot unavailable") : i18n("Loading…")
        visible: !snapshotViewer.visible &&
                 !(activeStreamViewer && activeStreamViewer.isStreamAvailable())
        wrapMode: Text.Wrap
        verticalAlignment: Text.AlignVCenter
        horizontalAlignment: Text.AlignHCenter
        anchors.fill: parent
    }

    WheelHandler {
        enabled: viewer.interactive && camera !== null
        onWheel: function(event) {
            // Prefer the wheel delta; fall back to pixel deltas from
            // touchpads, which report zero angle delta.
            var delta = event.angleDelta.y
            if (delta === 0)
                delta = event.pixelDelta.y
            if (delta === 0)
                return
            viewer.zoomTo(camera.zoomFactor * Math.pow(1.2, delta / 120),
                                    event.x, event.y)
        }
    }

    DragHandler {
        id: panHandler
        target: null
        enabled: viewer.interactive && camera !== null
                 && camera.zoomFactor > viewer.minZoom + 0.0001
        property real startPanX: 0
        property real startPanY: 0
        onActiveChanged: {
            if (active && camera) {
                startPanX = camera.panX
                startPanY = camera.panY
            }
        }
        onTranslationChanged: {
            if (!active || !camera)
                return
            if (viewer.maxPanX > 0)
                camera.panX = viewer.clamp(startPanX + translation.x / viewer.maxPanX, -1, 1)
            if (viewer.maxPanY > 0)
                camera.panY = viewer.clamp(startPanY + translation.y / viewer.maxPanY, -1, 1)
        }
    }
}
