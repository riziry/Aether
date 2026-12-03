// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    id: page
    readonly property var gen: App.gen
    readonly property var s: gen.settings
    readonly property var sig: s.signal || ({})
    readonly property var st: gen.status
    property var outputs: App.outputDevicesOpen()
    property real pendingLevel: 0
    Connections { target: App; function onStatusChanged() { page.outputs = App.outputDevicesOpen() } }

    function deviceChannels() { for (var i = 0; i < outputs.length; ++i) if (outputs[i].id === s.outputDeviceId) return outputs[i].channels; return 0 }
    function routeOf(ch) { var r = s.routes || []; for (var i = 0; i < r.length; ++i) if (r[i].channel === ch) return r[i]; return null }
    function setRoute(ch, enabled, trim) {
        var r = (s.routes || []).filter(x => x.channel !== ch)
        if (enabled) r.push({ channel: ch, trimDb: trim, enabled: true })
        r.sort((a, b) => a.channel - b.channel)
        win.notify(gen.apply({ routes: r }))
    }
    function setSignal(key, value) { var m = {}; m[key] = value; win.notify(gen.apply({ signal: m })) }
    function requestLevel(v) {
        var err = gen.setLevel(v, false)
        if (err.indexOf("confirmation") >= 0) { page.pendingLevel = v; confirmDialog.open() } else win.notify(err)
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        ColumnLayout {
            Layout.preferredWidth: 420
            Layout.maximumWidth: 420
            Layout.fillWidth: false
            Layout.fillHeight: true
            spacing: 8

            Panel {
                title: "Output"
                Layout.fillWidth: true
                Text { visible: page.outputs.length === 0; text: "No output device is open. Open one on the Audio Devices page."; color: Theme.warn; wrapMode: Text.Wrap; Layout.fillWidth: true }
                ComboBox {
                    Layout.fillWidth: true
                    model: page.outputs; textRole: "name"; valueRole: "id"
                    currentIndex: { for (var i = 0; i < page.outputs.length; ++i) if (page.outputs[i].id === page.s.outputDeviceId) return i; return -1 }
                    onActivated: win.notify(page.gen.apply({ outputDeviceId: currentValue }))
                }
                Text { text: "Channels and trim (dB)"; color: Theme.muted; font.pixelSize: 10 }
                Flow {
                    Layout.fillWidth: true
                    spacing: 6
                    Repeater {
                        model: page.deviceChannels()
                        Rectangle {
                            required property int index
                            readonly property var route: page.routeOf(index)
                            width: 92; height: 56; radius: 4
                            color: route ? "#1f3340" : Theme.panelAlt; border.color: route ? Theme.accent : Theme.border
                            ColumnLayout {
                                anchors.fill: parent; anchors.margins: 4; spacing: 0
                                CheckBox { text: "Out " + (index + 1); checked: route !== null; onToggled: page.setRoute(index, checked, route ? route.trimDb : 0) }
                                SpinBox {
                                    Layout.preferredWidth: 84; enabled: route !== null; editable: true
                                    from: -400; to: 0; value: route ? Math.round(route.trimDb * 10) : 0
                                    textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10)
                                    onValueModified: page.setRoute(index, true, value / 10)
                                }
                            }
                        }
                    }
                }
                RowLayout {
                    Text { text: "Mode"; color: Theme.muted }
                    ComboBox { model: ["Mono", "MultiMono", "File"]; currentIndex: model.indexOf(page.s.mode); onActivated: win.notify(page.gen.apply({ mode: currentText })) }
                    CheckBox { text: "internal reference"; checked: page.s.internalReference === true; onToggled: win.notify(page.gen.apply({ internalReference: checked })); ToolTip.text: "Publish the generated signal as an input channel (loopback routing for TF)"; ToolTip.visible: hovered }
                }
            }

            Panel {
                id: lineCheckPanel
                title: "Line check"
                Layout.fillWidth: true
                readonly property var lc: page.gen.lineCheck
                readonly property bool running: lc.running === true
                Text {
                    text: "Plays the generator on one output at a time, at its current level, so every loudspeaker line can be heard on its own. Ends with the generator off and the routing restored."
                    color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                RowLayout {
                    Text { text: "Seconds per output"; color: Theme.muted }
                    SpinBox { id: lcSeconds; from: 1; to: 60; value: 3; editable: true; implicitWidth: 86; enabled: !lineCheckPanel.running }
                }
                RowLayout {
                    Button {
                        text: "Check routed outputs"; enabled: !lineCheckPanel.running && (page.s.routes || []).length > 0
                        onClicked: win.notify(page.gen.startLineCheck((page.s.routes || []).map(r => r.channel).sort((a, b) => a - b), lcSeconds.value))
                    }
                    Button {
                        text: "All outputs"; enabled: !lineCheckPanel.running && page.deviceChannels() > 0
                        onClicked: { var a = []; for (var i = 0; i < page.deviceChannels(); ++i) a.push(i); win.notify(page.gen.startLineCheck(a, lcSeconds.value)) }
                    }
                    Button { text: "Stop"; visible: lineCheckPanel.running; onClicked: page.gen.stopLineCheck() }
                }
                Text {
                    visible: lineCheckPanel.running
                    text: "NOW: Out " + (lineCheckPanel.lc.channel + 1) + "   ·   " + lineCheckPanel.lc.step + " of " + lineCheckPanel.lc.steps + "   ·   next in " + lineCheckPanel.lc.remaining + " s"
                    color: Theme.warn; font.pixelSize: 16; font.bold: true
                }
                Text {
                    visible: !lineCheckPanel.running && (lineCheckPanel.lc.message || "") !== ""
                    text: "Last check: " + lineCheckPanel.lc.message; color: Theme.muted; font.pixelSize: 11
                }
            }

            Panel {
                title: "Signal"
                Layout.fillWidth: true
                GridLayout {
                    columns: 2
                    columnSpacing: 8
                    Layout.fillWidth: true
                    Text { text: "Type"; color: Theme.muted }
                    ComboBox { Layout.fillWidth: true; model: page.gen.signalTypes; currentIndex: model.indexOf(page.sig.type); onActivated: page.setSignal("type", currentText) }
                    Text { text: "Frequency Hz"; color: Theme.muted; visible: page.sig.type === "Sine" || page.sig.type === "Dual sine" }
                    SpinBox { visible: page.sig.type === "Sine" || page.sig.type === "Dual sine"; from: 1; to: 96000; value: page.sig.frequency || 1000; editable: true; onValueModified: page.setSignal("frequency", value) }
                    Text { text: "2nd tone Hz / dB"; color: Theme.muted; visible: page.sig.type === "Dual sine" }
                    RowLayout {
                        visible: page.sig.type === "Dual sine"
                        SpinBox { from: 1; to: 96000; value: page.sig.frequency2 || 1250; editable: true; onValueModified: page.setSignal("frequency2", value) }
                        SpinBox { from: -60; to: 0; value: page.sig.level2Db || 0; editable: true; onValueModified: page.setSignal("level2Db", value) }
                    }
                    Text { text: "Slope dB/oct"; color: Theme.muted; visible: page.sig.type === "Random noise (custom slope)" }
                    SpinBox { visible: page.sig.type === "Random noise (custom slope)"; from: -60; to: 60; value: Math.round((page.sig.slopeDbPerOctave || -3) * 10); editable: true; textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10); onValueModified: page.setSignal("slopeDbPerOctave", value / 10) }
                    Text { text: "Sweep Hz"; color: Theme.muted; visible: page.sig.type.indexOf("sweep") >= 0 }
                    RowLayout {
                        visible: page.sig.type.indexOf("sweep") >= 0
                        SpinBox { from: 1; to: 96000; value: page.sig.sweepStartHz || 20; editable: true; onValueModified: page.setSignal("sweepStartHz", value) }
                        SpinBox { from: 1; to: 96000; value: page.sig.sweepEndHz || 20000; editable: true; onValueModified: page.setSignal("sweepEndHz", value) }
                    }
                    Text { text: "Sweep / gap s"; color: Theme.muted; visible: page.sig.type.indexOf("sweep") >= 0 }
                    RowLayout {
                        visible: page.sig.type.indexOf("sweep") >= 0
                        SpinBox { from: 1; to: 120; value: page.sig.sweepSeconds || 5; editable: true; onValueModified: page.setSignal("sweepSeconds", value) }
                        SpinBox { from: 0; to: 60; value: page.sig.sweepSilenceSeconds || 1; editable: true; onValueModified: page.setSignal("sweepSilenceSeconds", value) }
                        CheckBox { text: "loop"; checked: page.sig.loop !== false; onToggled: page.setSignal("loop", checked) }
                    }
                    Text { text: "Period (2^n)"; color: Theme.muted; visible: page.sig.type.indexOf("Pseudorandom") >= 0 }
                    SpinBox { visible: page.sig.type.indexOf("Pseudorandom") >= 0; from: 10; to: 21; value: page.sig.periodLog2 || 16; editable: true; onValueModified: page.setSignal("periodLog2", value) }
                    Text { text: "Band limit"; color: Theme.muted }
                    RowLayout {
                        CheckBox { checked: page.sig.bandLimit === true; onToggled: page.setSignal("bandLimit", checked) }
                        SpinBox { enabled: page.sig.bandLimit === true; from: 5; to: 2000; value: page.sig.highPassHz || 20; editable: true; onValueModified: page.setSignal("highPassHz", value) }
                        SpinBox { enabled: page.sig.bandLimit === true; from: 1000; to: 96000; value: page.sig.lowPassHz || 20000; editable: true; onValueModified: page.setSignal("lowPassHz", value) }
                    }
                    Text { text: "Fade in ms"; color: Theme.muted }
                    SpinBox { from: 0; to: 10000; stepSize: 100; value: page.s.fadeInMs || 500; editable: true; onValueModified: win.notify(page.gen.apply({ fadeInMs: value })) }
                }
                ColumnLayout {
                    visible: page.s.mode === "File"
                    Layout.fillWidth: true
                    Text { text: "Playlist (" + (page.s.files || []).length + " files, played back to back)"; color: Theme.muted; font.pixelSize: 10 }
                    Repeater { model: page.s.files || []; Text { required property var modelData; text: modelData; color: Theme.text; font.pixelSize: 10; elide: Text.ElideMiddle; Layout.fillWidth: true } }
                    RowLayout {
                        Button { text: "Add files…"; onClicked: filesDlg.open() }
                        Button { text: "Clear"; onClicked: win.notify(page.gen.apply({ files: [] })) }
                        CheckBox { text: "loop"; checked: page.s.loopFiles !== false; onToggled: win.notify(page.gen.apply({ loopFiles: checked })) }
                    }
                }
            }

            Panel {
                title: "Presets"
                Layout.fillWidth: true
                Layout.fillHeight: true
                ListView {
                    Layout.fillWidth: true; Layout.fillHeight: true; clip: true
                    model: page.gen.presets
                    delegate: RowLayout {
                        required property var modelData
                        required property int index
                        width: ListView.view.width
                        Text { text: (index + 1) + ". " + modelData.name; color: Theme.text; Layout.fillWidth: true; elide: Text.ElideRight }
                        Text { text: Theme.db(modelData.level) + " dBFS"; color: Theme.muted; font.pixelSize: 10 }
                        ToolButton { text: "Recall"; onClicked: page.gen.recallPreset(index) }
                        ToolButton { text: "Store"; onClicked: page.gen.storePreset(index, presetName.text.length ? presetName.text : modelData.name) }
                    }
                }
                RowLayout {
                    TextField { id: presetName; Layout.fillWidth: true; placeholderText: "Name for Store / new preset" }
                    Button { text: "New"; onClicked: page.gen.storePreset(-1, presetName.text.length ? presetName.text : "Preset") }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 8
            Panel {
                title: "Generator"
                Layout.fillWidth: true
                Rectangle {
                    Layout.fillWidth: true
                    Layout.preferredHeight: 86
                    radius: 6
                    color: page.st.enabled ? "#3d2a00" : "#16191d"
                    border.color: page.st.enabled ? Theme.warn : Theme.border
                    ColumnLayout {
                        anchors.centerIn: parent
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            readonly property bool deviceLost: !page.st.enabled && (page.st.error || "").startsWith("muted:")
                            text: page.st.enabled ? "OUTPUT ACTIVE" : page.st.emergency ? "MUTED BY EMERGENCY STOP" : deviceLost ? "MUTED: OUTPUT DEVICE WAS LOST" : "OUTPUT OFF"
                            color: page.st.enabled ? Theme.warn : deviceLost ? Theme.alarm : Theme.muted; font.pixelSize: 20; font.bold: true
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            text: page.st.deviceOpen ? "→ " + page.st.deviceName + " · outputs " + (page.st.channels || []).map(c => c + 1).join(", ") : "no output device"
                            color: Theme.text; font.pixelSize: 12
                        }
                        Text {
                            Layout.alignment: Qt.AlignHCenter
                            visible: !page.st.enabled && (page.st.error || "").startsWith("muted:")
                            text: "It stays off when the device comes back. Check the system, then enable it again (it fades in)."
                            color: Theme.muted; font.pixelSize: 11
                        }
                    }
                }
                RowLayout {
                    Button {
                        text: "Enable output"
                        enabled: !page.st.enabled && page.st.deviceOpen && (page.st.channels || []).length > 0
                        font.bold: true
                        onClicked: win.notify(page.gen.enable())
                    }
                    Button { text: "Disable"; enabled: page.st.enabled === true; onClicked: page.gen.disable() }
                    Item { Layout.fillWidth: true }
                    Text { text: "safety limit " + Theme.db(page.gen.safetyLimit) + " dBFS"; color: Theme.muted }
                }
            }
            Panel {
                title: "Level"
                Layout.fillWidth: true
                RowLayout {
                    Text { text: Theme.db(page.sig.levelDbfs); color: Theme.text; font.pixelSize: 44; font.family: Theme.mono; font.bold: true }
                    Text { text: "dBFS"; color: Theme.muted; Layout.alignment: Qt.AlignBottom; bottomPadding: 8 }
                    Item { Layout.fillWidth: true }
                    ColumnLayout {
                        Text { text: "estimated peak " + Theme.db(page.st.estimatedPeak) + " dBFS"; color: page.st.headroomWarning ? Theme.alarm : Theme.muted; font.pixelSize: 11 }
                        Text { text: "output peak " + Theme.db(page.st.outputPeak) + " dBFS"; color: Theme.muted; font.pixelSize: 11 }
                        Text { text: page.st.clipping ? "CLIPPING (" + page.st.clipCount + " samples)" : "no clipping"; color: page.st.clipping ? Theme.alarm : Theme.ok; font.pixelSize: 11; font.bold: page.st.clipping === true }
                    }
                }
                Slider {
                    id: levelSlider
                    Layout.fillWidth: true
                    from: -80; to: page.gen.safetyLimit; stepSize: 0.5
                    value: page.sig.levelDbfs !== undefined ? page.sig.levelDbfs : -30
                    onMoved: if (!pressed) page.requestLevel(value)
                    onPressedChanged: if (!pressed) page.requestLevel(value)
                }
                RowLayout {
                    Repeater {
                        model: [-6, -3, -1, 1, 3, 6]
                        Button { required property var modelData; text: (modelData > 0 ? "+" : "") + modelData + " dB"; onClicked: page.requestLevel((page.sig.levelDbfs || -30) + modelData) }
                    }
                }
                Text {
                    visible: page.st.headroomWarning === true
                    text: "Warning: this signal type at this level is expected to reach full scale and clip."
                    color: Theme.alarm; font.pixelSize: 12; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                Text { visible: (page.st.error || "") !== ""; text: page.st.error || ""; color: Theme.warn; wrapMode: Text.Wrap; Layout.fillWidth: true }
            }
            Panel {
                title: "Safety"
                Layout.fillWidth: true
                Text {
                    text: "The generator always starts switched off at a low level. Changing the device never starts output. Level steps above 10 dB ask for confirmation. Emergency stop (toolbar, Ctrl+Shift+M, Pause, F12) mutes every output within about 2 ms."
                    color: Theme.muted; wrapMode: Text.Wrap; Layout.fillWidth: true; font.pixelSize: 11
                }
                RowLayout {
                    Text { text: "Safety limit"; color: Theme.muted }
                    SpinBox { id: limit; from: -60; to: 0; value: page.gen.safetyLimit; editable: true }
                    Button { text: "Apply"; onClicked: { var e = page.gen.setSafetyLimit(limit.value, false); if (e.length) limitDialog.open(); else win.notify("Safety limit set") } }
                }
            }
            Item { Layout.fillHeight: true }
        }
    }

    Dialog {
        id: confirmDialog
        modal: true; anchors.centerIn: parent
        title: "Large level increase"
        standardButtons: Dialog.Yes | Dialog.Cancel
        Label { text: "Raise the generator level to " + page.pendingLevel.toFixed(1) + " dBFS?\nThis is more than 10 dB above the current level while the output is active." }
        onAccepted: win.notify(page.gen.setLevel(page.pendingLevel, true))
    }
    Dialog {
        id: limitDialog
        modal: true; anchors.centerIn: parent
        title: "Raise safety limit"
        standardButtons: Dialog.Yes | Dialog.Cancel
        Label { text: "Allow generator levels up to " + limit.value + " dBFS?\nHigh levels can damage loudspeakers and hearing." }
        onAccepted: win.notify(page.gen.setSafetyLimit(limit.value, true))
    }
    FileDialog {
        id: filesDlg
        fileMode: FileDialog.OpenFiles
        nameFilters: ["Audio (*.wav *.aif *.aiff *.aifc)"]
        onAccepted: {
            var list = (page.s.files || []).slice()
            for (var i = 0; i < selectedFiles.length; ++i) list.push(decodeURIComponent(selectedFiles[i].toString().replace(/^file:\/{3}/, "")))
            win.notify(page.gen.apply({ files: list }))
        }
    }
}
