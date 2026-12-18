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
import QtCore
import QtQuick
import QtQuick.Controls as QQC2
import QtQuick.Dialogs
import QtQuick.Layouts

// Explains what the diagnostic test collects, runs it only after the user
// agrees, and shows the sanitized report so the user sees exactly what they
// would share. Nothing leaves the computer from here: the user can only save
// or copy the report.
Kirigami.Page {
    id: page

    property OnvifDevice device: null
    readonly property string cameraName: device ? (device.deviceName || device.hostName) : ""
    readonly property bool hasReport: probe.report.length > 0

    title: i18n("Diagnostic report")

    OnvifProbe {
        id: probe
    }

    FileDialog {
        id: saveDialog
        title: i18n("Save diagnostic report")
        fileMode: FileDialog.SaveFile
        nameFilters: [i18n("JSON files (*.json)")]
        defaultSuffix: "json"
        currentFolder: StandardPaths.writableLocation(StandardPaths.DocumentsLocation)
        onAccepted: {
            var savedPath = probe.saveReport(selectedFile)
            if (savedPath.length > 0) {
                statusMessage.type = Kirigami.MessageType.Positive
                statusMessage.text = i18n("Report saved to %1", savedPath)
            } else {
                statusMessage.type = Kirigami.MessageType.Error
                statusMessage.text = i18n("The report could not be saved.")
            }
            statusMessage.visible = true
        }
    }

    QQC2.ScrollView {
        anchors.fill: parent
        contentWidth: availableWidth

        ColumnLayout {
            width: parent.width
            spacing: Kirigami.Units.largeSpacing

            // --- Before the test: what it does and what it collects -------
            ColumnLayout {
                visible: !probe.running && !page.hasReport
                Layout.fillWidth: true
                spacing: Kirigami.Units.largeSpacing

                Kirigami.Heading {
                    level: 2
                    text: i18n("Help improve support for this camera")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                QQC2.Label {
                    text: i18n("This test sends a series of read-only ONVIF requests to the camera \"%1\" and records how it answers. The report helps add support for cameras that don't fully follow the ONVIF standard and fix bugs. The test does not change any camera setting.", page.cameraName)
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Kirigami.Heading {
                    level: 4
                    text: i18n("What the report contains")
                }
                QQC2.Label {
                    text: "• " + i18n("Manufacturer, model and firmware version") + "\n"
                          + "• " + i18n("The services, video profiles and stream addresses the camera offers") + "\n"
                          + "• " + i18n("The camera's raw replies and any errors") + "\n"
                          + "• " + i18n("The application version and operating system")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Kirigami.Heading {
                    level: 4
                    text: i18n("What is removed from it")
                }
                QQC2.Label {
                    text: "• " + i18n("Username and password, also when they appear inside stream addresses") + "\n"
                          + "• " + i18n("Serial number, MAC addresses and unique identifiers") + "\n"
                          + "• " + i18n("IP addresses and the camera's host name")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                Kirigami.InlineMessage {
                    Layout.fillWidth: true
                    visible: true
                    type: Kirigami.MessageType.Information
                    text: i18n("Nothing is sent automatically. When the test finishes you can read the whole report and decide whether to save or share it.")
                }
                QQC2.Button {
                    text: i18n("Run test")
                    icon.name: "system-run"
                    enabled: page.device && page.device.hostName.length > 0
                    onClicked: probe.start(page.device.hostName, page.device.userName, page.device.password)
                }
            }

            // --- While the test runs --------------------------------------
            ColumnLayout {
                visible: probe.running
                Layout.fillWidth: true
                spacing: Kirigami.Units.largeSpacing

                QQC2.BusyIndicator {
                    running: probe.running
                    Layout.alignment: Qt.AlignHCenter
                }
                QQC2.Label {
                    text: i18n("Testing: %1", probe.currentStep)
                    wrapMode: Text.Wrap
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }
                QQC2.Label {
                    text: i18np("%1 request done", "%1 requests done", probe.completedSteps)
                    color: Kirigami.Theme.disabledTextColor
                    horizontalAlignment: Text.AlignHCenter
                    Layout.fillWidth: true
                }
                QQC2.Button {
                    text: i18n("Cancel")
                    icon.name: "dialog-cancel"
                    Layout.alignment: Qt.AlignHCenter
                    onClicked: probe.cancel()
                }
            }

            // --- Result ---------------------------------------------------
            ColumnLayout {
                visible: !probe.running && page.hasReport
                Layout.fillWidth: true
                spacing: Kirigami.Units.largeSpacing

                Kirigami.InlineMessage {
                    id: statusMessage
                    Layout.fillWidth: true
                    showCloseButton: true
                    visible: false
                }
                Kirigami.Heading {
                    level: 2
                    text: {
                        var s = probe.summary
                        var name = [s.manufacturer, s.model].filter(function(x) { return x }).join(" ")
                        return name || i18n("Unknown camera")
                    }
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                QQC2.Label {
                    visible: !!probe.summary.firmwareVersion
                    text: i18n("Firmware: %1", probe.summary.firmwareVersion || "")
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }
                QQC2.Label {
                    text: i18n("%1 requests succeeded, %2 failed",
                               probe.summary.stepsSucceeded || 0, probe.summary.stepsFailed || 0)
                    wrapMode: Text.Wrap
                    Layout.fillWidth: true
                }

                Kirigami.Heading {
                    level: 4
                    text: i18n("Findings")
                    visible: findingsRepeater.count > 0
                }
                Repeater {
                    id: findingsRepeater
                    model: probe.summary.findings || []
                    delegate: RowLayout {
                        Layout.fillWidth: true
                        spacing: Kirigami.Units.smallSpacing
                        Kirigami.Icon {
                            source: modelData.severity === "warning" ? "dialog-warning" : "dialog-information"
                            Layout.preferredWidth: Kirigami.Units.iconSizes.small
                            Layout.preferredHeight: Kirigami.Units.iconSizes.small
                            Layout.alignment: Qt.AlignTop
                        }
                        QQC2.Label {
                            // Findings are technical notes for developers and stay in English.
                            text: modelData.message + (modelData.steps ? " (" + modelData.steps.join("; ") + ")" : "")
                            wrapMode: Text.Wrap
                            Layout.fillWidth: true
                        }
                    }
                }

                Kirigami.Heading {
                    level: 4
                    text: i18n("Full report")
                }
                QQC2.Label {
                    text: i18n("This is exactly what would be shared. Check it before sending it to anyone.")
                    wrapMode: Text.Wrap
                    color: Kirigami.Theme.disabledTextColor
                    Layout.fillWidth: true
                }
                QQC2.TextArea {
                    id: reportText
                    text: probe.report
                    readOnly: true
                    selectByMouse: true
                    wrapMode: TextEdit.WrapAnywhere
                    font.family: "monospace"
                    font.pointSize: Kirigami.Theme.smallFont.pointSize
                    Layout.fillWidth: true
                    Layout.preferredHeight: Kirigami.Units.gridUnit * 20
                }
                RowLayout {
                    Layout.fillWidth: true
                    QQC2.Button {
                        text: i18n("Save to file…")
                        icon.name: "document-save-as"
                        onClicked: {
                            saveDialog.selectedFile = saveDialog.currentFolder + "/" + probe.suggestedFileName()
                            saveDialog.open()
                        }
                    }
                    QQC2.Button {
                        text: i18n("Copy to clipboard")
                        icon.name: "edit-copy"
                        onClicked: {
                            reportText.selectAll()
                            reportText.copy()
                            reportText.deselect()
                            statusMessage.type = Kirigami.MessageType.Positive
                            statusMessage.text = i18n("Report copied to the clipboard.")
                            statusMessage.visible = true
                        }
                    }
                    Item {
                        Layout.fillWidth: true
                    }
                    QQC2.Button {
                        text: i18n("Run again")
                        icon.name: "view-refresh"
                        enabled: page.device && page.device.hostName.length > 0
                        onClicked: {
                            statusMessage.visible = false
                            probe.start(page.device.hostName, page.device.userName, page.device.password)
                        }
                    }
                }
            }
        }
    }
}
