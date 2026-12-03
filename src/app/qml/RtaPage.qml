// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    id: page
    property bool spectrographMode: false
    readonly property var rta: App.rta
    property var cfg: rta.selected >= 0 ? rta.config(rta.selected) : ({})
    readonly property bool calibrated: rta.readout.calibrated === true
    readonly property var inputChannels: App.channels.filter(c => !c.virtual || true)

    Connections { target: page.rta; function onEnginesChanged() { page.cfg = page.rta.selected >= 0 ? page.rta.config(page.rta.selected) : ({}) } }
    function set(key, value) { var m = {}; m[key] = value; rta.setConfig(rta.selected, m); cfg = rta.config(rta.selected) }
    function channelIndex(id) { for (var i = 0; i < App.channels.length; ++i) if (App.channels[i].id === id) return i; return -1 }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        ColumnLayout {
            Layout.preferredWidth: 290
            Layout.maximumWidth: 290
            Layout.fillWidth: false
            Layout.fillHeight: true
            spacing: 8

            Panel {
                title: "Spectrum engines"
                Layout.fillWidth: true
                RowLayout {
                    ComboBox { id: addChannel; Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id" }
                    Button { text: "Add"; enabled: addChannel.currentIndex >= 0; onClicked: page.rta.addEngine(addChannel.currentValue) }
                }
                Text { visible: App.channels.length === 0; text: "Open an input device first (Audio Devices)."; color: Theme.warn; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true }
                Repeater {
                    model: page.rta.engines
                    delegate: RowLayout {
                        required property var modelData
                        Layout.fillWidth: true
                        CheckBox { checked: modelData.visible; onToggled: page.rta.setEngineVisible(modelData.id, checked); ToolTip.text: "Show"; ToolTip.visible: hovered }
                        Rectangle { width: 10; height: 10; radius: 5; color: modelData.color }
                        Text {
                            Layout.fillWidth: true; elide: Text.ElideRight
                            text: modelData.name; color: page.rta.selected === modelData.id ? Theme.accent : Theme.text; font.pixelSize: 12
                            MouseArea { anchors.fill: parent; onClicked: page.rta.selected = modelData.id }
                        }
                        Text { visible: (modelData.state || "") !== ""; text: (modelData.state || "").toUpperCase(); color: modelData.state === "paused" ? Theme.muted : Theme.alarm; font.pixelSize: 10; font.bold: true }
                        ToolButton { text: modelData.active ? "❚❚" : "▶"; onClicked: page.rta.setEngineActive(modelData.id, !modelData.active); ToolTip.text: modelData.active ? "Pause" : "Resume"; ToolTip.visible: hovered }
                        ToolButton { text: "✕"; onClicked: page.rta.removeEngine(modelData.id) }
                    }
                }
            }

            Panel {
                title: "Selected engine"
                Layout.fillWidth: true
                visible: page.rta.selected >= 0
                GridLayout {
                    columns: 2
                    columnSpacing: 8
                    rowSpacing: 4
                    Layout.fillWidth: true
                    Text { text: "Input"; color: Theme.muted }
                    ComboBox { Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id"; currentIndex: page.channelIndex(page.cfg.channel); onActivated: page.set("channel", currentValue) }
                    Text { text: "FFT size"; color: Theme.muted }
                    ComboBox {
                        Layout.fillWidth: true
                        model: [128, 256, 512, 1024, 2048, 4096, 8192, 16384, 32768, 65536, 131072]
                        currentIndex: model.indexOf(page.cfg.fftSize)
                        onActivated: page.set("fftSize", model[currentIndex])
                    }
                    Text { text: "Window"; color: Theme.muted }
                    ComboBox {
                        Layout.fillWidth: true
                        model: ["Hann", "Hamming", "Blackman", "Blackman-Harris", "Nuttall", "Flat Top", "Kaiser", "Tukey", "Bartlett", "Rectangular"]
                        currentIndex: model.indexOf(page.cfg.window)
                        onActivated: page.set("window", model[currentIndex])
                    }
                    Text { text: "Overlap"; color: Theme.muted }
                    ComboBox { Layout.fillWidth: true; model: ["0 %", "50 %", "75 %", "87.5 %"]; property var v: [0, 0.5, 0.75, 0.875]; currentIndex: v.indexOf(page.cfg.overlap); onActivated: page.set("overlap", v[currentIndex]) }
                    Text { text: "Averaging"; color: Theme.muted }
                    ComboBox { Layout.fillWidth: true; model: ["None", "FIFO", "Exponential", "Infinite"]; currentIndex: model.indexOf(page.cfg.averaging); onActivated: page.set("averaging", model[currentIndex]) }
                    Text { text: page.cfg.averaging === "FIFO" && !page.cfg.fifoByTime ? "Frames" : "Seconds"; color: Theme.muted }
                    RowLayout {
                        SpinBox { visible: page.cfg.averaging === "FIFO" && !page.cfg.fifoByTime; from: 1; to: 256; value: page.cfg.averageFrames || 8; editable: true; onValueModified: page.set("averageFrames", value) }
                        SpinBox {
                            visible: page.cfg.averaging === "Exponential" || (page.cfg.averaging === "FIFO" && page.cfg.fifoByTime)
                            from: 1; to: 600; stepSize: 1; editable: true
                            value: Math.round((page.cfg.averageSeconds || 1) * 10)
                            textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10)
                            onValueModified: page.set("averageSeconds", value / 10)
                        }
                        CheckBox { visible: page.cfg.averaging === "FIFO"; text: "by time"; checked: page.cfg.fifoByTime === true; onToggled: page.set("fifoByTime", checked) }
                    }
                    Text { text: "Weighting"; color: Theme.muted }
                    ComboBox { Layout.fillWidth: true; model: ["Z", "A", "C"]; currentIndex: model.indexOf(page.cfg.weighting); onActivated: page.set("weighting", model[currentIndex]) }
                    Text { text: "Banding"; color: Theme.muted }
                    ComboBox {
                        Layout.fillWidth: true
                        model: ["Narrowband", "1/1 octave", "1/3 octave", "1/6 octave", "1/12 octave", "1/24 octave", "1/48 octave"]
                        property var v: [0, 1, 3, 6, 12, 24, 48]
                        currentIndex: v.indexOf(page.cfg.bandFraction)
                        onActivated: page.set("bandFraction", v[currentIndex])
                    }
                    Text { text: "Peak hold"; color: Theme.muted }
                    RowLayout {
                        CheckBox { checked: page.cfg.peakHold === true; onToggled: page.set("peakHold", checked) }
                        SpinBox { from: 0; to: 60; value: page.cfg.peakDecayDbPerSecond || 0; editable: true; enabled: page.cfg.peakHold === true; onValueModified: page.set("peakDecayDbPerSecond", value); ToolTip.text: "Decay dB/s (0 = infinite hold)"; ToolTip.visible: hovered }
                        ToolButton { text: "Clear"; onClicked: page.rta.clearPeak(page.rta.selected) }
                    }
                    Text { text: "THD"; color: Theme.muted }
                    CheckBox { checked: page.cfg.harmonicAnalysis === true; onToggled: page.set("harmonicAnalysis", checked); text: "harmonic analysis" }
                }
                RowLayout {
                    Button { text: "Capture"; onClicked: win.notify(page.rta.capture(page.rta.selected)) }
                    Button { text: "Capture all"; onClicked: win.notify(page.rta.captureAll()) }
                    Button { text: "Reset avg"; onClicked: page.rta.resetAverages(page.rta.selected) }
                }
            }

            Panel {
                title: "Readout"
                Layout.fillWidth: true
                GridLayout {
                    columns: 3
                    Repeater {
                        model: [["Z", page.rta.readout.levelZ], ["A", page.rta.readout.levelA], ["C", page.rta.readout.levelC]]
                        delegate: Column {
                            required property var modelData
                            Text { text: "L" + modelData[0]; color: Theme.muted; font.pixelSize: 10 }
                            Text { text: Theme.db(modelData[1]); color: Theme.text; font.pixelSize: 22; font.family: Theme.mono }
                        }
                    }
                }
                Text { text: page.calibrated ? "dB SPL (calibrated input)" : "dBFS — input not calibrated"; color: page.calibrated ? Theme.ok : Theme.warn; font.pixelSize: 11 }
                Text {
                    visible: page.rta.readout.thdPercent !== undefined
                    text: "THD " + Theme.num(page.rta.readout.thdPercent, 3) + " %   THD+N " + Theme.num(page.rta.readout.thdnPercent, 3) + " %\nfundamental " + Theme.hz(page.rta.readout.fundamental)
                          + " · tone " + Theme.num(page.rta.readout.toneLevel, 2) + " " + page.rta.readout.unit
                    color: Theme.text; font.pixelSize: 11; font.family: Theme.mono
                    ToolTip.text: "Tone level: power of the fundamental's whole spectral peak (Z-weighted). Unlike the line\nlevel it does not depend on where the tone falls between FFT bins: use it for tone level checks."
                    ToolTip.visible: toneHover.hovered
                    HoverHandler { id: toneHover }
                }
                Text {
                    text: page.rta.readout.fft ? "FFT " + page.rta.readout.fft + " · Δf " + Theme.num(page.rta.readout.resolution, 2) + " Hz · window " + Theme.num(page.rta.readout.windowMs, 0) + " ms · " + page.rta.readout.frames + " frames" : "no data"
                    ToolTip.text: "The window is the time each spectrum covers: a change in the signal takes about this long to show fully.\nLarger FFTs resolve lower frequencies but react more slowly. The display still updates 25 times a second."
                    ToolTip.visible: windowHover.hovered
                    HoverHandler { id: windowHover }
                    color: Theme.muted; font.pixelSize: 10
                }
            }

            Panel {
                title: "Ring-out"
                Layout.fillWidth: true
                RowLayout {
                    CheckBox { text: "find feedback peaks"; checked: page.rta.ringOut; onToggled: page.rta.ringOut = checked }
                    Text { text: "above"; color: Theme.muted }
                    SpinBox {
                        from: 3; to: 40; value: page.rta.ringThresholdDb; editable: true; implicitWidth: 76
                        onValueModified: page.rta.ringThresholdDb = value
                        ToolTip.text: "How far a narrow peak must stand above its ±1/3-octave surroundings"; ToolTip.visible: hovered
                    }
                    Text { text: "dB"; color: Theme.muted }
                }
                Text {
                    visible: page.rta.ringOut && (page.rta.readout.ringing || []).length === 0
                    text: "No narrow peak stands out."; color: Theme.muted; font.pixelSize: 11
                }
                Repeater {
                    model: page.rta.ringOut ? (page.rta.readout.ringing || []) : []
                    delegate: RowLayout {
                        required property var modelData
                        readonly property bool persistent: modelData.seconds >= 2
                        spacing: 10
                        Text { text: Theme.hz(modelData.frequency); color: persistent ? Theme.alarm : Theme.text; font.family: Theme.mono; font.bold: persistent; Layout.preferredWidth: 70 }
                        Text { text: modelData.note; color: Theme.muted; font.family: Theme.mono; Layout.preferredWidth: 80 }
                        Text { text: "+" + Theme.num(modelData.prominence, 1) + " dB"; color: Theme.text; font.family: Theme.mono; Layout.preferredWidth: 72 }
                        Text { text: Theme.num(modelData.seconds, 0) + " s"; color: persistent ? Theme.alarm : Theme.muted; font.family: Theme.mono }
                    }
                }
                Text {
                    visible: page.rta.ringOut
                    text: "Red: present for 2 s or more, a likely feedback frequency. Narrowband with 16K or more gives exact frequencies; the list works in any banding."
                    color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
            }

            Panel {
                title: "Spectrograph"
                Layout.fillWidth: true
                visible: page.spectrographMode
                GridLayout {
                    columns: 2
                    Text { text: "Palette"; color: Theme.muted }
                    ComboBox { id: palette; Layout.fillWidth: true; model: sg.paletteNames; currentIndex: 0; onActivated: sg.palette = currentIndex }
                    Text { text: "Top (dB)"; color: Theme.muted }
                    SpinBox { from: -150; to: 160; value: page.calibrated ? 100 : 0; editable: true; onValueModified: sg.maxDb = value; Component.onCompleted: sg.maxDb = value }
                    Text { text: "Range (dB)"; color: Theme.muted }
                    SpinBox { id: range; from: 10; to: 160; value: 80; editable: true; onValueModified: sg.minDb = sg.maxDb - value; Component.onCompleted: sg.minDb = sg.maxDb - value }
                    Text { text: "History rows"; color: Theme.muted }
                    SpinBox { from: 100; to: 4000; stepSize: 100; value: 600; editable: true; onValueModified: sg.historyRows = value }
                    Text { text: "Pause"; color: Theme.muted }
                    CheckBox { onToggled: sg.paused = checked }
                }
                Text { text: "Rows follow the FFT frames: use more overlap or a smaller FFT for finer time resolution."; color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
            }
            Item { Layout.fillHeight: true }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            spacing: 6
            AlertBanners { Layout.fillWidth: true; alerts: page.rta.alerts }
            Plot {
                id: plot
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: page.spectrographMode ? 1 : 3
                title: "Spectrum"
                view.source: page.rta
                view.kind: PlotView.Magnitude
                view.xMin: 20; view.xMax: 20000
                view.yMin: page.calibrated ? 0 : -140
                view.yMax: page.calibrated ? 130 : 0
                view.yUnit: page.calibrated ? "dB SPL" : "dBFS"
            }
            Rectangle {
                visible: page.spectrographMode
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: 3
                color: Theme.panel; radius: 4; border.color: Theme.border
                SpectrogramView {
                    id: sg
                    anchors { fill: parent; margins: 1; leftMargin: 44; bottomMargin: 18 }
                    source: page.spectrographMode ? page.rta : null
                }
                Repeater {
                    model: [20, 50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000]
                    Text {
                        required property var modelData
                        visible: modelData >= sg.fMin && modelData <= sg.fMax
                        x: sg.x + sg.width * Math.log(modelData / sg.fMin) / Math.log(sg.fMax / sg.fMin) - width / 2
                        y: sg.y + sg.height + 2
                        text: modelData >= 1000 ? (modelData / 1000) + "k" : modelData
                        color: Theme.muted; font.pixelSize: 10
                    }
                }
                Text { x: 4; y: sg.y; text: "now"; color: Theme.muted; font.pixelSize: 10 }
                Text { x: 4; y: sg.y + sg.height - height; text: "-" + sg.secondsShown.toFixed(1) + " s"; color: Theme.muted; font.pixelSize: 10 }
            }
        }
    }
}
