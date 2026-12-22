// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreStory

ApplicationWindow {
    id: window
    width: 1100
    height: 420
    minimumWidth: 780
    minimumHeight: 320
    visible: true
    title: "LibreStory"
    color: "#15191e"
    palette {
        window: "#15191e"; windowText: "#f1f4f7"; button: "#2a323c"; buttonText: "#f1f4f7"
        text: "#f1f4f7"; base: "#20262e"; highlight: "#ffb363"; mid: "#4a5665"
    }

    required property Editor editor

    Shortcut { sequences: [StandardKey.Undo]; onActivated: window.editor.undo() }
    Shortcut { sequences: [StandardKey.Redo, "Ctrl+Shift+Z"]; onActivated: window.editor.redo() }
    Shortcut { sequences: [StandardKey.Save]; onActivated: window.editor.save() }
    Shortcut { sequences: [StandardKey.Open]; onActivated: openFolder.open() }

    FolderDialog {
        id: openFolder
        title: qsTr("Open a project folder")
        onAccepted: window.editor.openProject(selectedFolder)
    }
    FolderDialog {
        id: sampleFolder
        title: qsTr("Choose an empty folder for the sample project")
        onAccepted: window.editor.createSample(selectedFolder)
    }

    header: ToolBar {
        background: Rectangle { color: "#1b2027" }
        RowLayout {
            anchors { fill: parent; leftMargin: 8; rightMargin: 12 }
            Button { text: qsTr("Open…"); onClicked: openFolder.open() }
            Button { text: qsTr("New sample…"); onClicked: sampleFolder.open() }
            ToolSeparator {}
            Button { text: qsTr("Undo"); enabled: window.editor.canUndo; onClicked: window.editor.undo() }
            Button { text: qsTr("Redo"); enabled: window.editor.canRedo; onClicked: window.editor.redo() }
            Button {
                text: qsTr("Split")
                enabled: window.editor.open && !window.editor.readOnly
                onClicked: timeline.splitAtPlayhead()
            }
            Item { Layout.fillWidth: true }
            Label {
                visible: window.editor.open
                text: timeline.seconds.toFixed(3) + " s   " + qsTr("frame %1").arg(timeline.playhead)
                font.family: "Consolas"
            }
        }
    }

    RowLayout {
        anchors.fill: parent
        spacing: 0
        visible: window.editor.open
        Column {
            Layout.preferredWidth: 48
            Layout.alignment: Qt.AlignTop
            Layout.topMargin: 28
            Repeater {
                model: timeline.trackNames
                Label {
                    required property string modelData
                    width: 48
                    height: timeline.rowHeight
                    text: modelData
                    horizontalAlignment: Text.AlignHCenter
                    verticalAlignment: Text.AlignVCenter
                }
            }
        }
        ColumnLayout {
            spacing: 0
            Item {
                id: ruler
                // Labels stay at least 80 pixels apart at every zoom.
                readonly property real second: timeline.zoom * timeline.framesPerSecond
                readonly property int every: [1, 2, 5, 10, 30, 60, 300, 600, 3600].find(s => s * second >= 80) ?? 3600
                readonly property int first: Math.floor(timeline.origin / timeline.framesPerSecond / every)
                Layout.fillWidth: true
                Layout.preferredHeight: 28
                clip: true
                Repeater {
                    model: Math.ceil(ruler.width / 80) + 2
                    Label {
                        required property int index
                        readonly property int at: (ruler.first + index) * ruler.every
                        x: (at * timeline.framesPerSecond - timeline.origin) * timeline.zoom
                        anchors.verticalCenter: parent.verticalCenter
                        text: Math.floor(at / 60) + ":" + String(at % 60).padStart(2, "0")
                        color: "#aebacd"
                    }
                }
            }
            Timeline {
                id: timeline
                Layout.fillWidth: true
                Layout.fillHeight: true
                editor: window.editor
                focus: true
                Accessible.role: Accessible.Pane
                Accessible.name: qsTr("Timeline")
                Keys.onPressed: event => {
                    if (event.key === Qt.Key_S && event.modifiers === Qt.NoModifier) splitAtPlayhead();
                    else if (event.key === Qt.Key_Delete) removeSelected();
                    else if (event.key === Qt.Key_Left) step(event.modifiers & Qt.ShiftModifier ? -10 : -1);
                    else if (event.key === Qt.Key_Right) step(event.modifiers & Qt.ShiftModifier ? 10 : 1);
                    else return;
                    event.accepted = true;
                }
            }
        }
    }

    Label {
        anchors.centerIn: parent
        visible: !window.editor.open
        horizontalAlignment: Text.AlignHCenter
        text: qsTr("Open a project, or create a sample to try the timeline.\nMedia import and playback do not exist yet.")
        color: "#aebacd"
    }

    footer: Label {
        padding: 8
        text: window.editor.message || (window.editor.open ? (window.editor.saved ? qsTr("All changes saved") : qsTr("Changes not saved")) : " ")
        color: "#aebacd"
        background: Rectangle { color: "#1b2027" }
        Accessible.role: Accessible.StatusBar
        Accessible.name: text
    }
}
