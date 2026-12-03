// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    id: page
    readonly property var tr: App.traces
    property var selected: ({})
    property string current: ""
    property string currentTarget: ""
    property string eqText: ""
    property var library: App.librarySearch("", "")
    function selectedIds() { var r = []; for (var k in selected) if (selected[k]) r.push(k); return r }

    RowLayout {
        anchors.fill: parent
        anchors.margins: 8
        spacing: 8

        Panel {
            title: "Traces"
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 3
            RowLayout {
                Button { text: "Import…"; onClicked: importDlg.open() }
                Button { text: "Export…"; enabled: page.current !== ""; onClicked: exportDlg.open() }
                Button { text: "Duplicate"; enabled: page.current !== ""; onClicked: page.tr.duplicate(page.current) }
                Button { text: "Delete"; enabled: page.current !== ""; onClicked: { page.tr.remove(page.current); page.current = "" } }
                Button { text: "↑"; enabled: page.current !== ""; onClicked: page.tr.move(page.current, -1) }
                Button { text: "↓"; enabled: page.current !== ""; onClicked: page.tr.move(page.current, 1) }
            }
            RowLayout {
                ComboBox { id: avgType; model: ["Power", "Linear", "Polar", "Complex", "Coherence-weighted"] }
                TextField { id: avgName; placeholderText: "Average name"; Layout.fillWidth: true }
                Button { text: "Average selected (" + page.selectedIds().length + ")"; enabled: page.selectedIds().length >= 2; onClicked: win.notify(page.tr.average(page.selectedIds(), avgType.currentText, avgName.text)) }
            }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: page.tr.traces
                section.property: "folder"
                section.delegate: Text { required property string section; text: section === "" ? "" : "▸ " + section; color: Theme.muted; font.bold: true; visible: section !== ""; height: visible ? implicitHeight + 4 : 0 }
                delegate: Rectangle {
                    required property var modelData
                    width: ListView.view.width
                    height: 34
                    color: page.current === modelData.id ? "#1f3340" : "transparent"
                    RowLayout {
                        anchors.fill: parent
                        CheckBox { checked: page.selected[modelData.id] === true; onToggled: { var s = page.selected; s[modelData.id] = checked; page.selected = s } }
                        CheckBox { text: "show"; checked: modelData.visible; onToggled: page.tr.setVisible(modelData.id, checked) }
                        Rectangle { width: 14; height: 14; radius: 3; color: modelData.color; MouseArea { anchors.fill: parent; onClicked: { page.current = modelData.id; colorDlg.selectedColor = modelData.color; colorDlg.open() } } }
                        TextField { text: modelData.name; Layout.fillWidth: true; onEditingFinished: page.tr.rename(modelData.id, text); onActiveFocusChanged: if (activeFocus) page.current = modelData.id }
                        Text { text: modelData.kind; color: Theme.muted; font.pixelSize: 10; Layout.preferredWidth: 60 }
                        Text { text: modelData.created; color: Theme.muted; font.pixelSize: 10 }
                    }
                    MouseArea { anchors.fill: parent; z: -1; onClicked: page.current = modelData.id }
                }
            }
            Panel {
                id: infoPanel
                title: "Trace information"
                Layout.fillWidth: true
                visible: page.current !== ""
                readonly property var inf: page.current !== "" ? page.tr.info(page.current) : ({})
                Text {
                    text: infoPanel.inf.name ? infoPanel.inf.kind + " · " + infoPanel.inf.created + "\nsource: " + infoPanel.inf.source + "\nchannels: " + infoPanel.inf.channels + "\nsample rate " + infoPanel.inf.sampleRate + " Hz · FFT " + infoPanel.inf.fftSize + " · delay " + Theme.num(infoPanel.inf.delayMs, 3) + " ms · " + (infoPanel.inf.calibrated ? "dB SPL" : "relative/dBFS") : ""
                    color: Theme.text; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
                RowLayout {
                    TextField { id: folder; placeholderText: "Folder"; Layout.fillWidth: true }
                    Button { text: "Move to folder"; onClicked: page.tr.setFolder(page.current, folder.text) }
                }
                TextField { placeholderText: "Notes"; Layout.fillWidth: true; text: infoPanel.inf.notes || ""; onEditingFinished: page.tr.setNotes(page.current, text) }
            }
        }

        ColumnLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.preferredWidth: 2
            Panel {
                title: "Target curves"
                Layout.fillWidth: true
                Layout.fillHeight: true
                RowLayout {
                    Button { text: "Import…"; onClicked: importTargetDlg.open() }
                    Button { text: "Export…"; enabled: page.currentTarget !== ""; onClicked: exportTargetDlg.open() }
                    Button { text: "From trace"; enabled: page.current !== ""; onClicked: win.notify(page.tr.targetFromTrace(page.current, "")) }
                    Button { text: "Delete"; enabled: page.currentTarget !== ""; onClicked: page.tr.removeTarget(page.currentTarget) }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: page.tr.targets
                    delegate: ColumnLayout {
                        required property var modelData
                        width: ListView.view.width
                        RowLayout {
                            CheckBox { checked: modelData.visible; onToggled: page.tr.setTargetVisible(modelData.id, checked) }
                            Text {
                                text: modelData.name; Layout.fillWidth: true; elide: Text.ElideRight
                                color: page.currentTarget === modelData.id ? Theme.accent : Theme.text
                                MouseArea { anchors.fill: parent; onClicked: page.currentTarget = modelData.id }
                            }
                            Text { text: "offset"; color: Theme.muted; font.pixelSize: 10 }
                            SpinBox { from: -1500; to: 1500; value: Math.round(modelData.offset * 10); editable: true; implicitWidth: 100; textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10); onValueModified: page.tr.setTargetOffset(modelData.id, value / 10) }
                            Text { text: "±"; color: Theme.muted }
                            SpinBox { from: 0; to: 120; value: Math.round(modelData.up * 10); editable: true; implicitWidth: 90; textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10); onValueModified: page.tr.setTargetTolerance(modelData.id, value / 10, value / 10) }
                        }
                        Text { text: modelData.notes; color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true; visible: text !== "" }
                    }
                }
                RowLayout {
                    Button { text: "Align to trace"; enabled: page.current !== "" && page.currentTarget !== ""; onClicked: page.tr.fitTarget(page.currentTarget, page.current) }
                    Button { text: "Check tolerance"; enabled: page.current !== "" && page.currentTarget !== ""; onClicked: win.notify(page.tr.compliance(page.currentTarget, page.current)) }
                }
                RowLayout {
                    Button {
                        text: "Suggest EQ"; enabled: page.current !== "" && page.currentTarget !== ""
                        onClicked: page.eqText = page.tr.suggestEq(page.current, page.currentTarget, eqBands.value, eqBoost.value / 10).text
                        ToolTip.text: "Parametric bands that bring the selected TF trace towards the selected target. Cuts first; boosts only\nbroad dips, small. Narrow dips are left alone: they are cancellations that EQ cannot fill."
                        ToolTip.visible: hovered
                    }
                    Text { text: "bands"; color: Theme.muted }
                    SpinBox { id: eqBands; from: 1; to: 16; value: 6; editable: true; implicitWidth: 86 }
                    Text { text: "max boost"; color: Theme.muted }
                    SpinBox {
                        id: eqBoost; from: 0; to: 60; value: 30; editable: true; implicitWidth: 96
                        textFromValue: v => (v / 10).toFixed(1); valueFromText: t => Math.round(parseFloat(t) * 10)
                    }
                    Text { text: "dB"; color: Theme.muted }
                }
                TextEdit {
                    visible: page.eqText !== ""
                    text: page.eqText; readOnly: true; selectByMouse: true
                    color: Theme.text; font.family: Theme.mono; font.pixelSize: 11; wrapMode: TextEdit.Wrap; Layout.fillWidth: true
                }
            }
            Panel {
                title: "Data library"
                Layout.fillWidth: true
                Layout.fillHeight: true
                RowLayout {
                    TextField { id: search; placeholderText: "Search sessions and traces"; Layout.fillWidth: true; onAccepted: page.library = App.librarySearch(text, kind.currentIndex > 0 ? kind.currentText : "") }
                    ComboBox { id: kind; model: ["all", "session", "Spectrum", "Transfer", "Impulse"]; onActivated: page.library = App.librarySearch(search.text, currentIndex > 0 ? currentText : "") }
                }
                ListView {
                    Layout.fillWidth: true
                    Layout.fillHeight: true
                    clip: true
                    model: page.library
                    delegate: RowLayout {
                        required property var modelData
                        width: ListView.view.width
                        Text { text: modelData.kind; color: Theme.muted; font.pixelSize: 10; Layout.preferredWidth: 60 }
                        Text { text: modelData.name; color: Theme.text; Layout.fillWidth: true; elide: Text.ElideRight }
                        Text { text: modelData.modified; color: Theme.muted; font.pixelSize: 10 }
                        ToolButton { visible: modelData.kind === "session"; text: "Open"; onClicked: win.notify(App.openSession("file:///" + modelData.path)) }
                    }
                }
            }
        }
    }
    FileDialog { id: importDlg; nameFilters: ["Trace text (*.csv *.txt)"]; onAccepted: win.notify(page.tr.importText(selectedFile)) }
    FileDialog { id: exportDlg; fileMode: FileDialog.SaveFile; nameFilters: ["CSV (*.csv)", "Text (*.txt)"]; onAccepted: win.notify(page.tr.exportText(page.current, selectedFile)) }
    FileDialog { id: importTargetDlg; nameFilters: ["Target curve (*.csv *.txt)"]; onAccepted: win.notify(page.tr.importTarget(selectedFile)) }
    FileDialog { id: exportTargetDlg; fileMode: FileDialog.SaveFile; nameFilters: ["CSV (*.csv)"]; onAccepted: win.notify(page.tr.exportTarget(page.currentTarget, selectedFile)) }
    ColorDialog { id: colorDlg; onAccepted: page.tr.setColor(page.current, selectedColor.toString()) }
}
