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

// Live grid with every camera at once. Clicking a tile switches to the
// single-camera view of that camera.
Item {
    id: gridView

    readonly property real spacing: Kirigami.Units.smallSpacing
    readonly property var tiles: layoutTiles(deviceManager.size, width, height, spacing)

    // Splits the cameras into rows and picks the split whose 16:9 tiles cover
    // the most of the view. Rows hold as even a share as possible, the shorter
    // rows first so their bigger tiles sit on top; each row is centred. A fixed
    // sqrt(n)-column grid ignores the view's shape and leaves empty bands and
    // cells (5 cameras made a 3x2 grid with one hole).
    function layoutTiles(n, viewW, viewH, gap) {
        if (n <= 0 || viewW <= 0 || viewH <= 0) {
            return [];
        }
        let best = null;
        for (let rows = 1; rows <= n; ++rows) {
            const availH = viewH - (rows - 1) * gap;
            if (availH <= 0) {
                break;
            }
            const base = Math.floor(n / rows);
            const extra = n % rows;
            const counts = [];
            const heights = [];
            let sumH = 0;
            for (let r = 0; r < rows; ++r) {
                const k = base + (r >= rows - extra ? 1 : 0);
                const h = (viewW - (k - 1) * gap) / k * 9 / 16;
                counts.push(k);
                heights.push(h);
                sumH += h;
            }
            const scale = Math.min(1, availH / sumH);
            let area = 0;
            for (let r = 0; r < rows; ++r) {
                const h = heights[r] * scale;
                area += counts[r] * h * h * 16 / 9;
            }
            if (!best || area > best.area + 1) {
                best = { area: area, counts: counts, heights: heights, scale: scale };
            }
        }
        const result = [];
        const rowCount = best.counts.length;
        let totalH = (rowCount - 1) * gap;
        for (let r = 0; r < rowCount; ++r) {
            totalH += best.heights[r] * best.scale;
        }
        let y = (viewH - totalH) / 2;
        for (let r = 0; r < rowCount; ++r) {
            const k = best.counts[r];
            const h = best.heights[r] * best.scale;
            const w = h * 16 / 9;
            let x = (viewW - (k * w + (k - 1) * gap)) / 2;
            for (let i = 0; i < k; ++i) {
                result.push(Qt.rect(x, y, w, h));
                x += w + gap;
            }
            y += h + gap;
        }
        return result;
    }

    Repeater {
        model: deviceManagerModel
        delegate: Rectangle {
            id: tileRect
            readonly property rect tile: gridView.tiles[model.index] || Qt.rect(0, 0, 0, 0)
            x: tile.x
            y: tile.y
            width: tile.width
            height: tile.height
            color: "black"
            radius: Kirigami.Units.smallSpacing
            clip: true

            OnvifCameraViewer {
                id: tileViewer
                anchors.fill: parent
                camera: model.device
                // Only the visible grid runs its players; otherwise the
                // hidden grid keeps streaming every camera alongside the
                // single view and overloads the decoders.
                loadStream: gridView.visible
                visible: !model.errorString
            }

            QQC2.Label {
                anchors.centerIn: parent
                width: parent.width - Kirigami.Units.largeSpacing
                horizontalAlignment: Text.AlignHCenter
                wrapMode: Text.Wrap
                color: "white"
                text: model.reconnecting ? i18n("Cannot reach the camera. Reconnecting…")
                                         : i18n("Cannot reach the camera")
                visible: model.errorString
            }

            // Name + live badge, bottom-left over the video.
            Rectangle {
                anchors.left: parent.left
                anchors.bottom: parent.bottom
                anchors.margins: Kirigami.Units.smallSpacing
                radius: Kirigami.Units.smallSpacing
                color: Qt.rgba(0, 0, 0, 0.55)
                implicitWidth: tileInfo.implicitWidth + Kirigami.Units.largeSpacing
                implicitHeight: tileInfo.implicitHeight + Kirigami.Units.smallSpacing
                RowLayout {
                    id: tileInfo
                    anchors.centerIn: parent
                    spacing: Kirigami.Units.smallSpacing
                    QQC2.Label {
                        text: model.deviceName || i18n("Camera %1", model.index + 1)
                        color: "white"
                        elide: Text.ElideRight
                        Layout.maximumWidth: tileRect.width - Kirigami.Units.gridUnit * 3
                    }
                    CameraStatusBadge {
                        errorString: model.errorString
                        isLive: !model.errorString && tileViewer.isLive
                        reconnecting: model.reconnecting || (!model.errorString && tileViewer.reconnecting)
                    }
                }
            }

            MouseArea {
                anchors.fill: parent
                onClicked: selectedIndex = model.index
            }
        }
    }
}
