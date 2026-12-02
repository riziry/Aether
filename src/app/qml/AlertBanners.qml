// SPDX-License-Identifier: GPL-3.0-or-later
// Signal-integrity banners (reference lost, no data, input lost). Large and red on purpose: a frozen trace
// or meter must never be mistaken for a live one.
import QtQuick
import QtQuick.Layouts
import Aether

ColumnLayout {
    id: root
    property var alerts: []
    visible: alerts.length > 0
    spacing: 4
    Repeater {
        model: root.alerts
        delegate: Rectangle {
            required property var modelData
            Layout.fillWidth: true
            implicitHeight: label.implicitHeight + 14
            radius: 4
            color: modelData.level === "alarm" ? "#4a1414" : "#3d2a00"
            border.color: modelData.level === "alarm" ? Theme.alarm : Theme.warn
            border.width: 2
            Text {
                id: label
                anchors.left: parent.left; anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                anchors.margins: 8
                text: modelData.text
                color: modelData.level === "alarm" ? "#ffd9d9" : "#ffe7b3"
                font.pixelSize: 15; font.bold: true; wrapMode: Text.Wrap
            }
        }
    }
}
