// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Controls
import QtQuick.Dialogs
import Aether

// PlotView with axis labels, title and cursor readout.
Item {
    id: root
    property alias view: view
    property string title: ""
    property string yLabel: view.yUnit

    Rectangle { anchors.fill: parent; color: Theme.panel; radius: 4; border.color: Theme.border }

    Text {
        x: 8; y: 4
        text: root.title + (root.yLabel !== "" ? "  [" + root.yLabel + "]" : "")
        color: Theme.muted; font.pixelSize: Theme.small; font.bold: true
    }

    PlotView {
        id: view
        anchors { left: parent.left; leftMargin: 44; right: parent.right; rightMargin: 10; top: parent.top; topMargin: 20; bottom: parent.bottom; bottomMargin: 20 }
    }

    Repeater {
        model: view.yTicks
        Text {
            required property var modelData
            readonly property real py: modelData.px
            visible: py >= -2 && py <= view.height + 2
            x: view.x - width - 5
            y: view.y + py - height / 2
            text: modelData.label
            color: Theme.muted; font.pixelSize: 10; font.family: Theme.mono
        }
    }
    Repeater {
        model: view.xTicks
        Text {
            required property var modelData
            readonly property real px: modelData.px
            visible: modelData.label !== "" && px >= -2 && px <= view.width + 2
            x: view.x + px - width / 2
            y: view.y + view.height + 3
            text: modelData.label
            color: Theme.muted; font.pixelSize: 10; font.family: Theme.mono
        }
    }

    Rectangle {
        visible: view.cursorVisible && readout.text !== ""
        anchors { right: view.right; top: view.top; margins: 6 }
        width: readout.implicitWidth + 12; height: readout.implicitHeight + 8
        color: "#cc101317"; radius: 3; border.color: Theme.border
        Text { id: readout; anchors.centerIn: parent; text: view.cursorText; color: Theme.text; font.pixelSize: 11; font.family: Theme.mono }
    }

    Text {
        id: hint
        anchors { right: saveButton.left; top: parent.top; margins: 5 }
        text: "wheel: zoom X · shift+wheel: zoom Y · drag: pan · double-click: reset"
        color: "#555c66"; font.pixelSize: 9
        visible: root.width > 620 && !view.cursorVisible
    }

    // Save the plot as a PNG for reports and messages (field audit R2-D6).
    Text {
        id: saveButton
        anchors { right: parent.right; top: parent.top; rightMargin: 6; topMargin: 2 }
        text: "PNG"
        color: saveArea.containsMouse ? Theme.accent : "#6b737d"; font.pixelSize: 10; font.bold: true
        MouseArea {
            id: saveArea
            anchors.fill: parent; anchors.margins: -4
            hoverEnabled: true
            onClicked: saveDialog.open()
        }
    }
    FileDialog {
        id: saveDialog
        title: "Save " + (root.title || "plot") + " as PNG"
        fileMode: FileDialog.SaveFile
        nameFilters: ["PNG image (*.png)"]
        onAccepted: {
            const file = selectedFile
            root.grabToImage(function(result) {
                const ok = result.saveToFile(file.toString().replace(/^file:\/\/\//, ""))
                if (typeof win !== "undefined") win.notify(ok ? "Saved " + file.toString().replace(/^file:\/\/\//, "") : "Could not save the image")
            })
        }
    }
}
