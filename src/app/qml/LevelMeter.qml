// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick

// Horizontal input meter: RMS bar, peak tick, peak hold, clip lamp. Range -80..0 dBFS.
Item {
    id: root
    property real rms: -300
    property real peak: -300
    property real hold: -300
    property bool clipping: false
    property real floorDb: -80
    implicitHeight: 12
    implicitWidth: 160

    function frac(v) { return Math.max(0, Math.min(1, (v - floorDb) / -floorDb)) }

    Rectangle { id: track; anchors { left: parent.left; right: lamp.left; rightMargin: 4; verticalCenter: parent.verticalCenter }
        height: root.height; radius: 2; color: "#0e1013"; border.color: Theme.border
        Rectangle {
            x: 1; y: 1; height: parent.height - 2
            width: (parent.width - 2) * root.frac(root.rms)
            radius: 1
            gradient: Gradient {
                orientation: Gradient.Horizontal
                GradientStop { position: 0.0; color: "#2e7d32" }
                GradientStop { position: 0.75; color: "#7cb342" }
                GradientStop { position: 0.9; color: "#fdd835" }
                GradientStop { position: 1.0; color: "#e53935" }
            }
        }
        Rectangle { x: 1 + (parent.width - 3) * root.frac(root.peak); y: 1; width: 2; height: parent.height - 2; color: "#ffffff"; opacity: 0.8 }
        Rectangle { x: 1 + (parent.width - 3) * root.frac(root.hold); y: 1; width: 2; height: parent.height - 2; color: "#ffb300" }
    }
    Rectangle { id: lamp; anchors { right: parent.right; verticalCenter: parent.verticalCenter }
        width: root.height; height: root.height; radius: root.height / 2
        color: root.clipping ? Theme.alarm : "#3a1414"; border.color: Theme.border }
}
