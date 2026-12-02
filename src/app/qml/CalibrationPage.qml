// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    id: page
    property var reading: ({})
    property var verify: ({})
    readonly property int channel: chSel.currentIndex >= 0 ? chSel.currentValue : -1
    readonly property var info: { var c = App.channels.filter(x => x.id === page.channel); return c.length ? c[0] : ({}) }
    function infoMap() { return { microphone: mic.text, serial: serial.text, inputGainDb: gain.value, notes: notes.text } }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8
        ColumnLayout {
            Layout.preferredWidth: 480
            Layout.maximumWidth: 480
            Layout.fillWidth: false
            Layout.fillHeight: true
            Panel {
                title: "Input"
                Layout.fillWidth: true
                ComboBox { id: chSel; Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id" }
                Text {
                    text: page.info.calibrated ? "Calibrated: offset " + Theme.num(page.info.offsetDb, 2) + " dB (dB SPL = dBFS + offset) · " + page.info.calibrationDate + (page.info.microphone ? " · " + page.info.microphone : "")
                                               : "Not calibrated: this input reads in dBFS only."
                    color: page.info.calibrated ? Theme.ok : Theme.warn; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                GridLayout {
                    columns: 2
                    Text { text: "Microphone"; color: Theme.muted }
                    TextField { id: mic; Layout.fillWidth: true; placeholderText: "model" }
                    Text { text: "Serial"; color: Theme.muted }
                    TextField { id: serial; Layout.fillWidth: true }
                    Text { text: "Input gain (dB)"; color: Theme.muted }
                    SpinBox { id: gain; from: -20; to: 80; editable: true }
                    Text { text: "Notes"; color: Theme.muted }
                    TextField { id: notes; Layout.fillWidth: true }
                }
            }
            Panel {
                title: "Acoustic calibrator"
                Layout.fillWidth: true
                Text { text: "Fit the calibrator on the microphone, switch it on, wait for a stable reading, then measure."; color: Theme.muted; wrapMode: Text.Wrap; Layout.fillWidth: true; font.pixelSize: 11 }
                RowLayout {
                    Text { text: "Reference"; color: Theme.muted }
                    ComboBox { id: refLevel; model: ["94.0", "104.0", "114.0", "124.0"]; editable: true }
                    Text { text: "dB SPL at"; color: Theme.muted }
                    ComboBox { id: refHz; model: ["1000", "250"]; editable: true }
                    Text { text: "Hz"; color: Theme.muted }
                }
                RowLayout {
                    Button { text: "Measure (3 s)"; enabled: page.channel >= 0; onClicked: page.reading = App.measureLevel(page.channel, 3.0) }
                    Button {
                        text: "Apply calibration"
                        enabled: page.reading.dbfs !== undefined
                        onClicked: win.notify(App.applyCalibrator(page.channel, parseFloat(refLevel.editText), parseFloat(refHz.editText), page.reading.dbfs, page.infoMap()))
                    }
                }
                Text {
                    visible: page.reading.dbfs !== undefined || page.reading.error !== undefined
                    text: page.reading.error !== undefined ? page.reading.error
                          : "measured " + Theme.num(page.reading.dbfs, 2) + " dBFS RMS (peak " + Theme.num(page.reading.peakDbfs, 1) + ") · tone " + Theme.hz(page.reading.frequency) + " · THD+N " + Theme.num(page.reading.thdPercent, 2) + " %"
                          + "\noffset would be " + Theme.num(parseFloat(refLevel.editText) - page.reading.dbfs, 2) + " dB"
                    color: page.reading.error !== undefined ? Theme.alarm : Theme.text; font.family: Theme.mono; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                Text {
                    visible: page.reading.frequency !== undefined && Math.abs(page.reading.frequency - parseFloat(refHz.editText)) > parseFloat(refHz.editText) * 0.05
                    text: "The dominant frequency does not match the calibrator frequency: check the calibrator is on and seated."
                    color: Theme.warn; wrapMode: Text.Wrap; Layout.fillWidth: true; font.pixelSize: 11
                }
            }
            Panel {
                title: "Sensitivity or manual offset"
                Layout.fillWidth: true
                GridLayout {
                    columns: 3
                    Text { text: "Sensitivity mV/Pa"; color: Theme.muted }
                    TextField { id: sens; text: "12.5"; validator: DoubleValidator {} }
                    Item {}
                    Text { text: "Interface full scale dBu"; color: Theme.muted }
                    TextField { id: fsdbu; text: "18"; validator: DoubleValidator {} }
                    Button { text: "Apply"; enabled: page.channel >= 0; onClicked: win.notify(App.applySensitivity(page.channel, parseFloat(sens.text), parseFloat(fsdbu.text), gain.value, page.infoMap())) }
                    Text { text: "Manual offset dB"; color: Theme.muted }
                    TextField { id: manual; text: "100"; validator: DoubleValidator {} }
                    Button { text: "Apply"; enabled: page.channel >= 0; onClicked: win.notify(App.applyManual(page.channel, parseFloat(manual.text), page.infoMap())) }
                }
                Button { text: "Remove calibration"; enabled: page.info.calibrated === true; onClicked: App.clearCalibration(page.channel) }
            }
            Panel {
                title: "Verification"
                Layout.fillWidth: true
                RowLayout {
                    Text { text: "Tolerance ±"; color: Theme.muted }
                    SpinBox { id: tol; from: 1; to: 30; value: 5; textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10) }
                    Text { text: "dB"; color: Theme.muted }
                    Button { text: "Verify now"; enabled: page.info.calibrated === true; onClicked: page.verify = App.verifyCalibration(page.channel, parseFloat(refLevel.editText), 3.0, tol.value / 10) }
                }
                Text {
                    visible: page.verify.measuredSpl !== undefined || page.verify.error !== undefined
                    text: page.verify.error !== undefined ? page.verify.error : (page.verify.pass ? "PASS: " : "FAIL: ") + Theme.num(page.verify.measuredSpl, 2) + " dB SPL, deviation " + Theme.num(page.verify.deviationDb, 2) + " dB"
                    color: page.verify.pass ? Theme.ok : Theme.alarm; font.bold: true
                }
            }
            Text { text: "Software calibration relates dBFS to dB SPL for this measurement chain. It is not a certification: class 1/2 conformance requires certified hardware and a documented calibration chain."; color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
            Item { Layout.fillHeight: true }
        }
        Panel {
            title: "Calibration history"
            Layout.fillWidth: true
            Layout.fillHeight: true
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: { App.channels; return page.channel >= 0 ? App.calibrationHistory(page.channel) : [] }
                delegate: Text {
                    required property var modelData
                    text: modelData.date + "  " + modelData.method + "  offset " + Theme.num(modelData.offsetDb, 2) + " dB" + (modelData.deviation !== undefined ? "  deviation " + Theme.num(modelData.deviation, 2) + " dB" : "") + (modelData.microphone ? "  " + modelData.microphone : "")
                    color: Theme.text; font.family: Theme.mono; font.pixelSize: 11
                }
            }
        }
    }
}
