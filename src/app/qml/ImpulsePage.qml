// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    id: page
    readonly property var ir: App.ir
    readonly property var a: ir.analysis
    property var outputs: App.outputDevicesOpen()
    Connections { target: App; function onStatusChanged() { page.outputs = App.outputDevicesOpen() } }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        ScrollView {
            Layout.preferredWidth: 310
            Layout.fillHeight: true
            contentWidth: availableWidth
            ColumnLayout {
                width: parent.width
                spacing: 8
                Panel {
                    title: "Measure"
                    Layout.fillWidth: true
                    GridLayout {
                        columns: 2
                        columnSpacing: 8
                        Layout.fillWidth: true
                        Text { text: "Method"; color: Theme.muted }
                        ComboBox { id: method; Layout.fillWidth: true; model: ["Dual-channel (any signal)", "Log sweep (single channel)", "Periodic noise (internal ref)"] }
                        Text { text: "Reference"; color: Theme.muted; visible: method.currentIndex === 0 }
                        ComboBox { id: refCh; visible: method.currentIndex === 0; Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id" }
                        Text { text: "Measurement"; color: Theme.muted }
                        ComboBox { id: measCh; Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id"; currentIndex: Math.min(1, App.channels.length - 1) }
                        Text { text: "Length"; color: Theme.muted }
                        ComboBox { id: len; Layout.fillWidth: true; model: [16384, 32768, 65536, 131072, 262144, 524288]; currentIndex: 3 }
                        Text { text: "Averages"; color: Theme.muted; visible: method.currentIndex !== 1 }
                        SpinBox { id: avgs; visible: method.currentIndex !== 1; from: 1; to: 32; value: 4; editable: true }
                        Text { text: "Output"; color: Theme.muted; visible: method.currentIndex > 0 }
                        ComboBox { id: outDev; visible: method.currentIndex > 0; Layout.fillWidth: true; model: page.outputs; textRole: "name"; valueRole: "id" }
                        Text { text: "Out channels"; color: Theme.muted; visible: method.currentIndex > 0 }
                        TextField { id: outCh; visible: method.currentIndex > 0; Layout.fillWidth: true; text: "1"; placeholderText: "e.g. 1,2" }
                        Text { text: "Level dBFS"; color: Theme.muted; visible: method.currentIndex > 0 }
                        SpinBox { id: lvl; visible: method.currentIndex > 0; from: -80; to: App.gen.safetyLimit; value: -24; editable: true }
                        Text { text: "Sweep s"; color: Theme.muted; visible: method.currentIndex === 1 }
                        SpinBox { id: swSec; visible: method.currentIndex === 1; from: 1; to: 60; value: 5; editable: true }
                        Text { text: "Tail s"; color: Theme.muted; visible: method.currentIndex === 1 }
                        SpinBox { id: tail; visible: method.currentIndex === 1; from: 0; to: 20; value: 2; editable: true }
                    }
                    Text {
                        visible: method.currentIndex > 0
                        text: "AETHER will play a signal on " + (outDev.currentText || "the selected output") + ". Check the level first."
                        color: Theme.warn; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
                    }
                    RowLayout {
                        Button {
                            text: page.ir.running ? "Running…" : "Measure"
                            enabled: !page.ir.running
                            onClicked: {
                                var chans = outCh.text.split(",").map(s => parseInt(s) - 1).filter(v => v >= 0)
                                win.notify(page.ir.measure({ method: ["dual", "sweep", "prn"][method.currentIndex], reference: refCh.currentValue, measurement: measCh.currentValue,
                                    length: len.model[len.currentIndex], averages: avgs.value, output: outDev.currentValue, outputChannels: chans, level: lvl.value,
                                    sweepSeconds: swSec.value, tail: tail.value }))
                            }
                        }
                        Button { text: "Cancel"; enabled: page.ir.running; onClicked: page.ir.cancel() }
                    }
                    ProgressBar { Layout.fillWidth: true; value: page.ir.progress; visible: page.ir.running }
                    Text { text: page.ir.stage; color: Theme.muted; font.pixelSize: 11; visible: page.ir.running }
                }
                Panel {
                    title: "Files and traces"
                    Layout.fillWidth: true
                    RowLayout {
                        Button { text: "Import WAV…"; onClicked: importDlg.open() }
                        Button { text: "Export WAV…"; enabled: page.a.valid === true; onClicked: exportDlg.open() }
                    }
                    RowLayout {
                        Button { text: "Save as trace"; enabled: page.a.valid === true; onClicked: win.notify(page.ir.saveAsTrace("")) }
                        Button { text: "Export table…"; enabled: page.a.valid === true; onClicked: tableDlg.open() }
                    }
                    ComboBox {
                        Layout.fillWidth: true
                        model: App.traces.traces.filter(t => t.kind === "Impulse")
                        textRole: "name"; valueRole: "id"
                        displayText: "Load impulse trace…"
                        onActivated: win.notify(page.ir.loadTrace(currentValue))
                    }
                }
                Panel {
                    title: "Analysis"
                    Layout.fillWidth: true
                    GridLayout {
                        columns: 2
                        Text { text: "Bands"; color: Theme.muted }
                        ComboBox { id: bands; model: ["1/1 octave", "1/3 octave"]; onActivated: page.ir.reanalyze({ bands: currentIndex === 0 ? 1 : 3 }) }
                        Text { text: "Early/late ms"; color: Theme.muted }
                        SpinBox { from: 5; to: 200; value: 80; editable: true; onValueModified: page.ir.reanalyze({ earlyLateMs: value }) }
                        Text { text: "Reflections ≥ dB"; color: Theme.muted }
                        SpinBox { from: -60; to: -3; value: -30; editable: true; onValueModified: page.ir.reanalyze({ threshold: value }) }
                        Text { text: "Speech LA (dB)"; color: Theme.muted }
                        SpinBox { id: speech; from: 0; to: 100; value: 0; editable: true; ToolTip.text: "0 = noiseless STI (no level corrections)"; ToolTip.visible: hovered }
                        Text { text: "Noise 125…8k"; color: Theme.muted }
                        TextField { id: noise; Layout.fillWidth: true; placeholderText: "7 octave levels, dB SPL" }
                    }
                    Button {
                        text: "Apply STI conditions"
                        onClicked: {
                            var n = noise.text.split(/[ ,;]+/).filter(s => s.length).map(parseFloat)
                            page.ir.reanalyze({ speechDb: speech.value, noiseDb: n.length === 7 ? n : [] })
                        }
                    }
                }
                Panel {
                    title: "Result"
                    Layout.fillWidth: true
                    visible: page.a.valid === true
                    Text { text: page.a.name + "\n" + page.a.description; color: Theme.text; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    Text {
                        text: "onset " + Theme.num(page.a.onsetMs, 2) + " ms · peak " + Theme.num(page.a.peakMs, 2) + " ms · distance " + Theme.num(page.a.distanceM, 2) + " m"
                        color: Theme.muted; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
                    }
                    GridLayout {
                        columns: 4
                        Repeater {
                            model: [["STI", page.a.sti], ["STIPA", page.a.stipa], ["CIS", page.a.cis], ["ALcons %", page.a.alcons]]
                            Column {
                                required property var modelData
                                Text { text: modelData[0]; color: Theme.muted; font.pixelSize: 10 }
                                Text { text: Theme.num(modelData[1], modelData[0] === "ALcons %" ? 1 : 2); color: Theme.text; font.pixelSize: 18; font.family: Theme.mono }
                            }
                        }
                    }
                    Text { text: "Rating: " + page.a.stiRating + " · corrections: " + page.a.stiCorrections; color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
                    Text { text: "Reflections (re direct)"; color: Theme.muted; font.pixelSize: 10; visible: (page.a.reflections || []).length > 0 }
                    Repeater {
                        model: (page.a.reflections || []).slice(0, 8)
                        Text { required property var modelData; text: "+" + Theme.num(modelData.timeMs, 2) + " ms  " + Theme.num(modelData.levelDb, 1) + " dB  +" + Theme.num(modelData.pathM, 2) + " m"; color: Theme.text; font.pixelSize: 11; font.family: Theme.mono }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            TabBar {
                id: tabs
                Layout.fillWidth: true
                Repeater {
                    model: ["Linear IR", "Log IR", "ETC", "Schroeder", "Frequency", "Spectrogram", "Histogram", "All bands"]
                    TabButton { required property var modelData; text: modelData }
                }
            }
            StackLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                currentIndex: tabs.currentIndex
                Plot { title: "Impulse response (normalised)"; view.source: page.ir; view.kind: PlotView.ImpulseLinear; view.logX: false; view.xMin: -10; view.xMax: 300; view.yMin: -1.1; view.yMax: 1.1; view.xUnit: "ms"; view.yUnit: "" }
                Plot { title: "Impulse response, log magnitude"; view.source: page.ir; view.kind: PlotView.ImpulseLog; view.logX: false; view.xMin: -10; view.xMax: 1500; view.yMin: -100; view.yMax: 5; view.xUnit: "ms"; view.yUnit: "dB" }
                Plot { title: "Energy-time curve (red: detected reflections)"; view.source: page.ir; view.kind: PlotView.ImpulseEtc; view.logX: false; view.xMin: -5; view.xMax: 200; view.yMin: -80; view.yMax: 5; view.xUnit: "ms"; view.yUnit: "dB" }
                Plot { title: "Schroeder decay curves (broadband white, octave bands coloured)"; view.source: page.ir; view.kind: PlotView.ImpulseEdc; view.logX: false; view.xMin: 0; view.xMax: 3000; view.yMin: -70; view.yMax: 2; view.xUnit: "ms"; view.yUnit: "dB" }
                ColumnLayout {
                    RowLayout {
                        Switch { id: fdw; text: "Frequency-dependent window"; checked: page.ir.fdw; onToggled: { page.ir.fdw = checked; page.ir.reanalyze({}) } }
                        Text { text: "cycles"; color: Theme.muted }
                        SpinBox { from: 1; to: 100; value: page.ir.fdwCycles; editable: true; onValueModified: { page.ir.fdwCycles = value; page.ir.reanalyze({}) } }
                    }
                    Plot { Layout.fillWidth: true; Layout.fillHeight: true; title: "Frequency response"; view.source: page.ir; view.kind: PlotView.ImpulseFrequency; view.xMin: 20; view.xMax: 20000; view.yMin: -60; view.yMax: 20; view.yUnit: "dB" }
                }
                Rectangle {
                    color: Theme.panel; radius: 4; border.color: Theme.border
                    SpectrogramView {
                        id: irSg
                        anchors { fill: parent; margins: 1; leftMargin: 40; bottomMargin: 18 }
                        source: tabs.currentIndex === 5 ? page.ir : null
                        historyRows: 400; minDb: -110; maxDb: -10; palette: 2
                    }
                    Text { x: 4; y: 4; text: "time ↑"; color: Theme.muted; font.pixelSize: 10 }
                    Repeater {
                        model: [50, 100, 200, 500, 1000, 2000, 5000, 10000, 20000]
                        Text {
                            required property var modelData
                            visible: modelData >= irSg.fMin && modelData <= irSg.fMax
                            x: irSg.x + irSg.width * Math.log(modelData / irSg.fMin) / Math.log(irSg.fMax / irSg.fMin) - width / 2
                            y: irSg.y + irSg.height + 2
                            text: modelData >= 1000 ? (modelData / 1000) + "k" : modelData
                            color: Theme.muted; font.pixelSize: 10
                        }
                    }
                }
                ColumnLayout {
                    RowLayout {
                        Text { text: "Parameter"; color: Theme.muted }
                        ComboBox { model: ["T30", "T20", "EDT", "C50", "C80", "D50", "Ts"]; onActivated: { page.ir.histogramParameter = currentText; page.ir.reanalyze({}) } }
                    }
                    Plot { Layout.fillWidth: true; Layout.fillHeight: true; title: "Per-band values"; view.source: page.ir; view.kind: PlotView.Histogram; view.xMin: 40; view.xMax: 12000; view.yMin: 0; view.yMax: 3; view.yUnit: page.ir.histogramParameter }
                }
                Rectangle {
                    color: Theme.panel; radius: 4; border.color: Theme.border
                    readonly property var cols: ["band", "EDT", "T20", "T30", "RT60", "C35", "C50", "C80", "Cte", "D50", "Ts", "INR", "Curvature", "rT30"]
                    ListView {
                        id: table
                        anchors.fill: parent
                        anchors.margins: 8
                        clip: true
                        model: page.ir.bandTable
                        header: Row {
                            Repeater {
                                model: table.parent.cols
                                Text { required property var modelData; width: 74; text: modelData + (["EDT", "T20", "T30", "RT60"].includes(modelData) ? " s" : ["C35", "C50", "C80", "Cte", "INR"].includes(modelData) ? " dB" : modelData === "D50" ? " %" : modelData === "Ts" ? " ms" : ""); color: Theme.muted; font.pixelSize: 11; font.bold: true }
                            }
                        }
                        delegate: Row {
                            required property var modelData
                            Repeater {
                                model: table.parent.cols
                                Text {
                                    required property var modelData
                                    required property int index
                                    width: 74
                                    readonly property var v: parent.modelData[modelData]
                                    // ISO 3382 dynamic range not met: value marked with * (see the note below the table)
                                    readonly property bool flagged: parent.modelData[modelData + "_flag"] === true
                                    text: index === 0 ? v : (v === undefined || v === null ? "–" : Number(v).toFixed(["EDT", "T20", "T30", "RT60", "rT30"].includes(modelData) ? 3 : 1) + (flagged ? "*" : ""))
                                    color: flagged ? Theme.warn : Theme.text; font.pixelSize: 12; font.family: Theme.mono
                                }
                            }
                        }
                        footer: Text {
                            topPadding: 6
                            text: "* below the ISO 3382 dynamic-range requirement (evaluation range at least 10 dB above the noise: INR ≥ 20 dB for EDT, 35 dB for T20, 45 dB for T30). RT60 uses T30, else T20, that meets it."
                            color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; width: table.width
                        }
                    }
                }
            }
        }
    }
    FileDialog { id: importDlg; nameFilters: ["Audio (*.wav *.aif *.aiff)"]; onAccepted: win.notify(page.ir.importWav(selectedFile)) }
    FileDialog { id: exportDlg; fileMode: FileDialog.SaveFile; nameFilters: ["WAV (*.wav)"]; onAccepted: win.notify(page.ir.exportWav(selectedFile)) }
    FileDialog { id: tableDlg; fileMode: FileDialog.SaveFile; nameFilters: ["CSV (*.csv)"]; onAccepted: win.notify(page.ir.exportTable(selectedFile)) }
}
