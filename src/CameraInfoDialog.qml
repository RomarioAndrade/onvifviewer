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

// Shows the camera's system information: firmware, hardware, serial number
// and, for Sofia/XMEye cameras, uptime and channel counts.
Kirigami.Dialog {
    id: dialog

    property OnvifDevice device: null
    readonly property var rows: device ? device.systemInfo : []
    readonly property bool loading: device ? device.systemInfoLoading : false
    readonly property string error: device ? device.systemInfoError : ""

    title: i18n("Camera information")
    padding: Kirigami.Units.largeSpacing
    preferredWidth: Kirigami.Units.gridUnit * 28
    standardButtons: Kirigami.Dialog.Close

    function openFor(newDevice) {
        device = newDevice
        if (device) {
            device.requestSystemInfo()
        }
        open()
    }

    // Field names as the camera reports them. Sofia uses its own (sometimes
    // misspelled, e.g. "UpdataTime") names; anything unknown is shown as is.
    function labelFor(key) {
        switch (key) {
        case "manufacturer": return i18n("Manufacturer")
        case "model":
        case "DeviceModel": return i18n("Model")
        case "firmwareVersion":
        case "SoftWareVersion": return i18n("Firmware version")
        case "serialNumber":
        case "SerialNo": return i18n("Serial number")
        case "hardwareId": return i18n("Hardware ID")
        case "BuildTime": return i18n("Firmware build date")
        case "HardWare": return i18n("Hardware")
        case "HardWareVersion": return i18n("Hardware version")
        case "DeviceRunTime": return i18n("Running time")
        case "VideoInChannel": return i18n("Video inputs")
        case "ExtraChannel": return i18n("Extra streams")
        case "DigChannel": return i18n("Digital channels")
        case "VideoOutChannel": return i18n("Video outputs")
        case "AudioInChannel": return i18n("Audio inputs")
        case "TalkInChannel": return i18n("Two-way audio inputs")
        case "TalkOutChannel": return i18n("Two-way audio outputs")
        case "AlarmInChannel": return i18n("Alarm inputs")
        case "AlarmOutChannel": return i18n("Alarm outputs")
        case "EncryptVersion": return i18n("Encryption version")
        case "UpdataTime": return i18n("Last firmware update")
        default: return key
        }
    }

    function valueFor(row) {
        if (row.key === "DeviceRunTime" && row.minutes !== undefined) {
            var days = Math.floor(row.minutes / 1440)
            var hours = Math.floor((row.minutes % 1440) / 60)
            var minutes = row.minutes % 60
            return i18nc("running time: days, hours, minutes", "%1 d %2 h %3 min", days, hours, minutes)
        }
        return row.value
    }

    function asText() {
        var lines = []
        for (var i = 0; i < rows.length; ++i) {
            lines.push(labelFor(rows[i].key) + ": " + valueFor(rows[i]))
        }
        return lines.join("\n")
    }

    customFooterActions: [
        Kirigami.Action {
            text: i18n("Copy")
            icon.name: "edit-copy"
            enabled: dialog.rows.length > 0
            onTriggered: {
                clipboardHelper.text = dialog.asText()
                clipboardHelper.selectAll()
                clipboardHelper.copy()
                applicationWindow().showPassiveNotification(i18n("Camera information copied to the clipboard."))
            }
        },
        Kirigami.Action {
            text: i18n("Refresh")
            icon.name: "view-refresh"
            enabled: dialog.device && !dialog.loading
            onTriggered: dialog.device.requestSystemInfo()
        }
    ]

    ColumnLayout {
        spacing: Kirigami.Units.largeSpacing

        // Always visible: the dialog's ScrollView sizes itself from the
        // content's first non-empty layout and never grows from an empty one,
        // so the content must not start at zero height while loading.
        QQC2.Label {
            text: dialog.device
                  ? i18nc("camera name - protocol", "%1 – %2",
                          dialog.device.deviceName || dialog.device.hostName,
                          dialog.device.deviceType === "sofia" ? i18n("Sofia / XMEye (native)") : i18n("ONVIF"))
                  : ""
            elide: Text.ElideRight
            font.bold: true
            Layout.fillWidth: true
        }

        // Copy to the clipboard through a text field: QML has no clipboard API.
        TextEdit {
            id: clipboardHelper
            visible: false
        }

        QQC2.BusyIndicator {
            visible: dialog.loading
            running: visible
            Layout.alignment: Qt.AlignHCenter
        }

        Kirigami.InlineMessage {
            Layout.fillWidth: true
            visible: !dialog.loading && dialog.error.length > 0
            type: dialog.rows.length > 0 ? Kirigami.MessageType.Warning : Kirigami.MessageType.Error
            text: {
                var reason
                if (dialog.error === "not-connected")
                    reason = i18n("The camera is not connected. The information is available once it connects.")
                else if (dialog.error === "timeout")
                    reason = i18n("The camera did not answer.")
                else
                    reason = dialog.error  // technical detail from the camera or the network
                return dialog.rows.length > 0 ? i18n("Could not refresh the information: %1", reason)
                                              : i18n("The information is not available: %1", reason)
            }
        }

        // Two columns filled top to bottom: all labels, then all values.
        // (Kirigami.FormLayout does not report its height inside a Dialog,
        // which left the dialog empty.)
        GridLayout {
            Layout.fillWidth: true
            visible: dialog.rows.length > 0
            flow: GridLayout.TopToBottom
            rows: Math.max(1, dialog.rows.length)
            columnSpacing: Kirigami.Units.largeSpacing
            rowSpacing: Kirigami.Units.smallSpacing

            Repeater {
                model: dialog.rows
                delegate: QQC2.Label {
                    text: dialog.labelFor(modelData.key) + ":"
                    color: Kirigami.Theme.disabledTextColor
                    Layout.alignment: Qt.AlignRight | Qt.AlignTop
                }
            }
            Repeater {
                model: dialog.rows
                delegate: Kirigami.SelectableLabel {
                    text: dialog.valueFor(modelData)
                    wrapMode: Text.WrapAnywhere
                    Layout.fillWidth: true
                    Layout.alignment: Qt.AlignTop
                }
            }
        }
    }
}
