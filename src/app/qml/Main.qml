// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import QtQuick.Layouts
import QtQuick.Window
import AetherBackend
import Aether

ApplicationWindow {
    id: win
    width: 1600
    height: 980
    minimumWidth: 1100
    minimumHeight: 700
    visible: false  // shown by main.cpp once fitted to the screen (never in screenshot mode)
    color: Theme.bg
    title: "AETHER — " + App.sessionName

    property string currentPage: "rta"
    readonly property var pages: [
        { key: "rta", label: "RTA", group: "Measure", file: "RtaPage.qml", props: {} },
        { key: "spectrograph", label: "Spectrograph", group: "Measure", file: "RtaPage.qml", props: { spectrographMode: true } },
        { key: "tf", label: "Transfer Function", group: "Measure", file: "TransferPage.qml", props: {} },
        { key: "ir", label: "Impulse Response", group: "Measure", file: "ImpulsePage.qml", props: {} },
        { key: "spl", label: "SPL Meters & Logs", group: "Measure", file: "SplPage.qml", props: {} },
        { key: "gen", label: "Signal Generator", group: "Setup", file: "GeneratorPage.qml", props: {} },
        { key: "devices", label: "Audio Devices", group: "Setup", file: "DevicesPage.qml", props: {} },
        { key: "cal", label: "Calibration", group: "Setup", file: "CalibrationPage.qml", props: {} },
        { key: "data", label: "Traces, Targets & Library", group: "Data", file: "DataPage.qml", props: {} },
        { key: "remote", label: "Remote & API", group: "Data", file: "RemotePage.qml", props: {} },
        { key: "settings", label: "Settings", group: "Data", file: "SettingsPage.qml", props: {} }
    ]
    function pageIndex(key) { for (var i = 0; i < pages.length; ++i) if (pages[i].key === key) return i; return 0 }
    function notify(msg) { if (msg && msg.length) { toast.text = msg; toast.open() } }

    Shortcut { sequences: ["Ctrl+Shift+M", "Pause", "F12"]; context: Qt.ApplicationShortcut; onActivated: App.emergencyStop() }
    Shortcut { sequence: StandardKey.Save; onActivated: App.sessionPath === "" ? saveAsDialog.open() : win.notify(App.saveSession()) }

    // Measurement shortcuts (not triggered while typing in a text field). F1 lists them.
    function measureController() { return currentPage === "tf" ? App.tf : (currentPage === "rta" || currentPage === "spectrograph") ? App.rta : null }
    Shortcut {
        sequence: "Space"; enabled: win.measureController() !== null
        onActivated: { const c = win.measureController(); const e = c.capture(c.selected); win.notify(e.length ? e : "Captured") }
    }
    Shortcut {
        sequence: "Shift+Space"; enabled: win.measureController() !== null
        onActivated: { const e = win.measureController().captureAll(); win.notify(e.length ? e : "Captured all engines") }
    }
    Shortcut { sequence: "R"; enabled: win.measureController() !== null; onActivated: { const c = win.measureController(); c.resetAverages(c.selected); win.notify("Averages reset") } }
    Shortcut { sequence: "F"; enabled: win.currentPage === "tf" && App.tf.selected >= 0; onActivated: { App.tf.findDelay(App.tf.selected); win.notify("Finding delay…") } }
    Shortcut {
        sequence: "T"; enabled: win.currentPage === "tf" && App.tf.selected >= 0
        onActivated: { const on = App.tf.status.tracking !== true; App.tf.setTracking(App.tf.selected, on); win.notify(on ? "Delay tracking on" : "Delay tracking off") }
    }
    Repeater {
        model: ["rta", "spectrograph", "tf", "ir", "spl", "gen", "devices", "cal", "data", "settings"]
        Item {
            required property string modelData
            required property int index
            Shortcut { sequence: "Alt+" + ((index + 1) % 10); onActivated: win.currentPage = modelData }
        }
    }
    Shortcut { sequence: "F1"; onActivated: keysPopup.open() }

    header: ToolBar {
        background: Rectangle { color: "#101317"; Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: 1; color: Theme.border } }
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 12
            anchors.rightMargin: 8
            spacing: 10
            Image { source: "qrc:/logo/aether-64.png"; sourceSize: Qt.size(26, 26); Layout.preferredWidth: 26; Layout.preferredHeight: 26; smooth: true; mipmap: true }
            Text { text: "AETHER"; color: Theme.accent; font.pixelSize: 17; font.bold: true; font.letterSpacing: 3 }
            Text { text: App.sessionName + (App.sessionPath !== "" ? "" : "  (not saved)"); color: Theme.text; font.pixelSize: 13; Layout.maximumWidth: 260; elide: Text.ElideRight }
            ToolButton { text: "New"; onClicked: App.newSession() }
            ToolButton { text: "Open…"; onClicked: openDialog.open() }
            ToolButton { text: "Save"; onClicked: App.sessionPath === "" ? saveAsDialog.open() : win.notify(App.saveSession()) }
            ToolButton { text: "Save As…"; onClicked: saveAsDialog.open() }
            ToolButton {
                text: "Guide"; onClicked: win.notify(App.openGuide())
                ToolTip.text: "User guide and tutorials, English and Indonesian (opens in your browser)"; ToolTip.visible: hovered
            }
            Item { Layout.fillWidth: true }
            Repeater {
                model: [
                    { k: "Rate", v: App.sampleRate > 0 ? (App.sampleRate / 1000).toFixed(1) + " kHz" : "—" },
                    { k: "DSP", v: App.status.analysisLoad !== undefined ? (App.status.analysisLoad * 100).toFixed(0) + " %" : "—" },
                    { k: "In/Out", v: (App.status.inputs || 0) + "/" + (App.status.outputs || 0) },
                    { k: "Dropouts", v: ((App.status.glitches || 0) + (App.status.xruns || 0)).toString() }
                ]
                delegate: Column {
                    required property var modelData
                    Text { text: modelData.k; color: Theme.muted; font.pixelSize: 9 }
                    Text { text: modelData.v; color: Theme.text; font.pixelSize: 12; font.family: Theme.mono }
                }
            }
            Rectangle {
                Layout.preferredWidth: genLabel.implicitWidth + 20
                Layout.preferredHeight: 30
                radius: 4
                color: App.gen.status.enabled ? "#3d2a00" : "#1b1f24"
                border.color: App.gen.status.enabled ? Theme.warn : Theme.border
                Text {
                    id: genLabel
                    anchors.centerIn: parent
                    text: App.gen.status.enabled ? "GENERATOR ON  " + Theme.db(App.gen.status.level) + " dBFS → " + (App.gen.status.deviceName || "") : "Generator off"
                    color: App.gen.status.enabled ? Theme.warn : Theme.muted
                    font.pixelSize: 11; font.bold: App.gen.status.enabled
                }
                MouseArea { anchors.fill: parent; onClicked: win.currentPage = "gen" }
            }
            Button {
                id: stopButton
                text: App.emergencyStopped ? "OUTPUTS MUTED" : "EMERGENCY STOP"
                font.bold: true
                Layout.preferredHeight: 34
                ToolTip.visible: hovered
                ToolTip.text: "Mute every output and disable all generators (Ctrl+Shift+M, Pause, F12)"
                background: Rectangle { radius: 4; color: stopButton.down ? "#b71c1c" : "#d32f2f"; border.color: "#ff8a80" }
                contentItem: Text { text: stopButton.text; color: "white"; font: stopButton.font; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
                onClicked: App.emergencyStop()
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0
        Rectangle {
            Layout.fillHeight: true
            Layout.preferredWidth: 200
            color: "#121519"
            ListView {
                id: nav
                anchors.fill: parent
                anchors.topMargin: 8
                model: win.pages
                section.property: "group"
                section.delegate: Text { required property string section; text: section.toUpperCase(); color: Theme.muted; font.pixelSize: 10; font.bold: true; leftPadding: 14; topPadding: 12; bottomPadding: 4 }
                delegate: ItemDelegate {
                    required property var modelData
                    width: nav.width
                    height: 34
                    highlighted: win.currentPage === modelData.key
                    contentItem: RowLayout {
                        Text { text: modelData.label; color: highlighted ? Theme.accent : Theme.text; font.pixelSize: 13; Layout.fillWidth: true }
                        ToolButton {
                            text: "⧉"; font.pixelSize: 12; implicitWidth: 24; implicitHeight: 24
                            ToolTip.visible: hovered; ToolTip.text: "Open in a new window"
                            onClicked: popout.createObject(win, { pageKey: modelData.key })
                        }
                    }
                    onClicked: win.currentPage = modelData.key
                }
            }
        }
        StackLayout {
            Layout.fillWidth: true
            Layout.fillHeight: true
            currentIndex: win.pageIndex(win.currentPage)
            Repeater {
                model: win.pages
                Loader {
                    required property var modelData
                    required property int index
                    active: StackLayout.isCurrentItem || item !== null
                    asynchronous: false
                    Component.onCompleted: setSource(modelData.file, modelData.props)
                }
            }
        }
    }

    footer: Rectangle {
        height: 24
        color: "#101317"
        RowLayout {
            anchors.fill: parent
            anchors.leftMargin: 10
            anchors.rightMargin: 10
            Text {
                Layout.fillWidth: true
                elide: Text.ElideRight
                color: Theme.muted
                font.pixelSize: 11
                text: App.events.length > 0 ? App.events[0].time + "  " + App.events[0].kind + ": " + App.events[0].text : "Ready. Open audio devices on the Audio Devices page."
            }
            Text { text: "F1: keys"; color: Theme.muted; font.pixelSize: 11 }
            Text { text: "FFT: " + App.fftBackend + "   AETHER " + App.version(); color: Theme.muted; font.pixelSize: 11 }
        }
    }

    Component {
        id: popout
        Window {
            property string pageKey: "rta"
            width: 1100; height: 720; visible: true; color: Theme.bg
            title: "AETHER — " + win.pages[win.pageIndex(pageKey)].label
            Loader { anchors.fill: parent; Component.onCompleted: setSource(win.pages[win.pageIndex(pageKey)].file, win.pages[win.pageIndex(pageKey)].props) }
            onClosing: destroy()
        }
    }

    FolderDialog { id: openDialog; title: "Open session folder (*.aether)"; onAccepted: win.notify(App.openSession(selectedFolder)) }
    FileDialog {
        id: saveAsDialog
        title: "Save session as"
        fileMode: FileDialog.SaveFile
        nameFilters: ["AETHER session (*.aether)"]
        onAccepted: win.notify(App.saveSessionAs(selectedFile))
    }

    Dialog {
        id: recoveryDialog
        visible: App.recoveryAvailable
        modal: true
        anchors.centerIn: parent
        title: "Recover previous session?"
        standardButtons: Dialog.Yes | Dialog.No
        Label { text: "AETHER did not shut down cleanly last time.\nRestore the automatically saved session?\n(Generators are always restored switched off.)" }
        onAccepted: win.notify(App.recover())
        onRejected: App.discardRecovery()
    }

    Popup {
        id: keysPopup
        anchors.centerIn: parent
        modal: true
        padding: 18
        background: Rectangle { color: "#1b1f24"; radius: 6; border.color: Theme.border }
        GridLayout {
            columns: 2
            columnSpacing: 24
            rowSpacing: 6
            Repeater {
                model: [
                    ["Space", "Capture the selected engine (RTA, spectrograph, transfer function)"],
                    ["Shift+Space", "Capture all engines on the page"],
                    ["R", "Reset averages of the selected engine"],
                    ["F", "Find delay (transfer function)"],
                    ["T", "Delay tracking on/off (transfer function)"],
                    ["Alt+1 … Alt+0", "RTA, Spectrograph, Transfer function, Impulse response, SPL, Generator, Devices, Calibration, Data, Settings"],
                    ["Ctrl+S", "Save the session"],
                    ["Ctrl+Shift+M, Pause, F12", "EMERGENCY STOP: mute every output"],
                    ["F1", "This list (the full guide: button below, or Guide in the toolbar)"]
                ]
                delegate: Item {
                    required property var modelData
                    Layout.columnSpan: 2
                    implicitWidth: row.implicitWidth; implicitHeight: row.implicitHeight
                    RowLayout {
                        id: row
                        Text { text: modelData[0]; color: Theme.accent; font.family: Theme.mono; font.pixelSize: 14; Layout.preferredWidth: 230 }
                        Text { text: modelData[1]; color: Theme.text; font.pixelSize: 14 }
                    }
                }
            }
            Button {
                Layout.columnSpan: 2; Layout.topMargin: 8
                text: "Open the guide and tutorials (English / Indonesia)"
                onClicked: { keysPopup.close(); win.notify(App.openGuide()) }
            }
        }
    }

    Popup {
        id: toast
        property alias text: toastText.text
        x: (win.width - width) / 2
        y: win.height - height - 60
        padding: 12
        background: Rectangle { color: "#2b3038"; radius: 4; border.color: Theme.warn }
        Text { id: toastText; color: Theme.text; font.pixelSize: 12; wrapMode: Text.Wrap; width: Math.min(implicitWidth, 700) }
        Timer { running: toast.visible; interval: 6000; onTriggered: toast.close() }
    }
}
