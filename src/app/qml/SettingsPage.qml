// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    RowLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10
        ColumnLayout {
            Layout.preferredWidth: 460
            Layout.maximumWidth: 460
            Layout.fillWidth: false
            Layout.fillHeight: true
            Panel {
                title: "Processing"
                Layout.fillWidth: true
                RowLayout {
                    Text { text: "FFT backend"; color: Theme.muted }
                    ComboBox { model: App.fftBackends(); currentIndex: model.indexOf(App.fftBackend); onActivated: App.setFftBackend(currentText) }
                }
                Text { text: "kissfft: KissFFT (BSD-3-Clause), double precision. native: built-in radix-2 reference implementation."; color: Theme.muted; font.pixelSize: 10; wrapMode: Text.Wrap; Layout.fillWidth: true }
                RowLayout {
                    Text { text: "Air temperature °C"; color: Theme.muted }
                    SpinBox { id: temp; from: -20; to: 50; value: 20; onValueModified: App.speedOfSound = 331.3 * Math.sqrt(1 + value / 273.15) }
                    Text { text: "c = " + App.speedOfSound.toFixed(1) + " m/s"; color: Theme.text }
                }
            }
            Panel {
                id: autoPanel
                title: "Automation and timers"
                Layout.fillWidth: true
                readonly property var a: App.automation
                RowLayout {
                    Text { text: "Capture every"; color: Theme.muted }
                    SpinBox { id: capInt; from: 2; to: 86400; value: 60; editable: true }
                    Text { text: "s ×"; color: Theme.muted }
                    SpinBox { id: capCount; from: 0; to: 10000; value: 10; editable: true; ToolTip.text: "0 = until stopped"; ToolTip.visible: hovered }
                }
                RowLayout {
                    CheckBox { id: capRta; text: "RTA"; checked: true }
                    CheckBox { id: capTf; text: "Transfer function"; checked: true }
                    Button { text: autoPanel.a.captureActive ? "Stop" : "Start"; onClicked: autoPanel.a.captureActive ? App.stopAutoCapture() : win.notify(App.startAutoCapture(capInt.value, capCount.value, capRta.checked, capTf.checked)) }
                }
                Text {
                    text: autoPanel.a.captureActive ? "capturing: " + autoPanel.a.captureDone + " done, next in " + Math.round(autoPanel.a.captureNextIn) + " s" + (autoPanel.a.captureRemaining > 0 ? ", " + autoPanel.a.captureRemaining + " left" : "") : (autoPanel.a.captureDone > 0 ? autoPanel.a.captureDone + " automatic captures taken" : "auto-capture off")
                    color: autoPanel.a.captureActive ? Theme.ok : Theme.muted; font.pixelSize: 11
                }
                RowLayout {
                    Text { text: "SPL log starts in"; color: Theme.muted }
                    SpinBox { id: splStart; from: 0; to: 10080; value: 0; editable: true }
                    Text { text: "min, runs"; color: Theme.muted }
                    SpinBox { id: splDur; from: 0; to: 10080; value: 60; editable: true; ToolTip.text: "0 = until cancelled"; ToolTip.visible: hovered }
                    Text { text: "min"; color: Theme.muted }
                }
                RowLayout {
                    TextField { id: splName; Layout.fillWidth: true; placeholderText: "Log name" }
                    Button { text: autoPanel.a.splActive ? "Cancel" : "Schedule"; onClicked: autoPanel.a.splActive ? App.cancelSplSchedule() : win.notify(App.scheduleSplLog(splName.text, splStart.value, splDur.value)) }
                }
                Text {
                    text: !autoPanel.a.splActive ? "no SPL schedule" : autoPanel.a.splStarted ? "logging" + (autoPanel.a.splEndsIn >= 0 ? ", stops in " + Math.round(autoPanel.a.splEndsIn / 60) + " min" : "") : "starts in " + Math.round(autoPanel.a.splStartsIn) + " s"
                    color: autoPanel.a.splActive ? Theme.ok : Theme.muted; font.pixelSize: 11
                }
            }
            Panel {
                title: "Session"
                Layout.fillWidth: true
                RowLayout {
                    Text { text: "Name"; color: Theme.muted }
                    TextField { Layout.fillWidth: true; text: App.sessionName; onEditingFinished: App.setSessionName(text) }
                }
                Text { text: App.sessionPath === "" ? "Not saved yet." : "Folder: " + App.sessionPath; color: Theme.muted; wrapMode: Text.WrapAnywhere; Layout.fillWidth: true; font.pixelSize: 11 }
                CheckBox {
                    text: "Restore the last workspace on start"
                    checked: App.restoreOnStart
                    onToggled: App.restoreOnStart = checked
                    ToolTip.text: "Devices, engines, captured traces and calibrations come back when AETHER starts. Generators always start off."
                    ToolTip.visible: hovered
                }
                Text {
                    text: "The workspace is copied every minute and on exit (the last five copies are kept in the recovery folder). After a crash you are asked before it is restored."
                    color: Theme.muted; font.pixelSize: 11; wrapMode: Text.Wrap; Layout.fillWidth: true
                }
            }
            Panel {
                title: "About"
                Layout.fillWidth: true
                Text {
                    text: "AETHER " + App.version() + " — open-source acoustic measurement and analysis platform.\nLicensed under GPL-3.0-or-later. Third-party components and their licences are listed in THIRD_PARTY_LICENSES.md.\nMeasurement calculations follow published standards as technical references; AETHER is not a certified instrument."
                    color: Theme.text; wrapMode: Text.Wrap; Layout.fillWidth: true; font.pixelSize: 11
                }
            }
            Item { Layout.fillHeight: true }
        }
        Panel {
            title: "Event log"
            Layout.fillWidth: true
            Layout.fillHeight: true
            RowLayout { Item { Layout.fillWidth: true } Button { text: "Clear"; onClicked: App.clearEvents() } }
            ListView {
                Layout.fillWidth: true
                Layout.fillHeight: true
                clip: true
                model: App.events
                delegate: Text { required property var modelData; text: modelData.time + "  " + modelData.kind + ": " + modelData.text; color: modelData.kind.indexOf("EMERGENCY") >= 0 ? Theme.alarm : Theme.text; font.family: Theme.mono; font.pixelSize: 11; width: ListView.view.width; wrapMode: Text.Wrap }
            }
        }
    }
}
