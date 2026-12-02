// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts

Rectangle {
    id: root
    property string title: ""
    default property alias content: body.data
    property alias bodyItem: body
    color: Theme.panel
    radius: 4
    border.color: Theme.border
    implicitWidth: body.implicitWidth + 20
    implicitHeight: body.implicitHeight + (title !== "" ? 34 : 16)

    Text {
        id: heading
        visible: root.title !== ""
        x: 10; y: 7
        text: root.title.toUpperCase()
        color: Theme.muted; font.pixelSize: 10; font.bold: true; font.letterSpacing: 1
    }
    ColumnLayout {
        id: body
        anchors { fill: parent; margins: 10; topMargin: root.title !== "" ? 26 : 8 }
        spacing: 6
    }
}
