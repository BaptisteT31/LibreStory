// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreStory

// Writes what is said in the edit as subtitles.
Dialog {
    id: dialog
    objectName: "speechDialog"
    required property var editor
    required property var timeline
    readonly property bool marked: timeline.markIn >= 0 || timeline.markOut >= 0
    readonly property bool part: marked && range.currentIndex === 1
    anchors.centerIn: parent
    width: 440
    modal: true
    closePolicy: speech.running ? Popup.NoAutoClose : Popup.CloseOnEscape
    title: qsTr("Subtitles from speech")
    onAboutToShow: range.currentIndex = marked ? 1 : 0
    onClosed: speech.cancel()
    Speech {
        id: speech
        objectName: "speech"
        editor: dialog.editor
        onFinished: dialog.close()
    }
    FileDialog {
        id: modelFile
        title: qsTr("Choose the speech model")
        nameFilters: [qsTr("Speech model") + " (*.bin)"]
        onAccepted: speech.useModel(selectedFile)
    }
    ColumnLayout {
        anchors.fill: parent
        spacing: 10
        Label {
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: !speech.able ? qsTr("This copy of LibreStory or this processor cannot hear speech.")
                : speech.ready ? qsTr("LibreStory listens to the edit and writes what is said on a new track, where you can correct each text. It recognizes French, English and 23 other European languages on its own. Nothing leaves this computer.")
                : qsTr("This needs a speech model, a free file of 669 MB that you get once. Download %1 from its page, then choose the file here.").arg(speech.model)
        }
        RowLayout {
            visible: speech.able && speech.ready
            enabled: !speech.running
            spacing: 12
            Label { text: qsTr("Part") }
            ComboBox {
                id: range
                objectName: "speechPart"
                Layout.fillWidth: true
                enabled: dialog.marked
                model: [qsTr("Whole edit"), qsTr("Between the marks")]
                Accessible.name: qsTr("Part")
            }
        }
        Label {
            visible: speech.able && speech.ready && !speech.running
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            color: "#aebacd"
            text: qsTr("Muted tracks are not heard, and neither is music that gets lower under a voice.")
        }
        ProgressBar {
            objectName: "speechProgress"
            visible: speech.running
            Layout.fillWidth: true
            value: speech.share
            background: Rectangle { implicitHeight: 6; radius: 3; color: "#2b3442" }
            contentItem: Item { Rectangle { width: parent.width * speech.share; height: parent.height; radius: 3; color: "#6fd3c3" } }
            Accessible.name: qsTr("Progress")
        }
        Label {
            objectName: "speechMessage"
            visible: text !== ""
            Layout.fillWidth: true
            wrapMode: Text.Wrap
            text: speech.running ? (speech.ready ? qsTr("Listening: %1 %").arg(Math.floor(speech.share * 100)) : qsTr("Checking the file: %1 %").arg(Math.floor(speech.share * 100)))
                                 : speech.message
            Accessible.role: Accessible.StaticText
            Accessible.name: text
        }
    }
    footer: DialogButtonBox {
        Button {
            visible: speech.able && !speech.ready && !speech.running
            text: qsTr("Open the page")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            onClicked: Qt.openUrlExternally(speech.page)
        }
        Button {
            objectName: "chooseModel"
            visible: speech.able && !speech.ready && !speech.running
            text: qsTr("Choose the file…")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            onClicked: modelFile.open()
        }
        Button {
            objectName: "listen"
            visible: speech.able && speech.ready && !speech.running
            text: qsTr("Write subtitles")
            DialogButtonBox.buttonRole: DialogButtonBox.ActionRole
            onClicked: speech.start(dialog.part ? Math.max(0, dialog.timeline.markIn) : 0, dialog.part ? dialog.timeline.markOut : -1)
        }
        Button { objectName: "speechCancel"; text: speech.running ? qsTr("Stop") : qsTr("Close"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
    }
}
