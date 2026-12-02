// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    id: page
    property var devices: App.devices(false)
    property bool detailed: false
    property string updated: Qt.formatTime(new Date(), "HH:mm:ss")
    property string updatedWhy: "page opened"
    function refresh() { devices = App.devices(detailed); updated = Qt.formatTime(new Date(), "HH:mm:ss"); updatedWhy = "refreshed" }
    // Hot-plug: refresh when a device appears, disappears, is lost or comes back (detailed probing stays manual).
    Connections {
        target: App
        function onDevicesChanged() {
            page.devices = App.devices(false)
            page.detailed = false
            page.updated = Qt.formatTime(new Date(), "HH:mm:ss")
            page.updatedWhy = "device change"
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 3
            RowLayout {
                Text { text: "Audio devices"; color: Theme.text; font.pixelSize: 15; font.bold: true }
                Text { text: page.devices.length + " devices · list updated " + page.updated + " (" + page.updatedWhy + ")"; color: Theme.muted; font.pixelSize: 11 }
                Item { Layout.fillWidth: true }
                CheckBox { text: "probe exclusive-mode formats"; checked: page.detailed; onToggled: { page.detailed = checked; page.refresh() } }
                Button { text: "Refresh"; onClicked: page.refresh() }
            }
            Text { text: "Session sample rate: " + (App.sampleRate > 0 ? App.sampleRate + " Hz" : "set by the first device opened") + ". All open devices must run at this rate."; color: Theme.muted; font.pixelSize: 11 }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                spacing: 6
                model: page.devices
                delegate: Rectangle {
                    required property var modelData
                    width: ListView.view.width
                    height: col.implicitHeight + 16
                    radius: 4
                    color: Theme.panel
                    border.color: modelData.openInput || modelData.openOutput ? Theme.accent : Theme.border
                    ColumnLayout {
                        id: col
                        anchors { left: parent.left; right: parent.right; top: parent.top; margins: 8 }
                        RowLayout {
                            Text { text: (modelData.isDefault ? "★ " : "") + modelData.name; color: Theme.text; font.pixelSize: 13; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
                            Text { text: modelData.backend; color: Theme.muted; font.pixelSize: 11 }
                        }
                        Text {
                            text: (modelData.isInput ? modelData.inputChannels + " in " : "") + (modelData.isOutput ? modelData.outputChannels + " out " : "")
                                  + "· " + modelData.defaultRate + " Hz · " + modelData.format
                                  + (modelData.periodMs > 0 ? " · period " + Theme.num(modelData.periodMs, 2) + " ms (min " + Theme.num(modelData.minPeriodMs, 2) + ")" : "")
                                  + (modelData.detailed ? " · exclusive: " + (modelData.exclusive ? "yes" : "no") : "")
                            color: Theme.muted; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
                        }
                        Text { visible: modelData.detailed; text: "rates: " + modelData.rates.join(", ") + "   formats: " + modelData.formats.join(", "); color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
                        Text { visible: modelData.channelNames.length > 0; text: "channels: " + modelData.channelNames.join("  "); color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
                        RowLayout {
                            ComboBox { id: rate; model: ["auto"].concat(modelData.rates.map(String)); implicitWidth: 100 }
                            ComboBox { id: buf; model: ["default"].concat(modelData.buffers.map(String)); implicitWidth: 100 }
                            CheckBox { id: excl; text: "exclusive"; enabled: modelData.exclusive || !modelData.detailed }
                            CheckBox { id: resample; text: "allow OS resampling"; visible: !excl.checked }
                            Item { Layout.fillWidth: true }
                            Button {
                                visible: modelData.isInput
                                text: modelData.openInput ? "Close input" : "Open input"
                                onClicked: {
                                    if (modelData.openInput) App.closeInput(modelData.id)
                                    else win.notify(App.openInput(modelData.id, rate.currentIndex > 0 ? parseFloat(rate.currentText) : App.sampleRate, buf.currentIndex > 0 ? parseInt(buf.currentText) : 0, excl.checked, resample.checked))
                                    page.refresh()
                                }
                            }
                            Button {
                                visible: modelData.isOutput
                                text: modelData.openOutput ? "Close output" : "Open output"
                                onClicked: {
                                    if (modelData.openOutput) App.closeOutput(modelData.id)
                                    else win.notify(App.openOutput(modelData.id, rate.currentIndex > 0 ? parseFloat(rate.currentText) : App.sampleRate, buf.currentIndex > 0 ? parseInt(buf.currentText) : 0, excl.checked, resample.checked))
                                    page.refresh()
                                }
                            }
                        }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 2
            Panel {
                title: "Open streams"
                Layout.fillWidth: true
                Repeater {
                    model: App.streams
                    ColumnLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        Text { text: (modelData.input ? "IN  " : "OUT ") + modelData.name + " — " + modelData.state + (modelData.lost ? " (reconnecting…)" : ""); color: modelData.state === "Running" ? Theme.ok : Theme.alarm; font.pixelSize: 12; font.bold: true }
                        Text {
                            text: modelData.channels + " ch · " + modelData.rate + " Hz · " + modelData.format + " · " + modelData.mode + " · buffer " + modelData.buffer + " · latency " + Theme.num(modelData.latencyMs, 1) + " ms"
                            color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true
                        }
                        Text {
                            text: "glitches " + modelData.glitches + " · dropouts " + modelData.xruns + " · clock " + (modelData.measuredRate > 0 ? Theme.num(modelData.measuredRate, 2) + " Hz (" + (modelData.ppm >= 0 ? "+" : "") + Theme.num(modelData.ppm, 1) + " ppm)" : "measuring…")
                            color: (modelData.glitches + modelData.xruns) > 0 ? Theme.warn : Theme.muted; font.pixelSize: 10
                        }
                        Text { visible: modelData.error !== ""; text: modelData.error; color: Theme.alarm; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    }
                }
                Text { visible: App.streams.length === 0; text: "No streams open."; color: Theme.muted }
                Text { text: "Devices with independent clocks drift relative to each other. A transfer function whose reference and measurement come from different devices measures that drift and compensates it frame by frame (shown on its page)."; color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
            }
            Panel {
                title: "Input channels"
                Layout.fillWidth: true
                Layout.fillHeight: true
                RowLayout { Item { Layout.fillWidth: true } Button { text: "Reset clip"; onClicked: App.resetClips() } }
                ListView {
                    id: chList
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: App.channels
                    property int tick: 0
                    Connections { target: App; function onTick() { chList.tick++ } }
                    delegate: ColumnLayout {
                        required property var modelData
                        width: ListView.view.width
                        readonly property var m: { chList.tick; return App.meter(modelData.id) }
                        RowLayout {
                            TextField { text: modelData.name; Layout.fillWidth: true; onEditingFinished: App.renameChannel(modelData.id, text) }
                            Text { text: modelData.calibrated ? "cal " + Theme.num(modelData.offsetDb, 1) : "uncal"; color: modelData.calibrated ? Theme.ok : Theme.muted; font.pixelSize: 10 }
                            Text { text: modelData.connected ? Theme.db(m.rms) + " dBFS" : "LOST"; color: modelData.connected ? Theme.text : Theme.alarm; font.bold: !modelData.connected; font.family: Theme.mono; font.pixelSize: 11; Layout.preferredWidth: 80 }
                        }
                        LevelMeter { Layout.fillWidth: true; rms: m.rms; peak: m.peak; hold: m.hold; clipping: m.clipping; opacity: modelData.connected ? 1 : 0.4 }
                    }
                }
            }
        }
    }
}
