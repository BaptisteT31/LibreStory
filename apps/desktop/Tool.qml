// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls.Basic

// Space plays, so it must not press the button that was clicked last.
Button {
    leftPadding: 7
    rightPadding: 7
    implicitWidth: contentItem.implicitWidth + 14
    focusPolicy: Qt.NoFocus
}
