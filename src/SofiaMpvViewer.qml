/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import net.meijn.onvifviewer 1.0

Item {
    id: viewer

    property alias streamUri: video.source
    property alias muted: video.muted
    readonly property bool hasError: video.hasError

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
    }
}
