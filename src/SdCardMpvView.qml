/* Copyright (C) 2026 Romário Andrade
 * SPDX-License-Identifier: GPL-3.0-or-later
 */

import QtQuick
import net.meijn.onvifviewer 1.0

// SD card playback through mpv. Loaded by SdCardPlayerPage only when mpv is
// built in, since the MpvVideo type does not exist otherwise. Same interface
// as SdCardQtView: source, muted, paused, position (s), hasVideo,
// errorString and endReached().
MpvVideo {
    live: false
    rtspTransport: "tcp"
}
