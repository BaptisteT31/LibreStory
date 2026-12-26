// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls.Basic

// Space plays, so it must not press the button that was clicked last.
Button {
    id: tool
    property string symbol // see Icon
    property bool brief: false // only the symbol, and the text as a hint
    property bool strong: false // the one that finishes the work
    property string hint: brief ? text : ""
    readonly property color ink: strong && enabled ? "#17191d" : "#f1f4f7"

    leftPadding: 8
    rightPadding: 8
    topPadding: 0
    bottomPadding: 0
    implicitWidth: contentItem.implicitWidth + 16
    implicitHeight: 30
    focusPolicy: Qt.NoFocus
    Accessible.name: text
    contentItem: Item {
        implicitWidth: line.width
        implicitHeight: 16
        Row {
            id: line
            anchors.centerIn: parent
            spacing: 6
            opacity: tool.enabled ? 1 : .35
            Icon { visible: tool.symbol !== ""; name: tool.symbol; color: tool.ink; anchors.verticalCenter: parent.verticalCenter }
            Label { visible: !tool.brief && text !== ""; text: tool.text; color: tool.ink; font: tool.font; anchors.verticalCenter: parent.verticalCenter }
        }
    }
    background: Rectangle {
        radius: 4
        color: !tool.enabled ? (tool.flat ? "transparent" : "#20262e")
             : tool.strong ? (tool.down ? "#e89b4a" : tool.hovered ? "#ffc383" : "#ffb363")
             : tool.down ? "#4a5665" : tool.hovered ? "#3a434e" : tool.flat ? "transparent" : "#2a323c"
        border { width: tool.visualFocus ? 2 : 0; color: "#65c7ff" }
    }
    ToolTip.visible: hovered && hint !== ""
    ToolTip.delay: 400
    ToolTip.text: hint
}
