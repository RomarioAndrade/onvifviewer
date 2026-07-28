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
    property real aspectRatio: snapshotViewer.aspectRatio
    property bool loadStream: true
    // Preview audio, off by default (kept muted in the grid; the single view
    // exposes a toggle). Only the ONVIF backend carries an audio track.
    property bool muted: true

    readonly property bool useMpv: camera && camera.deviceType === "sofia" && mpvAvailable
    readonly property var activeStreamViewer: useMpv ? mpvStreamViewer : streamViewer

    // The stream sits at the bottom of the stack and must stay "visible" (part
    // of the scene) even before the first frame arrives. Qt6 only runs the
    // decode pipeline of a VideoOutput while its item is visible, so gating the
    // visibility on playback would deadlock: invisible → no frames → never
    // playing → never visible. The snapshot/label above cover it until it plays.
    OnvifStreamViewer {
        id: streamViewer
        anchors.fill: parent
        streamUri: (!useMpv && loadStream && camera) ? camera.streamUri : ""
        muted: parent.muted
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
        interval: activeStreamViewer && activeStreamViewer.isStreamAvailable()
                  ? -1 : activeStreamViewer && activeStreamViewer.hasError ? 0 : snapshotInterval
        downloader: camera ? camera.snapshotDownloader : null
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
}
