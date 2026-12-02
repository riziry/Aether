// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window
import AetherBackend
import Aether

Item {
    id: page
    readonly property var spl: App.spl
    readonly property bool anyCalibrated: spl.meters.some(m => m.calibrated === true)
    property int editId: -1
    property var editCfg: ({})
    property real exportLogId: -1
    property string exportFormat: "csv"

    component MeterTile: Rectangle {
        id: tile
        property var m
        property bool compact: false
        radius: 6
        color: Theme.panelAlt
        border.width: 2
        border.color: m.state === "alarm" ? Theme.alarm : m.state === "warning" ? Theme.warn : Theme.border
        implicitWidth: 300
        // grows with the no-input banner and the calibration line
        implicitHeight: (compact ? 150 : 264) + (m.stale === true ? 34 : 0) + (!compact && m.calMethod !== undefined ? 16 : 0)
        ColumnLayout {
            anchors.fill: parent
            anchors.margins: 10
            spacing: 2
            RowLayout {
                Rectangle { width: 10; height: 10; radius: 5; color: tile.m.color }
                Text { text: tile.m.label; color: Theme.text; font.pixelSize: 13; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
                Rectangle { visible: tile.m.logging === true; width: 8; height: 8; radius: 4; color: Theme.alarm }
                ToolButton { visible: !tile.compact; text: "⚙"; onClicked: { page.editId = tile.m.id; page.editCfg = page.spl.config(tile.m.id); cfgDialog.open() } }
            }
            Text { text: tile.m.metric + " · " + tile.m.leqWindow + " s window"; color: Theme.muted; font.pixelSize: 10 }
            RowLayout {
                Text {
                    text: Theme.db(tile.m.metricValue)
                    // Frozen values are grey: they are the last values before the input stopped, not live.
                    color: tile.m.stale ? Theme.muted : tile.m.state === "alarm" ? Theme.alarm : tile.m.state === "warning" ? Theme.warn : Theme.text
                    font.pixelSize: tile.compact ? 40 : 52; font.family: Theme.mono; font.bold: true; font.strikeout: tile.m.stale === true
                }
                Text { text: tile.m.unit || ""; color: Theme.muted; font.pixelSize: 12; Layout.alignment: Qt.AlignBottom; bottomPadding: 10 }
            }
            Rectangle {
                visible: tile.m.stale === true
                Layout.fillWidth: true
                implicitHeight: staleText.implicitHeight + 8
                radius: 3; color: "#4a1414"; border.color: Theme.alarm
                Text {
                    id: staleText
                    anchors.centerIn: parent; width: parent.width - 8; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap
                    text: (tile.m.inputConnected === false ? "NO INPUT — device disconnected" : "NO DATA — no audio arriving")
                          + (tile.m.dataAge !== undefined ? " · last values " + Theme.num(tile.m.dataAge, 0) + " s old" : "")
                    color: "#ffd9d9"; font.pixelSize: 12; font.bold: true
                }
            }
            Text {
                visible: !tile.compact && tile.m.calMethod !== undefined
                text: "cal: " + (tile.m.calMethod || "") + (tile.m.calMethod === "calibrator" ? " " + Theme.num(tile.m.calReference || 94, 1) + " dB" : "") + " · " + (tile.m.calDate || "")
                color: Theme.muted; font.pixelSize: 10
            }
            GridLayout {
                columns: 4
                columnSpacing: 10
                rowSpacing: 0
                Repeater {
                    model: tile.compact ? ["LAF", "LCpk", "LCeq", "LAFmax"] : ["LAF", "LAS", "LCF", "LZF", "LApk", "LCpk", "LZpk", "LAFmax", "LCeq", "LZeq", "CminusA", "LAeqTotal", "L10", "L50", "L90", "LAFmin"]
                    Column {
                        required property var modelData
                        Text { text: modelData === "CminusA" ? "C−A" : modelData === "LAeqTotal" ? "LAeq total" : modelData; color: Theme.muted; font.pixelSize: 9 }
                        Text { text: Theme.db(tile.m[modelData]); color: Theme.text; font.pixelSize: 14; font.family: Theme.mono }
                    }
                }
            }
            Text {
                visible: !tile.compact
                text: tile.m.calibrated ? "OSHA " + Theme.num(tile.m.oshaDose, 2) + " % (TWA " + Theme.db(tile.m.oshaTwa) + ") · NIOSH " + Theme.num(tile.m.nioshDose, 2) + " % (TWA " + Theme.db(tile.m.nioshTwa) + ")" : "Uncalibrated input: levels are dBFS, no dose."
                color: tile.m.calibrated ? Theme.muted : Theme.warn; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true
            }
            Text {
                visible: (tile.m.compensation || 0) !== 0
                text: "includes " + Theme.num(tile.m.compensation, 1) + " dB location compensation " + (tile.m.compensationNote || "")
                color: Theme.warn; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        ColumnLayout {
            Layout.preferredWidth: 300
            Layout.maximumWidth: 300
            Layout.fillWidth: false
            Layout.fillHeight: true
            Panel {
                title: "Meters"
                Layout.fillWidth: true
                RowLayout {
                    ComboBox { id: ch; Layout.fillWidth: true; model: App.channels; textRole: "name"; valueRole: "id" }
                    Button { text: "Add meter"; enabled: ch.currentIndex >= 0; onClicked: page.spl.addMeter(ch.currentValue) }
                }
                RowLayout {
                    Text { text: "Grid columns"; color: Theme.muted }
                    SpinBox { id: cols; from: 1; to: 6; value: 2 }
                    Button { text: "Float"; onClicked: floating.createObject(page) }
                }
                Repeater {
                    model: page.spl.meters
                    RowLayout {
                        required property var modelData
                        Text { text: modelData.label; color: Theme.text; Layout.fillWidth: true; elide: Text.ElideRight }
                        ToolButton { text: "Reset"; onClicked: page.spl.resetMeter(modelData.id) }
                        ToolButton { text: "✕"; onClicked: page.spl.removeMeter(modelData.id) }
                    }
                }
            }
            Panel {
                title: "Logging"
                Layout.fillWidth: true
                TextField { id: logName; Layout.fillWidth: true; placeholderText: "Log name (e.g. Show 12-02)" }
                RowLayout {
                    Button { text: "Start"; enabled: !page.spl.logging; onClicked: win.notify(page.spl.startLogging(logName.text)) }
                    Button { text: "Stop"; enabled: page.spl.logging; onClicked: page.spl.stopLogging() }
                    Text { text: page.spl.logging ? "● logging" : ""; color: Theme.alarm }
                }
                RowLayout {
                    TextField { id: note; Layout.fillWidth: true; placeholderText: "Event note"; enabled: page.spl.logging }
                    Button { text: "Add"; enabled: page.spl.logging && note.text.length > 0; onClicked: { page.spl.addNote(note.text); note.text = "" } }
                }
                Text { visible: page.spl.webUrl !== ""; text: "LAN viewer: " + page.spl.webUrl; color: Theme.accent; font.pixelSize: 10; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true }
            }
            Panel {
                title: "Stored logs"
                Layout.fillWidth: true
                Layout.fillHeight: true
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: page.spl.logs
                    delegate: ColumnLayout {
                        required property var modelData
                        width: ListView.view.width
                        Text { text: modelData.name; color: Theme.text; font.pixelSize: 11; elide: Text.ElideRight; Layout.fillWidth: true }
                        Text { text: modelData.startedLocal + (modelData.stoppedLocal ? " → " + modelData.stoppedLocal : " (open)"); color: Theme.muted; font.pixelSize: 10 }
                        RowLayout {
                            ToolButton { text: "View"; font.bold: true; onClicked: page.spl.viewLog(modelData.id) }
                            ToolButton { text: "Verify"; onClicked: { var r = page.spl.verifyLog(modelData.id); win.notify((r.ok ? "Integrity OK: " : "INTEGRITY FAILED: ") + r.message) } }
                            ToolButton { text: "CSV"; onClicked: { page.exportLogId = modelData.id; page.exportFormat = "csv"; exportDlg.open() } }
                            ToolButton { text: "JSON"; onClicked: { page.exportLogId = modelData.id; page.exportFormat = "json"; exportDlg.open() } }
                            ToolButton { text: "PDF"; onClicked: { page.exportLogId = modelData.id; page.exportFormat = "pdf"; exportDlg.open() } }
                        }
                    }
                }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            ScrollView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: 3
                contentWidth: availableWidth
                GridLayout {
                    width: parent.width
                    columns: cols.value
                    Repeater { model: page.spl.meters; MeterTile { required property var modelData; m: modelData; Layout.fillWidth: true } }
                }
                Text { visible: page.spl.meters.length === 0; text: "Add a meter for an input channel. Calibrate the input on the Calibration page to read dB SPL."; color: Theme.muted; padding: 20 }
            }
            // Stored-log viewer: summary, coverage, integrity and events of the log shown in the interval chart.
            Rectangle {
                id: logView
                readonly property var v: page.spl.viewedLog
                visible: v.name !== undefined
                Layout.fillWidth: true
                implicitHeight: logCol.implicitHeight + 16
                radius: 4; color: Theme.panelAlt; border.color: Theme.accent
                ColumnLayout {
                    id: logCol
                    anchors.left: parent.left; anchors.right: parent.right; anchors.top: parent.top; anchors.margins: 8
                    spacing: 2
                    RowLayout {
                        Layout.fillWidth: true
                        Text { text: "Stored log: " + (logView.v.name || "") + "  (" + (logView.v.started || "") + " → " + (logView.v.stopped || "") + ")"; color: Theme.text; font.pixelSize: 13; font.bold: true; Layout.fillWidth: true; elide: Text.ElideRight }
                        Button { text: "Back to live"; onClicked: page.spl.viewLog(-1) }
                    }
                    Text { text: logView.v.summary || ""; color: Theme.text; font.pixelSize: 12 }
                    Text { text: "Coverage: " + (logView.v.coverage || "") + " · " + (logView.v.integrity || ""); color: logView.v.integrityOk === false || (logView.v.coverage || "").indexOf("outage") >= 0 ? Theme.warn : Theme.muted; font.pixelSize: 11 }
                    Repeater {
                        model: (logView.v.events || []).slice(0, 8)
                        Text { required property var modelData; text: modelData.time + "  " + modelData.type + (modelData.text ? ": " + modelData.text : ""); color: modelData.type === "alarm" || modelData.type === "input-lost" ? Theme.alarm : Theme.muted; font.pixelSize: 10; font.family: Theme.mono; elide: Text.ElideRight; Layout.fillWidth: true }
                    }
                    Text { visible: (logView.v.events || []).length > 8; text: "… " + ((logView.v.events || []).length - 8) + " more events in the CSV/PDF export"; color: Theme.muted; font.pixelSize: 10 }
                }
            }
            RowLayout {
                Layout.fillWidth: true
                Layout.fillHeight: true
                Layout.preferredHeight: 2
                Plot { Layout.fillWidth: true; Layout.fillHeight: true; title: "LAF, last 10 minutes"; view.source: page.spl; view.kind: PlotView.SplHistory; view.logX: false; view.xMin: -10; view.xMax: 0; view.yMin: page.anyCalibrated ? 30 : -100; view.yMax: page.anyCalibrated ? 120 : 0; view.xUnit: "min"; view.yUnit: page.anyCalibrated ? "dB SPL" : "dBFS" }
                Plot {
                    readonly property bool stored: logView.visible
                    readonly property bool storedCal: stored && logView.v.unit === "dB SPL"
                    Layout.fillWidth: true; Layout.fillHeight: true
                    title: stored ? "Stored log: LAeq (blue) and LAFmax (orange) per interval" : "LAeq per log interval"
                    view.source: page.spl; view.kind: PlotView.Histogram; view.logX: false
                    view.xMin: 0; view.xMax: stored ? Math.max(1, logView.v.durationMinutes) : 60
                    view.yMin: (stored ? storedCal : page.anyCalibrated) ? 30 : -100
                    view.yMax: (stored ? storedCal : page.anyCalibrated) ? 130 : 0
                    view.xUnit: "min"; view.yUnit: (stored ? storedCal : page.anyCalibrated) ? "dB SPL" : "dBFS"
                }
            }
        }
    }

    Component {
        id: floating
        Window {
            width: 640; height: 380; visible: true; color: Theme.bg; title: "AETHER — SPL meters"
            flags: Qt.Window | Qt.WindowStaysOnTopHint
            GridLayout {
                anchors.fill: parent; anchors.margins: 8; columns: Math.max(1, Math.floor(width / 300))
                Repeater { model: page.spl.meters; MeterTile { required property var modelData; m: modelData; compact: true; Layout.fillWidth: true } }
            }
            onClosing: destroy()
        }
    }

    Dialog {
        id: cfgDialog
        modal: true
        anchors.centerIn: parent
        title: "Meter settings"
        standardButtons: Dialog.Ok | Dialog.Cancel
        GridLayout {
            columns: 2
            Text { text: "Label"; color: Theme.muted }
            TextField { id: fLabel; text: page.editCfg.label || "" }
            Text { text: "Leq window (s)"; color: Theme.muted }
            ComboBox { id: fWin; model: [1, 10, 60, 300, 600, 900, 1800, 3600, 28800, 86400]; currentIndex: Math.max(0, model.indexOf(page.editCfg.leqWindowSeconds)); displayText: currentValue >= 3600 ? (currentValue / 3600) + " h" : currentValue >= 60 ? (currentValue / 60) + " min" : currentValue + " s" }
            Text { text: "Threshold metric"; color: Theme.muted }
            ComboBox { id: fMetric; model: ["LAeq", "LAF", "LAS", "LCeq", "LCpeak", "LZeq"]; currentIndex: Math.max(0, model.indexOf(page.editCfg.metric)) }
            Text { text: "Warning ≥"; color: Theme.muted }
            SpinBox { id: fWarn; from: 0; to: 160; value: page.editCfg.warning || 95; editable: true }
            Text { text: "Alarm ≥"; color: Theme.muted }
            SpinBox { id: fAlarm; from: 0; to: 160; value: page.editCfg.alarm || 100; editable: true }
            Text { text: "Log interval (s)"; color: Theme.muted }
            ComboBox { id: fLog; model: [1, 5, 10, 60, 300, 900]; currentIndex: Math.max(0, model.indexOf(page.editCfg.logIntervalSeconds)) }
            Text { text: "Octave bands"; color: Theme.muted }
            CheckBox { id: fOct; checked: page.editCfg.octaveBands !== false }
            Text { text: "Location compensation (dB)"; color: Theme.muted }
            SpinBox { id: fComp; from: -400; to: 400; editable: true; value: Math.round((page.editCfg.compensationDb || 0) * 10); textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10) }
            Text { text: "Compensation note"; color: Theme.muted }
            TextField { id: fNote; text: page.editCfg.compensationNote || ""; placeholderText: "e.g. FOH → front row" }
        }
        onAccepted: page.spl.configure(page.editId, { label: fLabel.text, leqWindowSeconds: fWin.currentValue, metric: fMetric.currentText, warning: fWarn.value, alarm: fAlarm.value,
                                                      logIntervalSeconds: fLog.currentValue, octaveBands: fOct.checked, compensationDb: fComp.value / 10, compensationNote: fNote.text })
    }
    FileDialog {
        id: exportDlg
        fileMode: FileDialog.SaveFile
        nameFilters: page.exportFormat === "pdf" ? ["PDF (*.pdf)"] : page.exportFormat === "json" ? ["JSON (*.json)"] : ["CSV (*.csv)"]
        onAccepted: win.notify(page.spl.exportLog(page.exportLogId, page.exportFormat, selectedFile))
    }
}
