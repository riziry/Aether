// SPDX-License-Identifier: GPL-3.0-or-later
import QtQuick
import QtQuick.Layouts

// A small label above a control.
ColumnLayout {
    property string label: ""
    default property alias content: holder.data
    spacing: 2
    Text { text: parent.label; color: Theme.muted; font.pixelSize: 10; visible: text !== "" }
    Item {
        id: holder
        Layout.fillWidth: true
        implicitWidth: children.length > 0 ? children[0].implicitWidth : 0
        implicitHeight: children.length > 0 ? children[0].implicitHeight : 0
        onChildrenChanged: if (children.length > 0) { children[0].anchors.fill = holder }
    }
}
