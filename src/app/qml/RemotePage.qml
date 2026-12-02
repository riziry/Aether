// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Layouts
import AetherBackend
import Aether

Item {
    readonly property var remote: App.remote
    ColumnLayout {
        anchors.fill: parent
        anchors.margins: 12
        spacing: 10
        Panel {
            title: "Remote monitoring server"
            Layout.fillWidth: true
            RowLayout {
                Text { text: "Port"; color: Theme.muted }
                SpinBox { id: port; from: 1024; to: 65535; value: remote.port; editable: true }
                CheckBox { id: lan; text: "allow other devices on the LAN"; checked: remote.lanAccess }
                CheckBox { id: tok; text: "require access token"; checked: true }
                Button { text: remote.running ? "Restart" : "Start"; onClicked: win.notify(remote.start(port.value, lan.checked, tok.checked)) }
                Button { text: "Stop"; enabled: remote.running; onClicked: remote.stop() }
            }
            Text { text: remote.running ? "Running · " + remote.clients + " live client(s)" : "Stopped"; color: remote.running ? Theme.ok : Theme.muted }
            Repeater { model: remote.urls; TextField { required property var modelData; text: modelData; readOnly: true; selectByMouse: true; Layout.fillWidth: true } }
            Text {
                text: "Without LAN access the server only accepts connections from this computer. The web viewer is read-only; remote clients can trigger the emergency stop but can never start or raise the generator."
                color: Theme.muted; wrapMode: Text.Wrap; Layout.fillWidth: true; font.pixelSize: 11
            }
        }
        Panel {
            title: "API"
            Layout.fillWidth: true
            Text {
                font.family: Theme.mono; font.pixelSize: 11; color: Theme.text
                text: "GET  /                       web viewer (SPL meters)\n" +
                      "GET  /api/v1/status          session, meters, generator, engines, streams\n" +
                      "GET  /api/v1/spl             SPL meter readings\n" +
                      "GET  /api/v1/channels        input channels and calibration status\n" +
                      "GET  /api/v1/logs            stored SPL logs\n" +
                      "GET  /api/v1/logs/{id}       records and integrity of one log\n" +
                      "POST /api/v1/emergency-stop  mute every output\n" +
                      "WS   /ws                     status pushed 4x per second; send 'emergency-stop' to mute\n" +
                      "Authentication: ?token=… or 'Authorization: Bearer …' when a token is required."
            }
        }
        Item { Layout.fillHeight: true }
    }
}
