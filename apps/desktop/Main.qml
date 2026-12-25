// SPDX-License-Identifier: GPL-3.0-only
import QtCore
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreStory

ApplicationWindow {
    id: window
    width: 1100
    height: 680
    minimumWidth: 780
    minimumHeight: 420
    visible: true
    title: window.editor.open ? window.editor.name + " - LibreStory" : "LibreStory"
    color: "#15191e"
    palette {
        window: "#15191e"; windowText: "#f1f4f7"; button: "#2a323c"; buttonText: "#f1f4f7"
        text: "#f1f4f7"; base: "#20262e"; highlight: "#ffb363"; mid: "#4a5665"
    }

    required property Editor editor
    readonly property Timeline tracks: timeline // where a property hides the id

    // Space plays, so it must not press the button that was clicked last.
    component Tool: Button { leftPadding: 7; rightPadding: 7; implicitWidth: contentItem.implicitWidth + 14; focusPolicy: Qt.NoFocus }

    // The edge between two panels. Dragging it or, with the focus, the arrow keys
    // change their size, and a double click brings the usual one back. It lies on the
    // panel, because the picture has handles up to its own edge.
    component Grip: MouseArea {
        id: grip
        property bool upright: true // moves sideways
        property real start
        signal begun
        signal moved(real by)
        signal restored
        width: upright ? 7 : undefined
        height: upright ? undefined : 7
        visible: window.editor.open
        hoverEnabled: true
        preventStealing: true
        activeFocusOnTab: true
        cursorShape: upright ? Qt.SplitHCursor : Qt.SplitVCursor
        Accessible.role: Accessible.Splitter
        onPressed: mouse => { const at = mapToItem(null, mouse.x, mouse.y); start = upright ? at.x : at.y; begun(); }
        onPositionChanged: mouse => {
            if (!pressed) return;
            const at = mapToItem(null, mouse.x, mouse.y);
            moved((upright ? at.x : at.y) - start);
        }
        onDoubleClicked: restored()
        Keys.onPressed: event => {
            if (event.key === Qt.Key_Escape) { timeline.forceActiveFocus(); event.accepted = true; return; }
            const less = upright ? Qt.Key_Left : Qt.Key_Up, more = upright ? Qt.Key_Right : Qt.Key_Down;
            if (event.key !== less && event.key !== more) return;
            begun();
            moved(event.key === less ? -20 : 20);
            event.accepted = true;
        }
        Rectangle {
            anchors.centerIn: parent
            width: grip.upright ? 3 : parent.width
            height: grip.upright ? parent.height : 3
            color: "#ffb363"
            visible: grip.containsMouse || grip.pressed || grip.activeFocus
        }
    }

    // The wanted sizes. A small window shows less without forgetting them.
    Settings {
        id: panels
        category: "panels"
        property real media: 200
        property real fields: 240
        property real tracks: 0 // as high as the tracks need
    }

    Shortcut { sequences: [StandardKey.Undo]; onActivated: window.editor.undo() }
    Shortcut { sequences: [StandardKey.Redo, "Ctrl+Shift+Z"]; onActivated: window.editor.redo() }
    Shortcut { sequences: [StandardKey.Save]; onActivated: window.editor.save() }
    Shortcut { sequences: [StandardKey.Open]; onActivated: openFolder.open() }

    Shortcut { sequences: [StandardKey.New]; onActivated: newFolder.open() }
    Shortcut { sequence: "Ctrl+E"; enabled: window.editor.open; onActivated: exportOptions.open() }
    Shortcut { sequence: "Ctrl+T"; enabled: window.editor.open && !window.editor.readOnly; onActivated: window.editor.addTrack(true) }
    Shortcut { sequences: [StandardKey.HelpContents]; onActivated: keys.open() }

    Shortcut { sequence: "Ctrl+I"; enabled: importFiles.allowed; onActivated: importFiles.open() }

    Shortcut { sequence: "Space"; enabled: window.editor.open && !exportOptions.visible; onActivated: player.toggle() }

    Player {
        id: player
        editor: window.editor
        timeline: timeline
    }

    Exporter {
        id: exporter
        editor: window.editor
    }

    Connections {
        target: window.editor
        function onImported(frame) { timeline.goTo(frame); }
    }

    FileDialog {
        id: importFiles
        readonly property bool allowed: window.editor.open && !window.editor.readOnly && !window.editor.importing
        title: qsTr("Import media")
        fileMode: FileDialog.OpenFiles
        nameFilters: [qsTr("Media files") + " (*.mp4 *.mov *.m4v *.mkv *.webm *.avi *.ts *.mts *.m2ts *.wav *.mp3 *.m4a *.aac *.flac *.ogg *.opus *.png *.jpg *.jpeg *.srt)", qsTr("All files") + " (*)"]
        onAccepted: window.editor.importMedia(selectedFiles)
    }
    FileDialog {
        id: exportFile
        title: qsTr("Export the edit")
        fileMode: FileDialog.SaveFile
        defaultSuffix: ["mp4", "mkv", "wav", "srt", "png"][format.currentIndex]
        nameFilters: [[qsTr("Video for sharing") + " (*.mp4)"], [qsTr("Lossless video") + " (*.mkv)"], [qsTr("Sound") + " (*.wav)"], [qsTr("Subtitles") + " (*.srt)"], [qsTr("Picture") + " (*.png)"]][format.currentIndex]
        onAccepted: {
            if (exportOptions.words) return window.editor.exportSubtitles(selectedFile);
            player.pause();
            exporter.start(selectedFile, side.currentValue ?? 0, !quality.enabled ? 1 : quality.currentValue,
                           exportOptions.first, exportOptions.end, loudness.currentValue);
        }
    }
    Dialog {
        id: exportOptions
        objectName: "exportOptions"
        readonly property bool lossless: format.currentIndex === 1
        readonly property bool sound: format.currentIndex === 2
        readonly property bool words: format.currentIndex === 3
        readonly property bool picture: format.currentIndex === 4
        readonly property bool marked: timeline.markIn >= 0 || timeline.markOut >= 0
        readonly property int first: picture ? timeline.playhead : part.currentIndex === 1 ? Math.max(0, timeline.markIn) : 0
        readonly property int end: part.currentIndex === 1 ? timeline.markOut : -1
        anchors.centerIn: parent
        width: 420
        modal: true
        title: qsTr("Export the edit")
        onAboutToShow: {
            // Only sizes below the canvas make sense.
            const canvas = exporter.canvasSide();
            const wanted = side.currentValue ?? 0;
            side.model = [{ text: qsTr("Same as the canvas"), value: 0 }].concat(
                [2160, 1440, 1080, 720, 480].filter(s => s < canvas).map(s => ({ text: s + "p", value: s })));
            side.currentIndex = Math.max(0, side.indexOfValue(wanted));
            part.currentIndex = marked ? 1 : 0;
        }
        onAccepted: exportFile.open()
        GridLayout {
            columns: 2
            columnSpacing: 12
            anchors.fill: parent
            Label { text: qsTr("Format") }
            ComboBox {
                id: format
                objectName: "format"
                Layout.fillWidth: true
                model: [qsTr("MP4, for sharing"), qsTr("MKV, lossless and large"), qsTr("WAV, only the sound"), qsTr("SRT, only the texts"), qsTr("PNG, the picture at the playhead")]
                Accessible.name: qsTr("Format")
            }
            Label { text: qsTr("Size") }
            ComboBox {
                id: side
                objectName: "side"
                Layout.fillWidth: true
                enabled: !exportOptions.words && !exportOptions.sound
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Size")
            }
            Label { text: qsTr("Quality") }
            ComboBox {
                id: quality
                objectName: "quality"
                Layout.fillWidth: true
                enabled: !exportOptions.lossless && !exportOptions.words && !exportOptions.sound && !exportOptions.picture
                textRole: "text"
                valueRole: "value"
                model: [{ text: qsTr("High"), value: 1 }, { text: qsTr("Medium"), value: 0.5 }, { text: qsTr("Small file"), value: 0.2 }]
                Accessible.name: qsTr("Quality")
            }
            Label { text: qsTr("Loudness") }
            ComboBox {
                id: loudness
                objectName: "loudness"
                Layout.fillWidth: true
                enabled: !exportOptions.words && !exportOptions.picture
                textRole: "text"
                valueRole: "value"
                model: [{ text: qsTr("As in the edit"), value: 0 }, { text: qsTr("Online video, -14 LUFS"), value: -14 },
                        { text: qsTr("Podcast, -16 LUFS"), value: -16 }, { text: qsTr("Television, -23 LUFS"), value: -23 }]
                Accessible.name: qsTr("Loudness of the file")
            }
            Label { text: qsTr("Part") }
            ComboBox {
                id: part
                objectName: "part"
                Layout.fillWidth: true
                enabled: exportOptions.marked && !exportOptions.words && !exportOptions.picture
                model: [qsTr("Whole edit"), qsTr("Between the marks")]
                Accessible.name: qsTr("Part")
            }
            Label {
                Layout.columnSpan: 2
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: "#aebacd"
                text: {
                    if (exportOptions.words) return qsTr("Every text that is shown, with its time in the whole edit.");
                    if (exportOptions.picture) return qsTr("One picture as the preview shows it, such as for a thumbnail.");
                    const bytes = exportOptions.visible && !exportOptions.lossless && !exportOptions.sound
                        ? exporter.estimate(side.currentValue ?? 0, quality.currentValue ?? 1, exportOptions.first, exportOptions.end) : 0;
                    const size = bytes > 0 ? qsTr("Up to about %1 MB. ").arg(Math.max(1, Math.round(bytes / 1e6)).toLocaleString(Qt.locale(), "f", 0)) : "";
                    return size + (exportOptions.marked ? "" : qsTr("To export a part, mark its first and last frame with I and O."));
                }
            }
        }
        footer: DialogButtonBox {
            Button { text: qsTr("Choose the file…"); DialogButtonBox.buttonRole: DialogButtonBox.AcceptRole }
            Button { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        }
    }
    // The named markers, to paste under a video.
    Dialog {
        id: chapters
        objectName: "chapters"
        property var found: ({})
        anchors.centerIn: parent
        width: 420
        modal: true
        title: qsTr("Chapters for YouTube")
        onAboutToShow: found = timeline.chapters()
        ColumnLayout {
            anchors.fill: parent
            spacing: 8
            ScrollView {
                visible: chapterText.text !== ""
                Layout.fillWidth: true
                Layout.preferredHeight: Math.min(240, chapterText.implicitHeight)
                TextArea {
                    id: chapterText
                    objectName: "chapterText"
                    readOnly: true
                    selectByMouse: true
                    text: chapters.found.text ?? ""
                    Accessible.name: qsTr("Chapters")
                }
            }
            Label {
                objectName: "chapterHint"
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: "#aebacd"
                text: chapterText.text === "" ? qsTr("Add a marker with M where a chapter begins, and double-click it to name it. Markers without a name are left out.")
                    : chapters.found.complete ? qsTr("Paste this into the description of the video.")
                    : qsTr("YouTube wants at least three chapters, each 10 seconds or longer. It ignores this list until then.")
            }
        }
        footer: DialogButtonBox {
            Button {
                objectName: "copyChapters"
                text: qsTr("Copy")
                enabled: chapterText.text !== ""
                onClicked: { chapterText.selectAll(); chapterText.copy(); chapters.close(); }
            }
            Button { text: qsTr("Close"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        }
    }
    Dialog {
        id: silences
        objectName: "silenceOptions"
        property var found: ({})
        function look() { if (opened || visible) found = timeline.findSilences(level.value, shortest.value / 10, margin.value / 100); }
        // At the top right, so that the red parts of the timeline can be seen.
        x: parent.width - width - 8
        y: 4
        width: 360
        modal: true
        Overlay.modal: Item {}
        title: qsTr("Cut silences")
        onAboutToShow: look()
        onClosed: timeline.forgetSilences()
        Connections {
            target: timeline
            function onSelectionChanged() { silences.look(); }
        }
        // Until the sound is read.
        Timer { interval: 300; repeat: true; running: silences.visible && silences.found.problem !== undefined; onTriggered: silences.look() }
        GridLayout {
            columns: 2
            columnSpacing: 12
            anchors.fill: parent
            Label { text: qsTr("Quieter than (dB)") }
            SpinBox { id: level; objectName: "silenceLevel"; Layout.fillWidth: true; editable: true; from: -60; to: -5; value: -35; onValueModified: silences.look(); Accessible.name: qsTr("Quieter than, in decibels") }
            Label { text: qsTr("For at least (s)") }
            SpinBox {
                id: shortest
                objectName: "silenceLength"
                Layout.fillWidth: true
                from: 1
                to: 100
                value: 5
                textFromValue: (value, locale) => Number(value / 10).toLocaleString(locale, "f", 1)
                onValueModified: silences.look()
                Accessible.name: qsTr("For at least, in seconds")
            }
            Label { text: qsTr("Keep around speech (s)") }
            SpinBox {
                id: margin
                Layout.fillWidth: true
                from: 0
                to: 100
                stepSize: 5
                value: 10
                textFromValue: (value, locale) => Number(value / 100).toLocaleString(locale, "f", 2)
                onValueModified: silences.look()
                Accessible.name: qsTr("Keep before and after speech, in seconds")
            }
            Label {
                objectName: "silenceResult"
                Layout.columnSpan: 2
                Layout.fillWidth: true
                wrapMode: Text.Wrap
                color: "#aebacd"
                text: silences.found.problem ?? (silences.found.count ? qsTr("%1 silences, %2 s in all, shown in red").arg(silences.found.count).arg((silences.found.seconds ?? 0).toFixed(1)) : qsTr("No silence like that"))
            }
        }
        footer: DialogButtonBox {
            Button {
                objectName: "cutSilences"
                text: qsTr("Cut them")
                enabled: (silences.found.count ?? 0) > 0
                onClicked: { timeline.cutSilences(); silences.close(); }
            }
            Button { text: qsTr("Cancel"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        }
    }
    // Everything that the keyboard does.
    Dialog {
        id: keys
        objectName: "keys"
        anchors.centerIn: parent
        width: Math.min(560, parent.width - 40)
        height: Math.min(implicitHeight, parent.height - 20)
        modal: true
        title: qsTr("Keyboard shortcuts")
        onClosed: timeline.forceActiveFocus()
        contentItem: ListView {
            implicitHeight: contentHeight
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            focus: true
            Keys.onUpPressed: flick(0, 600)
            Keys.onDownPressed: flick(0, -600)
            ScrollBar.vertical: ScrollBar {}
            model: [
                [qsTr("Space"), qsTr("Play or pause")],
                [qsTr("Left, Right"), qsTr("One frame back or forward, ten with Shift")],
                [qsTr("Page Up, Page Down"), qsTr("Previous or next start or end of a clip")],
                [qsTr("G"), qsTr("Go to a time, such as 1:15.5, +2 or 120f for a frame")],
                [qsTr("Home, End"), qsTr("Start or end of the edit")],
                [qsTr("Ctrl+Left, Ctrl+Right"), qsTr("Previous or next marker")],
                [qsTr("Up, Down"), qsTr("Select the clip or the gap under the playhead, line by line. With Shift, add the clip")],
                [qsTr("Ctrl+A, Ctrl+Shift+A"), qsTr("Select all clips, or those that start at the playhead or later")],
                [qsTr("Ctrl+C, Ctrl+X, Ctrl+V"), qsTr("Copy or cut the selected clips, and paste them at the playhead")],
                [qsTr("Ctrl+Shift+V"), qsTr("Give the selected clips only the settings of the copied one, such as its colors, place or volume")],
                [qsTr("Ctrl+L, Ctrl+U"), qsTr("Link the selected clips, or undo their links")],
                [qsTr("Enter"), qsTr("Change the values of the selected clip. Escape comes back")],
                [qsTr("Alt+Left, Alt+Right"), qsTr("Move the selected clip by one frame, by ten with Shift")],
                [qsTr("Alt+Up, Alt+Down"), qsTr("Move the selected clip to the track above or below")],
                [qsTr("S"), qsTr("Split the selected clip at the playhead")],
                [qsTr("H"), qsTr("Hold the picture at the playhead for two seconds. What follows moves")],
                [qsTr("Q, W"), qsTr("Bring the start or the end of the selected clip to the playhead")],
                [qsTr("E"), qsTr("Move the nearest cut to the playhead. With the mouse, drag it with Alt")],
                [qsTr("X, C"), qsTr("Show an earlier or later part of the file in the same place, by one frame or ten with Shift. With the mouse, drag the clip with Alt")],
                [qsTr("D, F"), qsTr("Move the clip earlier or later between the two that touch it, by one frame or ten with Shift. They give way")],
                [qsTr("Delete"), qsTr("Delete the selected clip. With Shift, close the gap too")],
                [qsTr("T"), qsTr("Add a text at the playhead")],
                [qsTr("B"), qsTr("Add a blur at the playhead")],
                [qsTr("M"), qsTr("Add or remove a marker at the playhead")],
                [qsTr("V"), qsTr("Show or hide the histogram on the picture")],
                [qsTr("I, O"), qsTr("Mark the first or the last frame to export. Escape removes the marks")],
                [qsTr("+, -"), qsTr("Zoom in or out on the timeline")],
                [qsTr("Shift and the wheel"), qsTr("Show other tracks, if they do not all fit")],
                [qsTr("Z"), qsTr("Show the whole edit")],
                [qsTr("Menu, Shift+F10"), qsTr("Open the menu of the selected clip")],
                [qsTr("Ctrl+N, Ctrl+O, Ctrl+S"), qsTr("New project, open, save")],
                [qsTr("Ctrl+I, Ctrl+E"), qsTr("Import, export")],
                [qsTr("Ctrl+T"), qsTr("Add a video track")],
                [qsTr("Ctrl+Z, Ctrl+Y"), qsTr("Undo, redo")],
                [qsTr("Tab"), qsTr("Next panel or control")]
            ]
            delegate: RowLayout {
                required property var modelData
                width: ListView.view.width - 12
                spacing: 12
                Label { text: modelData[0]; Layout.preferredWidth: 170; Layout.topMargin: 3; Layout.bottomMargin: 3; Layout.alignment: Qt.AlignTop }
                Label { text: modelData[1]; color: "#aebacd"; wrapMode: Text.Wrap; Layout.fillWidth: true; Layout.topMargin: 3; Layout.bottomMargin: 3 }
            }
        }
        footer: DialogButtonBox {
            Button { text: qsTr("Close"); DialogButtonBox.buttonRole: DialogButtonBox.RejectRole }
        }
    }
    component Entry: MenuItem {
        id: entry
        property string keys
        contentItem: RowLayout {
            spacing: 24
            Label { text: entry.text; color: entry.enabled ? "#f1f4f7" : "#76818e"; Layout.fillWidth: true }
            Label { text: entry.keys; color: entry.enabled ? "#aebacd" : "#76818e" }
        }
        implicitHeight: visible ? 26 : 0
        background: Rectangle { color: entry.highlighted ? "#3a434e" : "transparent" }
    }
    // One color of the selected text.
    component Shade: RowLayout {
        id: shade
        property string field
        property string label
        property string hint
        visible: placing.text
        Layout.columnSpan: 2
        Layout.leftMargin: 8
        Label { text: shade.label; opacity: shade.enabled ? 1 : .5; Layout.preferredWidth: 92 }
        Button {
            Layout.preferredWidth: 122
            Layout.preferredHeight: 28
            opacity: enabled ? 1 : .5
            focusPolicy: Qt.TabFocus
            Accessible.name: shade.hint
            background: Rectangle { color: timeline.text[shade.field] ?? "white"; border { color: parent.visualFocus ? "#65c7ff" : "#aebacd"; width: parent.visualFocus ? 2 : 1 } }
            onClicked: { picker.selectedColor = timeline.text[shade.field]; picker.open(); }
            ColorDialog { id: picker; title: shade.hint; onAccepted: timeline.setText(shade.field, selectedColor) }
        }
    }
    // What the right button offers on the timeline. The click moves the playhead first.
    Menu {
        id: actions
        objectName: "actions"
        readonly property bool any: timeline.levels.fadeIn !== undefined && !window.editor.readOnly
        readonly property bool file: any && placing.file
        width: 270
        Entry { objectName: "splitHere"; text: qsTr("Split here"); keys: qsTr("S"); enabled: actions.any; onTriggered: timeline.splitAtPlayhead() }
        Entry { objectName: "freezeHere"; text: qsTr("Hold this picture"); keys: qsTr("H"); enabled: actions.file && timeline.levels.volume === undefined; onTriggered: timeline.freezeAtPlayhead() }
        Entry { objectName: "startHere"; text: qsTr("Start here"); keys: qsTr("Q"); enabled: actions.any; onTriggered: timeline.trimToPlayhead(true) }
        Entry { objectName: "endHere"; text: qsTr("End here"); keys: qsTr("W"); enabled: actions.any; onTriggered: timeline.trimToPlayhead(false) }
        Entry { objectName: "cutHere"; text: qsTr("Move the nearest cut here"); keys: qsTr("E"); enabled: actions.any; onTriggered: timeline.rollToPlayhead() }
        MenuSeparator {}
        Entry { objectName: "copy"; text: qsTr("Copy"); keys: qsTr("Ctrl+C"); enabled: timeline.levels.fadeIn !== undefined; onTriggered: timeline.copySelected() }
        Entry { text: qsTr("Cut"); keys: qsTr("Ctrl+X"); enabled: actions.any; onTriggered: timeline.cutSelected() }
        Entry { objectName: "paste"; text: qsTr("Paste here"); keys: qsTr("Ctrl+V"); enabled: timeline.canPaste && !window.editor.readOnly; onTriggered: timeline.paste() }
        Entry { objectName: "pasteSettings"; text: qsTr("Paste only the settings"); keys: qsTr("Ctrl+Shift+V"); enabled: timeline.canPaste && actions.any; onTriggered: timeline.pasteSettings() }
        MenuSeparator {}
        Entry { text: qsTr("Delete"); keys: qsTr("Delete"); enabled: actions.any; onTriggered: timeline.removeSelected() }
        Entry {
            objectName: "deleteClose"
            text: timeline.gapSelected ? qsTr("Close the gap") : qsTr("Delete and close the gap")
            keys: qsTr("Shift+Delete")
            enabled: actions.any || timeline.gapSelected && !window.editor.readOnly
            onTriggered: timeline.removeSelected(true)
        }
        MenuSeparator {}
        Entry { objectName: "link"; text: qsTr("Link"); keys: qsTr("Ctrl+L"); enabled: actions.any && (timeline.selection.linkable ?? false); onTriggered: timeline.link(true) }
        Entry { objectName: "unlink"; text: qsTr("Unlink"); keys: qsTr("Ctrl+U"); enabled: actions.any && (timeline.selection.linked ?? false); onTriggered: timeline.link(false) }
        MenuSeparator {}
        Entry { text: qsTr("Cut silences…"); enabled: actions.file; onTriggered: silences.open() }
        Entry { text: placing.values.reversed ? qsTr("Play forwards") : qsTr("Play backwards"); enabled: actions.file && timeline.levels.held === undefined; onTriggered: timeline.setReversed(!placing.values.reversed) }
        MenuSeparator {}
        Entry { text: qsTr("Add a text"); keys: qsTr("T"); enabled: !window.editor.readOnly; onTriggered: timeline.type() }
        Entry { text: qsTr("Add a blur"); keys: qsTr("B"); enabled: !window.editor.readOnly; onTriggered: timeline.addCover() }
        Entry { text: qsTr("Add or remove a marker"); keys: qsTr("M"); enabled: !window.editor.readOnly; onTriggered: timeline.toggleMarker() }
        Entry { objectName: "showScope"; text: scope.asked ? qsTr("Hide the histogram") : qsTr("Show the histogram"); keys: qsTr("V"); onTriggered: scope.asked = !scope.asked }
        Entry { objectName: "showChapters"; text: qsTr("Chapters for YouTube…"); onTriggered: chapters.open() }
        MenuSeparator {}
        Entry { text: qsTr("Keyboard shortcuts"); keys: qsTr("F1"); onTriggered: keys.open() }
    }
    FolderDialog {
        id: mediaFolder
        title: qsTr("Search a folder for the missing media")
        onAccepted: window.editor.findMedia(selectedFolder)
    }
    FileDialog {
        id: mediaFile
        title: qsTr("Choose the file that replaces %1").arg(window.editor.missing[0] ?? "")
        onAccepted: window.editor.replaceMedia(selectedFile)
    }
    // Someone may have plugged in a disk or moved a file back.
    Connections {
        target: Application
        function onStateChanged() { if (Application.state === Qt.ApplicationActive) window.editor.checkMedia(); }
    }
    FolderDialog {
        id: newFolder
        title: qsTr("Choose an empty folder for the new project")
        onAccepted: window.editor.createProject(selectedFolder)
    }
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
            Tool { text: qsTr("New…"); onClicked: newFolder.open() }
            Tool {
                id: opening
                objectName: "open"
                text: qsTr("Open…")
                // Without a project, the list is in the middle of the window.
                onClicked: window.editor.open && window.editor.recent.length > 0 ? recentMenu.popup(opening, 0, height) : openFolder.open()
                Menu {
                    id: recentMenu
                    objectName: "recentMenu"
                    width: 300
                    Entry { text: qsTr("Choose a folder…"); keys: qsTr("Ctrl+O"); onTriggered: openFolder.open() }
                    MenuSeparator {}
                    Instantiator {
                        model: window.editor.recent
                        delegate: Entry {
                            required property var modelData
                            text: modelData.name
                            ToolTip.visible: hovered
                            ToolTip.delay: 600
                            ToolTip.text: modelData.folder
                            onTriggered: window.editor.openProject(modelData.url)
                        }
                        onObjectAdded: (index, object) => recentMenu.insertItem(index + 2, object)
                        onObjectRemoved: (index, object) => recentMenu.removeItem(object)
                    }
                }
            }
            Tool { text: qsTr("Sample…"); visible: !window.editor.open; onClicked: sampleFolder.open() }
            Tool {
                text: window.editor.importing ? qsTr("Stop import") : qsTr("Import…")
                enabled: window.editor.importing || importFiles.allowed
                onClicked: window.editor.importing ? window.editor.cancelImport() : importFiles.open()
            }
            Tool {
                objectName: "export"
                text: qsTr("Export…")
                enabled: window.editor.open
                onClicked: exportOptions.open()
            }
            ToolSeparator {}
            Tool { text: qsTr("Undo"); enabled: window.editor.canUndo; onClicked: window.editor.undo() }
            Tool { text: qsTr("Redo"); enabled: window.editor.canRedo; onClicked: window.editor.redo() }
            Tool {
                text: qsTr("Split")
                enabled: window.editor.open && !window.editor.readOnly
                onClicked: timeline.splitAtPlayhead()
            }
            Tool {
                text: qsTr("Ripple delete")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Delete the selected clip and close the gap (Shift+Delete), or close the selected gap")
                enabled: (timeline.levels.fadeIn !== undefined || timeline.gapSelected) && !window.editor.readOnly
                onClicked: timeline.removeSelected(true)
            }
            Tool {
                objectName: "addText"
                text: qsTr("Text")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Add five seconds of text at the playhead")
                enabled: window.editor.open && !window.editor.readOnly
                onClicked: timeline.type()
            }
            Tool {
                objectName: "addCover"
                text: qsTr("Blur")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Hide a part of the picture for five seconds from the playhead on")
                enabled: window.editor.open && !window.editor.readOnly
                onClicked: timeline.addCover()
            }
            Tool {
                text: qsTr("Marker")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Add or remove a marker at the playhead (M). Ctrl+Left and Ctrl+Right go from one to the next")
                enabled: window.editor.open && !window.editor.readOnly
                onClicked: timeline.toggleMarker()
            }
            Tool {
                text: qsTr("Add track")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Add a video track above the others")
                enabled: window.editor.open && !window.editor.readOnly
                onClicked: window.editor.addTrack(true)
            }
            ToolSeparator {}
            Tool {
                text: player.playing ? qsTr("Pause") : qsTr("Play")
                enabled: window.editor.open
                onClicked: player.toggle()
            }
            Item { Layout.fillWidth: true }
        }
    }

    // The files of the project. A small window has no room for it.
    ColumnLayout {
        id: media
        objectName: "media"
        anchors { left: parent.left; top: parent.top; bottom: editing.top }
        readonly property real most: window.width - placing.width - 320 // the picture keeps this much
        width: visible ? Math.max(120, Math.min(most, panels.media)) : 0
        visible: window.editor.open && window.width >= 1000
        spacing: 0
        Label { text: qsTr("Media"); color: "#aebacd"; Layout.margins: 8 }
        ListView {
            id: mediaList
            objectName: "mediaList"
            function add(file) { window.editor.addMedia(file, timeline.playhead); }
            Layout.fillWidth: true
            Layout.fillHeight: true
            Layout.rightMargin: 7 // the grip
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            activeFocusOnTab: true
            model: window.editor.media
            ScrollBar.vertical: ScrollBar {}
            Keys.onReturnPressed: if (currentItem && importFiles.allowed && !currentItem.modelData.missing) add(currentItem.modelData.file)
            Keys.onEscapePressed: timeline.forceActiveFocus()
            delegate: ItemDelegate {
                id: medium
                required property var modelData
                required property int index
                width: ListView.view.width
                height: 44
                topPadding: 0
                bottomPadding: 0
                leftPadding: 8
                rightPadding: 34
                highlighted: ListView.isCurrentItem && ListView.view.activeFocus
                focusPolicy: Qt.NoFocus // Space plays
                text: modelData.missing ? qsTr("%1 (missing)").arg(modelData.name) : modelData.name
                contentItem: RowLayout {
                    spacing: 8
                    Rectangle {
                        Layout.preferredWidth: 58
                        Layout.preferredHeight: 33
                        color: "#20262e"
                        Label {
                            anchors.centerIn: parent
                            text: "♪"
                            font.pixelSize: 16
                            color: "#4fb3a5"
                            visible: /\.(wav|mp3|m4a|aac|flac|ogg|opus)$/i.test(medium.modelData.name)
                        }
                        Thumbnail { anchors.fill: parent; timeline: window.tracks; file: medium.modelData.file }
                    }
                    Label { Layout.fillWidth: true; text: medium.text; elide: Text.ElideMiddle; color: medium.modelData.missing ? "#ffb363" : "#f1f4f7" }
                }
                background: Rectangle { color: medium.hovered || medium.highlighted ? "#2a323c" : "transparent" }
                ToolTip.visible: hovered
                ToolTip.delay: 600
                ToolTip.text: modelData.file
                onDoubleClicked: if (put.enabled) mediaList.add(modelData.file)
                Tool {
                    id: put
                    objectName: "put" + medium.index
                    anchors { right: parent.right; rightMargin: 4; verticalCenter: parent.verticalCenter }
                    height: 24
                    text: "+"
                    enabled: importFiles.allowed && !medium.modelData.missing
                    Accessible.name: qsTr("Add %1 at the playhead").arg(medium.modelData.name)
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Add at the playhead")
                    onClicked: mediaList.add(medium.modelData.file)
                }
            }
        }
    }

    Rectangle {
        anchors { left: media.right; right: placing.left; top: parent.top; bottom: editing.top }
        visible: window.editor.open
        color: "#000000"
        Rectangle {
            id: missingBar
            objectName: "missing"
            anchors { left: parent.left; right: meter.left; top: parent.top }
            height: visible ? lost.implicitHeight + 12 : 0
            visible: window.editor.missing.length > 0
            color: "#4a3a20"
            RowLayout {
                id: lost
                anchors { left: parent.left; right: parent.right; verticalCenter: parent.verticalCenter; margins: 8 }
                Label {
                    Layout.fillWidth: true
                    elide: Text.ElideRight
                    text: window.editor.missing.length === 1 ? qsTr("Missing: %1").arg(window.editor.missing[0])
                                                             : qsTr("%1 missing files: %2").arg(window.editor.missing.length).arg(window.editor.missing.join(", "))
                }
                Tool { text: qsTr("Search a folder…"); enabled: !window.editor.importing && !window.editor.readOnly; onClicked: mediaFolder.open() }
                Tool {
                    text: qsTr("Replace…")
                    enabled: !window.editor.importing && !window.editor.readOnly
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Choose the file that replaces %1").arg(window.editor.missing[0] ?? "")
                    onClicked: mediaFile.open()
                }
            }
        }
        Preview {
            id: preview
            anchors { left: parent.left; right: meter.left; top: missingBar.bottom; bottom: parent.bottom }
            editor: window.editor
            frame: timeline.playhead
            playing: player.playing
            timeline: timeline
            clip: true
            Accessible.role: Accessible.Graphic
            Accessible.name: qsTr("Picture at the playhead")

            // Outline of the selected picture. Dragging it moves the picture, and a
            // corner changes its size around its centre. The release is one edit.
            Item {
                id: outline
                objectName: "outline"
                readonly property var place: timeline.placement
                property point moved: Qt.point(0, 0) // while dragging, in pixels
                property real factor: 1
                property point grown: Qt.point(0, 0) // of a cover, whose corners are free
                readonly property var cover: timeline.cover
                readonly property bool covers: cover.width !== undefined
                readonly property real wide: covers ? preview.fitted.width * cover.width / 100 + grown.x : preview.fitted.width * (place.scale ?? 100) / 100 * factor
                readonly property real tall: covers ? preview.fitted.height * cover.height / 100 + grown.y : preview.fitted.height * (place.scale ?? 100) / 100 * factor
                readonly property real middleX: preview.canvas.x + preview.canvas.width * (0.5 + (place.x ?? 0) / 100) + moved.x
                readonly property real middleY: preview.canvas.y + preview.canvas.height * (0.5 + (place.y ?? 0) / 100) + moved.y
                function finish() {
                    const x = (place.x ?? 0) + 100 * moved.x / preview.canvas.width;
                    const y = (place.y ?? 0) + 100 * moved.y / preview.canvas.height;
                    const scale = Math.max(0.1, Math.min(10000, (place.scale ?? 100) * factor));
                    const width = 100 * wide / preview.canvas.width, height = 100 * tall / preview.canvas.height;
                    const resized = grown.x !== 0 || grown.y !== 0;
                    moved = grown = Qt.point(0, 0);
                    factor = 1;
                    if (resized) timeline.coverAt(x, y, width, height);
                    else timeline.placeAt(x, y, scale);
                }
                visible: preview.fitted.width > 0 && place.x !== undefined && !player.playing && !window.editor.readOnly
                x: middleX - wide / 2 + wide * (place.left ?? 0) / 100
                y: middleY - tall / 2 + tall * (place.top ?? 0) / 100
                width: wide * (1 - ((place.left ?? 0) + (place.right ?? 0)) / 100)
                height: tall * (1 - ((place.top ?? 0) + (place.bottom ?? 0)) / 100)
                Rectangle { anchors.fill: parent; color: "transparent"; border { color: "#ffb363"; width: 1 } }
                MouseArea {
                    property point from
                    property bool dragging: false
                    anchors.fill: parent
                    cursorShape: Qt.SizeAllCursor
                    preventStealing: true
                    onPressed: mouse => { from = mapToItem(preview, mouse.x, mouse.y); dragging = false; }
                    onPositionChanged: mouse => {
                        const at = mapToItem(preview, mouse.x, mouse.y);
                        let x = at.x - from.x, y = at.y - from.y;
                        // A click that shakes a little is not a move.
                        if (!dragging && Math.abs(x) < Application.styleHints.startDragDistance && Math.abs(y) < Application.styleHints.startDragDistance) return;
                        dragging = true;
                        // The middle of the canvas attracts the picture.
                        const toX = -preview.canvas.width * (outline.place.x ?? 0) / 100, toY = -preview.canvas.height * (outline.place.y ?? 0) / 100;
                        if (Math.abs(x - toX) < 6) x = toX;
                        if (Math.abs(y - toY) < 6) y = toY;
                        outline.moved = Qt.point(x, y);
                    }
                    onReleased: if (dragging) outline.finish()
                    onCanceled: outline.moved = Qt.point(0, 0)
                }
                Repeater {
                    model: 4
                    Rectangle {
                        required property int index
                        objectName: "corner" + index
                        // Inside the preview, also when the picture is larger.
                        x: Math.max(-outline.x, Math.min(preview.width - outline.x - width, (index % 2 ? outline.width : 0) - width / 2))
                        y: Math.max(-outline.y, Math.min(preview.height - outline.y - height, (index > 1 ? outline.height : 0) - height / 2))
                        width: 10
                        height: 10
                        color: "#ffb363"
                        MouseArea {
                            property real from
                            property point start
                            function reach(mouse) {
                                const at = mapToItem(preview, mouse.x, mouse.y);
                                return Math.max(1, Math.hypot(at.x - outline.middleX, at.y - outline.middleY));
                            }
                            anchors { fill: parent; margins: -4 }
                            cursorShape: index % 3 ? Qt.SizeBDiagCursor : Qt.SizeFDiagCursor
                            preventStealing: true
                            onPressed: mouse => { from = reach(mouse); start = mapToItem(preview, mouse.x, mouse.y); }
                            onPositionChanged: mouse => {
                                if (!outline.covers) {
                                    outline.factor = reach(mouse) / from;
                                    return;
                                }
                                // The opposite corner stays.
                                const at = mapToItem(preview, mouse.x, mouse.y), right = index % 2 ? 1 : -1, down = index > 1 ? 1 : -1;
                                const x = Math.max(8 - (outline.wide - outline.grown.x), right * (at.x - start.x));
                                const y = Math.max(8 - (outline.tall - outline.grown.y), down * (at.y - start.y));
                                outline.grown = Qt.point(x, y);
                                outline.moved = Qt.point(right * x / 2, down * y / 2);
                            }
                            onReleased: outline.finish()
                            onCanceled: { outline.factor = 1; outline.moved = outline.grown = Qt.point(0, 0); }
                        }
                    }
                }
            }
        }
        Label {
            anchors.centerIn: parent
            width: parent.width - 32
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: preview.message
            color: "#aebacd"
        }
        // How bright the picture is, on top of it. V shows and hides it.
        Rectangle {
            id: scope
            objectName: "scope"
            property bool asked: false
            anchors { right: meter.left; bottom: parent.bottom; margins: 6 }
            width: Math.min(270, meter.x - 12)
            height: Math.min(110, parent.height / 2)
            visible: asked && window.editor.open
            color: "#d014181e"
            radius: 3
            HoverHandler { id: overScope }
            ToolTip.visible: overScope.hovered
            ToolTip.delay: 600
            ToolTip.text: qsTr("Dark values are at the left and bright ones at the right. Details are lost where the picture is all black or all white")
            Histogram {
                id: histogram
                objectName: "histogram"
                source: preview
                anchors { left: parent.left; right: parent.right; top: parent.top; bottom: ends.top; margins: 6; bottomMargin: 2 }
                Accessible.role: Accessible.Graphic
                Accessible.name: qsTr("Histogram")
                Accessible.description: ends.words
            }
            RowLayout {
                id: ends
                readonly property string words: blacks.text + ", " + whites.text
                anchors { left: parent.left; right: parent.right; bottom: parent.bottom; leftMargin: 6; rightMargin: 6; bottomMargin: 2 }
                Label { id: blacks; objectName: "blacks"; text: qsTr("Black %1 %").arg(Math.round(histogram.black)); font.pixelSize: 11; color: "#aebacd"; Layout.fillWidth: true }
                Label { id: whites; objectName: "whites"; text: qsTr("White %1 %").arg(Math.round(histogram.white)); font.pixelSize: 11; color: histogram.white >= 1 ? "#ffb363" : "#aebacd" }
            }
        }
        // Left and right from -48 dB to full scale. The lamp above them is on when
        // loud sound had to be lowered.
        Item {
            id: meter
            objectName: "meter"
            anchors { right: parent.right; top: parent.top; bottom: parent.bottom; margins: 3 }
            width: 14
            Accessible.role: Accessible.Indicator
            Accessible.name: player.limited ? qsTr("Sound level, too loud and lowered") : qsTr("Sound level")
            HoverHandler { id: overMeter }
            ToolTip.visible: overMeter.hovered
            ToolTip.text: player.limited ? qsTr("Too loud. The sound was lowered to avoid distortion") : qsTr("Sound level, from -48 dB to full scale")
            Rectangle { width: parent.width; height: 5; color: player.limited ? "#ff6b5e" : "#20262e" }
            Repeater {
                model: [player.left, player.right]
                Rectangle {
                    id: bar
                    required property int index
                    required property real modelData
                    x: index * 8
                    y: 7
                    width: 6
                    height: meter.height - 7
                    color: "#20262e"
                    Rectangle {
                        anchors.bottom: parent.bottom
                        width: parent.width
                        height: bar.modelData > 0 ? parent.height * Math.max(0, Math.min(1, 1 + 20 * Math.log10(bar.modelData) / 48)) : 0
                        color: bar.modelData > 0.7 ? "#ffb363" : "#4fb3a5"
                    }
                }
            }
        }
    }

    // Values of the selected clip. Always there, so that a
    // selection does not resize the preview.
    ScrollView {
        id: placing
        anchors { right: parent.right; top: parent.top; bottom: editing.top }
        readonly property real most: Math.min(480, window.width - 320 - (media.visible ? 120 : 0))
        width: Math.max(240, Math.min(most, panels.fields))
        visible: window.editor.open
        readonly property var values: Object.assign({}, timeline.placement, timeline.levels, timeline.cover, timeline.grade)
        readonly property bool text: timeline.text.clip !== undefined
        readonly property bool cover: values.width !== undefined
        readonly property bool file: !text && !cover // shows or plays one
        enabled: values.fadeIn !== undefined && !window.editor.readOnly
        contentWidth: availableWidth
        Keys.onEscapePressed: timeline.forceActiveFocus()
        GridLayout {
            columns: 2
            columnSpacing: 8
            rowSpacing: 2
            width: placing.availableWidth
            Label {
                Layout.columnSpan: 2
                Layout.margins: 8
                text: timeline.selection.several ? qsTr("%1 clips. Values of the last one").arg(timeline.selection.count) : placing.enabled ? (placing.text ? qsTr("Selected text") : placing.cover ? qsTr("Selected blur") : placing.values.volume === undefined ? qsTr("Selected picture") : qsTr("Selected sound")) : qsTr("Select a clip")
                color: "#aebacd"
            }
            TextArea {
                id: content
                objectName: "content"
                property var clip // the one that the words belong to
                function keep() {
                    pause.stop();
                    timeline.write(clip ?? 0, text);
                }
                function show() {
                    if (pause.running && clip === timeline.text.clip) return; // still typing
                    if (pause.running) keep();
                    clip = timeline.text.clip;
                    const stored = timeline.text.content ?? "";
                    if (text !== stored && (text !== "" || !activeFocus)) text = stored;
                    pause.stop();
                }
                Layout.columnSpan: 2
                Layout.fillWidth: true
                Layout.leftMargin: 8
                Layout.rightMargin: 16
                visible: placing.text
                wrapMode: TextArea.Wrap
                textFormat: TextArea.PlainText
                selectByMouse: true
                Accessible.name: qsTr("Words of the text")
                background: Rectangle { color: "#20262e"; border { color: content.activeFocus ? "#65c7ff" : "#4a5665"; width: 1 } }
                // A pause in the typing is one edit.
                onTextChanged: if (activeFocus) pause.restart()
                onActiveFocusChanged: if (!activeFocus) { keep(); show(); }
                Keys.onEscapePressed: timeline.forceActiveFocus()
                Timer { id: pause; interval: 300; onTriggered: content.keep() }
                Connections {
                    target: timeline
                    function onSelectionChanged() { content.show(); }
                }
            }
            RowLayout {
                visible: placing.text
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                Label { text: qsTr("Letters (%)"); Layout.preferredWidth: 92 }
                SpinBox {
                    id: letters
                    objectName: "letters"
                    Layout.preferredWidth: 122
                    Layout.preferredHeight: 28
                    editable: true
                    from: 1
                    to: 1000
                    stepSize: 5
                    value: Math.round((timeline.text.size ?? 8) * 10)
                    textFromValue: (value, locale) => Number(value / 10).toLocaleString(locale, "f", 1)
                    valueFromText: (text, locale) => Math.round(Number.fromLocaleString(locale, text) * 10)
                    validator: DoubleValidator { decimals: 1; notation: DoubleValidator.StandardNotation }
                    onValueModified: timeline.setText("size", value / 10)
                    Accessible.name: qsTr("Size of the letters, in percent of the height")
                    Connections {
                        target: letters.contentItem
                        function onAccepted() { timeline.forceActiveFocus(); }
                    }
                }
            }
            RowLayout {
                visible: placing.text
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                Label { text: qsTr("Font"); Layout.preferredWidth: 92 }
                ComboBox {
                    id: families
                    objectName: "font"
                    readonly property string stored: timeline.text.font ?? ""
                    Layout.preferredWidth: 122
                    Layout.preferredHeight: 28
                    model: Qt.fontFamilies()
                    currentIndex: model.indexOf(stored)
                    displayText: currentIndex < 0 && stored !== "" ? qsTr("%1 (missing)").arg(stored) : stored
                    Accessible.name: qsTr("Font of the letters")
                    popup.width: 260
                    delegate: ItemDelegate {
                        required property string modelData
                        required property int index
                        width: ListView.view.width
                        height: 30
                        text: modelData
                        font { family: modelData; pixelSize: 15 }
                        highlighted: families.highlightedIndex === index
                    }
                    onActivated: index => { timeline.setText("font", model[index]); currentIndex = Qt.binding(() => model.indexOf(stored)); }
                }
            }
            CheckBox {
                objectName: "bold"
                visible: placing.text
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Bold")
                checked: timeline.text.bold ?? false
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState
                onClicked: timeline.setText("bold", !timeline.text.bold)
            }
            Shade { field: "color"; label: qsTr("Color"); hint: qsTr("Color of the letters") }
            RowLayout {
                visible: placing.text
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                Label { text: qsTr("Outline (%)"); Layout.preferredWidth: 92 }
                SpinBox {
                    id: edge
                    objectName: "letterEdge"
                    Layout.preferredWidth: 122
                    Layout.preferredHeight: 28
                    editable: true
                    from: 0
                    to: 50
                    value: Math.round(timeline.text.outline ?? 0)
                    onValueModified: timeline.setText("outline", value)
                    Accessible.name: qsTr("Width of the outline, in percent of the letters")
                    Connections {
                        target: edge.contentItem
                        function onAccepted() { timeline.forceActiveFocus(); }
                    }
                }
            }
            Shade { field: "outlineColor"; label: qsTr("Outline color"); hint: qsTr("Color of the outline"); enabled: (timeline.text.outline ?? 0) > 0 }
            CheckBox {
                objectName: "darkBox"
                visible: placing.text
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Dark background")
                checked: timeline.text.box ?? false
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState
                onClicked: timeline.setText("box", !timeline.text.box)
            }
            Tool {
                objectName: "styleTrack"
                visible: placing.text
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                text: qsTr("Same look for the track")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Give every text on this track the font, size, colors, background and place of this one")
                onClicked: timeline.styleTrack()
            }
            Repeater {
                model: [
                    { field: "volume", label: qsTr("Volume (%)"), from: 0, to: 1000 },
                    { field: "here", label: qsTr("At playhead (%)"), from: 0, to: 1000, hint: qsTr("The volume of this moment, on top of the volume of the clip. It changes evenly from one point to the next") },
                    { field: "balance", label: qsTr("Balance (%)"), from: -100, to: 100, hint: qsTr("-100 is the left side only, 100 the right side only") },
                    { field: "lowCut", label: qsTr("Low cut (Hz)"), from: 0, to: 500, step: 100, hint: qsTr("Removes rumble below this frequency from every part of this recording on the track. 80 suits most voices, 0 is off") },
                    { field: "denoise", label: qsTr("Less noise (dB)"), from: 0, to: 40, step: 30, hint: qsTr("For voices. Lowers a fan or hiss that is always there, in every part of this recording on the track. Start with 12, 0 is off") },
                    { field: "bass", label: qsTr("Bass (dB)"), from: -12, to: 12, hint: qsTr("Below 200 Hz, in every part of this recording on the track. Lower it for a voice too close to the microphone, 0 changes nothing") },
                    { field: "clarity", label: qsTr("Clarity (dB)"), from: -12, to: 12, hint: qsTr("From 1000 to 5000 Hz, in every part of this recording on the track. Raise it by 3 for a dull voice, 0 changes nothing") },
                    { field: "treble", label: qsTr("Treble (dB)"), from: -12, to: 12, hint: qsTr("Above 5000 Hz, in every part of this recording on the track. Lower it for a sharp s, 0 changes nothing") },
                    { field: "even", label: qsTr("Even level (%)"), from: 0, to: 100, step: 100, hint: qsTr("Raises quiet words and lowers loud ones, in every part of this recording on the track. Start with 50, 0 is off") },
                    { field: "under", label: qsTr("Lower under (dB)"), from: 0, to: 40, step: 30, hint: qsTr("For music. It plays this much lower while a sound without this is heard, and comes back in longer pauses. 12 suits most music, 0 is off") },
                    { field: "speed", label: qsTr("Speed (%)"), from: 10, to: 1000 },
                    { field: "held", label: qsTr("Stands still (s)"), from: 0.1, to: 3600, hint: qsTr("How long this picture is shown. What follows on the track moves") },
                    { field: "fadeIn", label: qsTr("Fade in (s)"), from: 0, to: 3600, step: 1 },
                    { field: "fadeOut", label: qsTr("Fade out (s)"), from: 0, to: 3600, step: 1 },
                    { field: "crossfade", label: qsTr("Crossfade (s)"), from: 0, to: 3600, step: 1 },
                    { field: "blur", label: qsTr("Strength (%)"), from: 0.1, to: 50 },
                    { field: "width", label: qsTr("Width (%)"), from: 0.1, to: 200 },
                    { field: "height", label: qsTr("Height (%)"), from: 0.1, to: 200 },
                    { field: "x", label: qsTr("Horizontal (%)"), from: -10000, to: 10000 },
                    { field: "y", label: qsTr("Vertical (%)"), from: -10000, to: 10000 },
                    { field: "scale", label: qsTr("Scale (%)"), from: 0.1, to: 10000 },
                    { field: "opacity", label: qsTr("Opacity (%)"), from: 0, to: 100 },
                    { field: "brightness", label: qsTr("Brightness (%)"), from: -100, to: 100, step: 50, hint: qsTr("Lighter or darker, without losing black and white, in every part of this recording on the track. 0 changes nothing") },
                    { field: "shadows", label: qsTr("Dark parts (%)"), from: -100, to: 100, step: 50, hint: qsTr("Lighter or darker shadows, in every part of this recording on the track. Raise it to see more of a dark game, 0 changes nothing") },
                    { field: "highlights", label: qsTr("Light parts (%)"), from: -100, to: 100, step: 50, hint: qsTr("Lighter or darker sky and lamps, in every part of this recording on the track. 0 changes nothing") },
                    { field: "contrast", label: qsTr("Contrast (%)"), from: -100, to: 100, step: 50, hint: qsTr("More or less difference between dark and light, in every part of this recording on the track. 0 changes nothing") },
                    { field: "saturation", label: qsTr("Saturation (%)"), from: -100, to: 100, step: 50, hint: qsTr("Stronger or weaker colors, -100 is gray, in every part of this recording on the track. 0 changes nothing") },
                    { field: "warmth", label: qsTr("Warmth (%)"), from: -100, to: 100, step: 50, hint: qsTr("More orange or more blue, in every part of this recording on the track. 0 changes nothing") },
                    { field: "noGreen", label: qsTr("No green (%)"), from: 0, to: 100, step: 50, hint: qsTr("Makes a green screen transparent, in every part of this recording on the track. Start with 50. Green clothes go too, 0 is off") },
                    { field: "noBlue", label: qsTr("No blue (%)"), from: 0, to: 100, step: 50, hint: qsTr("Makes a blue screen transparent, in every part of this recording on the track. Start with 50. Blue clothes go too, 0 is off") },
                    { field: "left", label: qsTr("Crop left (%)"), from: 0, to: 99.9 },
                    { field: "right", label: qsTr("Crop right (%)"), from: 0, to: 99.9 },
                    { field: "top", label: qsTr("Crop top (%)"), from: 0, to: 99.9 },
                    { field: "bottom", label: qsTr("Crop bottom (%)"), from: 0, to: 99.9 }
                ]
                RowLayout {
                    id: line
                    required property var modelData
                    Layout.columnSpan: 2
                    Layout.leftMargin: 8
                    // Only what the selected clip has.
                    visible: (placing.file || modelData.field !== "speed") && placing.values[modelData.field] !== undefined && !(modelData.field === "blur" && placing.values.blur === 0)
                             || (placing.values.fadeIn === undefined && !["volume", "here", "balance", "lowCut", "denoise", "bass", "clarity", "treble", "even", "under", "held", "blur", "width", "height"].includes(modelData.field))
                    Label { text: line.modelData.label; Layout.preferredWidth: 92; opacity: placing.enabled ? 1 : 0.4 }
                    SpinBox {
                        id: box
                        objectName: line.modelData.field
                        Layout.preferredWidth: 122
                        Layout.preferredHeight: 28
                        editable: true
                        ToolTip.visible: hovered && line.modelData.hint !== undefined
                        ToolTip.text: line.modelData.hint ?? ""
                        // Tenths, because a SpinBox only holds integers.
                        from: Math.round(line.modelData.from * 10)
                        to: Math.round(line.modelData.to * 10)
                        stepSize: line.modelData.step ?? 10
                        value: Math.round((placing.values[line.modelData.field] ?? 0) * 10)
                        textFromValue: (value, locale) => Number(value / 10).toLocaleString(locale, "f", 1)
                        valueFromText: (text, locale) => Math.round(Number.fromLocaleString(locale, text) * 10)
                        validator: DoubleValidator { decimals: 1; notation: DoubleValidator.StandardNotation }
                        onValueModified: line.modelData.field in timeline.levels ? timeline.setLevel(line.modelData.field, value / 10)
                                         : line.modelData.field in timeline.grade ? timeline.setGrade(line.modelData.field, value / 10)
                                         : line.modelData.field in timeline.cover ? timeline.setCover(line.modelData.field, value / 10)
                                                                                : timeline.place(line.modelData.field, value / 10)
                        Accessible.name: line.modelData.label
                        // Enter ends the typing, so that Ctrl+Z and Space work on the edit again.
                        Connections {
                            target: box.contentItem
                            function onAccepted() { timeline.forceActiveFocus(); }
                        }
                    }
                }
            }
            RowLayout {
                visible: timeline.blend >= 0
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                Label { text: qsTr("Blend"); Layout.preferredWidth: 92; opacity: placing.enabled ? 1 : 0.4 }
                ComboBox {
                    id: blend
                    objectName: "blend"
                    Layout.preferredWidth: 122
                    Layout.preferredHeight: 28
                    enabled: placing.enabled
                    // In the order of Blend.
                    model: [qsTr("Normal"), qsTr("Screen"), qsTr("Add"), qsTr("Multiply"), qsTr("Overlay")]
                    currentIndex: timeline.blend
                    ToolTip.visible: hovered && !popup.visible
                    ToolTip.text: qsTr("How this picture meets the tracks below. Screen and Add hide its black, for fire, smoke and light. Multiply hides its white, for a drawing on paper. Overlay adds contrast, for a texture")
                    Accessible.name: qsTr("How this picture meets the tracks below")
                    // A choice ends the binding above.
                    onActivated: index => { timeline.blend = index; currentIndex = Qt.binding(() => timeline.blend); timeline.forceActiveFocus(); }
                }
            }
            Label {
                objectName: "loudness"
                visible: placing.values.volume !== undefined
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                Layout.topMargin: 4
                text: placing.values.loudness === undefined ? qsTr("Loudness: not known") : qsTr("Loudness: %1 LUFS").arg(Number(placing.values.loudness).toLocaleString(Qt.locale(), "f", 1))
            }
            RowLayout {
                visible: placing.values.volume !== undefined
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                ComboBox {
                    id: target
                    objectName: "target"
                    Layout.preferredWidth: 160
                    Layout.preferredHeight: 28
                    textRole: "text"
                    valueRole: "value"
                    model: [{ text: qsTr("Online video, -14"), value: -14 }, { text: qsTr("Podcast, -16"), value: -16 }, { text: qsTr("Television, -23"), value: -23 }]
                    Accessible.name: qsTr("Wanted loudness")
                }
                Tool {
                    objectName: "setLoudness"
                    text: qsTr("Set")
                    enabled: placing.enabled && placing.values.loudness !== undefined
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Give every part of this recording on the track the volume that reaches this loudness")
                    onClicked: timeline.setLoudness(target.currentValue)
                }
            }
            CheckBox {
                objectName: "solid"
                visible: placing.cover
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Plain black")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("The safe choice for passwords and names. A weak blur can sometimes be read")
                checked: placing.values.blur === 0
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState
                onClicked: timeline.setCover("blur", placing.values.blur === 0 ? 5 : 0)
            }
            CheckBox {
                objectName: "keepPitch"
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Keep the pitch")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("A faster voice does not sound higher, and a slower one not deeper")
                visible: placing.values.keepPitch !== undefined
                enabled: placing.enabled
                checked: placing.values.keepPitch ?? false
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState // stays as stored until the edit is done
                onClicked: timeline.setKeepPitch(!checked)
            }
            CheckBox {
                objectName: "reversed"
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Play backwards")
                visible: placing.file && placing.values.held === undefined
                enabled: placing.enabled
                checked: placing.values.reversed ?? false
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState // stays as stored until the edit is done
                onClicked: timeline.setReversed(!placing.values.reversed)
            }
            CheckBox {
                objectName: "varying"
                visible: timeline.line.points !== undefined
                enabled: placing.enabled && (timeline.line.inside ?? false)
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Volume over time")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Adds a volume at the playhead. Each change of it then belongs to one moment")
                checked: (timeline.line.points ?? 0) > 0
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState // stays as stored until the edit is done
                onClicked: timeline.setVarying(!checked)
            }
            CheckBox {
                objectName: "moving"
                visible: timeline.path.points !== undefined
                enabled: placing.enabled && (timeline.path.inside ?? false)
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Move over time")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Each change of place or size then belongs to the playhead, and the clip moves from one to the next")
                checked: (timeline.path.points ?? 0) > 0
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState // stays as stored until the edit is done
                onClicked: timeline.setMoving(!checked)
            }
            RowLayout {
                visible: (timeline.path.points ?? timeline.line.points ?? 0) > 0
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                Tool {
                    objectName: "pointBefore"
                    text: "‹"
                    Accessible.name: qsTr("Previous point")
                    ToolTip.visible: hovered
                    ToolTip.text: Accessible.name
                    onClicked: timeline.goToPoint(-1)
                }
                Tool {
                    objectName: "pointAfter"
                    text: "›"
                    Accessible.name: qsTr("Next point")
                    ToolTip.visible: hovered
                    ToolTip.text: Accessible.name
                    onClicked: timeline.goToPoint(1)
                }
                Tool {
                    objectName: "removePoint"
                    text: qsTr("Remove point")
                    enabled: placing.enabled && (timeline.path.here ?? timeline.line.here ?? false)
                    onClicked: timeline.removePoint()
                }
            }
            CheckBox {
                objectName: "smooth"
                visible: (timeline.path.points ?? 0) > 0
                enabled: placing.enabled
                Layout.columnSpan: 2
                Layout.leftMargin: 4
                text: qsTr("Start and stop gently")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Slows down before each point and speeds up after it")
                checked: timeline.path.smooth ?? false
                focusPolicy: Qt.TabFocus
                nextCheckState: () => checkState // stays as stored until the edit is done
                onClicked: timeline.setSmooth(!checked)
            }
            RowLayout {
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                visible: placing.file && placing.values.x !== undefined
                enabled: preview.fitted.width > 0 // the playhead is on the clip
                Tool {
                    objectName: "fit"
                    text: qsTr("Fit")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Show all of the picture that is left after its crop")
                    onClicked: preview.fit(false)
                }
                Tool {
                    objectName: "fill"
                    text: qsTr("Fill")
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Enlarge the picture until it covers the whole canvas")
                    onClicked: preview.fit(true)
                }
            }
            Tool {
                objectName: "placeParts"
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                visible: placing.file && placing.values.x !== undefined
                text: qsTr("Same place for the recording")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Give every part of this recording on the track the place, size, crop, opacity and movement of this one")
                onClicked: timeline.placeParts()
            }
            Tool {
                objectName: "silences"
                Layout.columnSpan: 2
                Layout.leftMargin: 8
                text: qsTr("Cut silences…")
                visible: placing.file
                enabled: placing.enabled
                onClicked: silences.open()
            }
            Tool {
                Layout.columnSpan: 2
                Layout.margins: 8
                text: qsTr("Reset")
                enabled: placing.enabled
                onClicked: timeline.resetSelected()
            }
        }
    }

    RowLayout {
        id: editing
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        // Room for every track, up to 60 % of the window. More of them scroll.
        readonly property real least: Math.min(parent.height * 0.6, 40 + timeline.trackNames.length * timeline.rowHeight)
        readonly property real most: parent.height * 0.75
        height: Math.max(least, Math.min(most, panels.tracks || Math.max(172, least)))
        spacing: 0
        visible: window.editor.open
        Column {
            Layout.preferredWidth: 108
            Layout.alignment: Qt.AlignTop
            Keys.onEscapePressed: timeline.forceActiveFocus()
            Label {
                objectName: "time"
                width: 108
                height: 28
                leftPadding: 8
                verticalAlignment: Text.AlignVCenter
                // Rounded first, because 59.9996 seconds are one minute.
                readonly property int thousandths: Math.round(timeline.seconds * 1000)
                text: Math.floor(thousandths / 60000) + ":" + (thousandths % 60000 / 1000).toFixed(3).padStart(6, "0")
                font.family: "Consolas"
                Accessible.name: qsTr("Playhead at %1, frame %2").arg(text).arg(timeline.playhead)
                HoverHandler { id: overTime; cursorShape: Qt.IBeamCursor }
                TapHandler { onTapped: wanted.edit() }
                ToolTip.visible: overTime.hovered && !wanted.visible
                ToolTip.text: qsTr("frame %1. Click or press G to go to a time").arg(timeline.playhead)
                TextField {
                    id: wanted
                    objectName: "wantedTime"
                    function edit() {
                        text = parent.text;
                        visible = true;
                        forceActiveFocus();
                        selectAll();
                    }
                    function finish() {
                        visible = false;
                        timeline.forceActiveFocus();
                    }
                    visible: false
                    anchors.fill: parent
                    leftPadding: 8
                    topPadding: 0
                    bottomPadding: 0
                    font.family: "Consolas"
                    maximumLength: 20
                    Accessible.name: qsTr("Go to a time")
                    onAccepted: timeline.goToTime(text) ? finish() : selectAll()
                    onActiveFocusChanged: if (!activeFocus) visible = false
                    Keys.onEscapePressed: finish()
                }
            }
            // The names scroll with their tracks.
            Item {
                objectName: "heads"
                width: 108
                height: editing.height - 28
                clip: true
                Column {
                    y: -timeline.scroll
                    Repeater {
                        // A number, so that an edit does not create the buttons again.
                        model: timeline.trackNames.length
                        Row {
                            id: head
                            required property int index
                            readonly property string name: timeline.trackNames[index] ?? ""
                            readonly property var state: timeline.trackStates[index] ?? ({})
                            height: timeline.rowHeight
                            spacing: 2
                            Label {
                                width: 34
                                height: parent.height
                                text: head.name
                                horizontalAlignment: Text.AlignHCenter
                                verticalAlignment: Text.AlignVCenter
                            }
                            Repeater {
                                model: ["muted", "solo", "locked"]
                                Button {
                                    id: button
                                    required property string modelData
                                    readonly property bool on: head.state[modelData] ?? false
                                    readonly property string purpose: (modelData === "locked" ? qsTr("Lock %1")
                                        : modelData === "muted" ? (head.state.picture ? qsTr("Hide %1") : qsTr("Mute %1"))
                                        : head.state.picture ? qsTr("Show only %1") : qsTr("Play only %1")).arg(head.name)
                                    objectName: modelData + head.index
                                    anchors.verticalCenter: parent.verticalCenter
                                    width: 22
                                    height: 24
                                    padding: 0
                                    focusPolicy: Qt.TabFocus
                                    enabled: !window.editor.readOnly
                                    onClicked: timeline.toggleTrack(head.index, modelData)
                                    onVisualFocusChanged: if (visualFocus) timeline.reveal(head.index)
                                    contentItem: Label {
                                        text: button.modelData[0].toUpperCase()
                                        color: button.on ? "#17191d" : "#aebacd"
                                        horizontalAlignment: Text.AlignHCenter
                                        verticalAlignment: Text.AlignVCenter
                                    }
                                    background: Rectangle {
                                        radius: 3
                                        color: button.on ? "#ffbd66" : button.hovered ? "#3a434e" : "#2a313a"
                                        border { width: button.visualFocus ? 2 : 0; color: "#65c7ff" }
                                    }
                                    ToolTip.visible: hovered
                                    ToolTip.delay: 600
                                    ToolTip.text: purpose
                                    Accessible.name: purpose
                                    Accessible.checkable: true
                                    Accessible.checked: on
                                }
                            }
                        }
                    }
                }
                WheelHandler { onWheel: event => { timeline.scroll -= event.angleDelta.y / 120 * timeline.rowHeight; } }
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
                // The part between the marks.
                Rectangle {
                    readonly property real from: (Math.max(0, timeline.markIn) - timeline.origin) * timeline.zoom
                    readonly property real to: timeline.markOut < 0 ? ruler.width : (timeline.markOut - timeline.origin) * timeline.zoom
                    objectName: "marks"
                    visible: timeline.markIn >= 0 || timeline.markOut >= 0
                    x: Math.max(0, from)
                    width: Math.max(0, Math.min(ruler.width, to) - x)
                    height: parent.height
                    color: "#4a5665"
                }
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
                // Markers. A click goes there, and a double click names them.
                Repeater {
                    model: timeline.markers
                    Rectangle {
                        id: marker
                        required property int index
                        required property var modelData
                        objectName: "marker" + index
                        x: (modelData.frame - timeline.origin) * timeline.zoom
                        y: 12
                        visible: x > -width && x < ruler.width
                        width: Math.max(10, flag.width + 6)
                        height: 16
                        color: over.containsMouse ? "#8fd4b0" : "#65b98d"
                        Label {
                            id: flag
                            anchors { left: parent.left; leftMargin: 3; verticalCenter: parent.verticalCenter }
                            width: Math.min(implicitWidth, 120)
                            elide: Text.ElideRight
                            text: marker.modelData.name
                            textFormat: Text.PlainText
                            font.pixelSize: 11
                            color: "#17191d"
                        }
                        MouseArea {
                            id: over
                            anchors.fill: parent
                            hoverEnabled: true
                            onClicked: timeline.goTo(marker.modelData.frame)
                            onDoubleClicked: if (!window.editor.readOnly) markerName.edit(marker.modelData, marker.x)
                        }
                        ToolTip.visible: over.containsMouse
                        ToolTip.delay: 600
                        ToolTip.text: qsTr("Marker. Double-click to name it. M at its place removes it")
                        Accessible.role: Accessible.Button
                        Accessible.name: qsTr("Marker %1").arg(modelData.name)
                        Accessible.onPressAction: timeline.goTo(modelData.frame)
                    }
                }
                TextField {
                    id: markerName
                    objectName: "markerName"
                    property var frame
                    function edit(marker, at) {
                        frame = marker.frame;
                        x = Math.max(0, Math.min(at, ruler.width - width));
                        text = marker.name;
                        visible = true;
                        forceActiveFocus();
                        selectAll();
                    }
                    function finish(keep) {
                        if (!visible) return;
                        visible = false;
                        if (keep) timeline.nameMarker(frame, text);
                        timeline.forceActiveFocus();
                    }
                    visible: false
                    width: 160
                    height: parent.height
                    maximumLength: 200
                    Accessible.name: qsTr("Name of the marker")
                    onAccepted: finish(true)
                    onActiveFocusChanged: if (!activeFocus) finish(true)
                    Keys.onEscapePressed: finish(false)
                }
            }
            Timeline {
                id: timeline
                Layout.fillWidth: true
                Layout.fillHeight: true
                editor: window.editor
                playing: player.playing
                focus: true
                Accessible.role: Accessible.Pane
                Accessible.name: qsTr("Timeline")
                clip: true
                ScrollBar {
                    id: down
                    objectName: "down"
                    readonly property real all: timeline.trackNames.length * timeline.rowHeight
                    anchors { top: parent.top; right: parent.right; bottom: parent.bottom }
                    policy: ScrollBar.AlwaysOn
                    visible: all > timeline.height + 1
                    size: all > 0 ? Math.min(1, timeline.height / all) : 1
                    onPositionChanged: if (pressed) timeline.scroll = position * all
                    Binding { down.position: timeline.scroll / Math.max(1, down.all); when: !down.pressed }
                }
                function type() { addText(); content.forceActiveFocus(); content.selectAll(); }
                function offer(x, y) {
                    forceActiveFocus();
                    actions.popup(timeline, x, y);
                }
                TapHandler {
                    acceptedButtons: Qt.RightButton
                    onTapped: point => { timeline.pick(point.position.x, point.position.y); timeline.offer(point.position.x, point.position.y); }
                }
                Keys.onPressed: event => {
                    const plain = event.modifiers === Qt.NoModifier, edit = !window.editor.readOnly;
                    const far = event.modifiers & Qt.ShiftModifier ? 10 : 1;
                    if (event.key === Qt.Key_Menu || event.key === Qt.Key_F10 && event.modifiers & Qt.ShiftModifier)
                        offer(Math.max(0, Math.min(width, (playhead - origin) * zoom)), 0);
                    else if (event.modifiers & Qt.AltModifier) {
                        if (event.key === Qt.Key_Left) moveSelected(-far);
                        else if (event.key === Qt.Key_Right) moveSelected(far);
                        else if (event.key === Qt.Key_Up) moveSelectedLine(-1);
                        else if (event.key === Qt.Key_Down) moveSelectedLine(1);
                        else return;
                    }
                    else if (event.modifiers & Qt.ControlModifier && event.key === Qt.Key_A) selectFrom(event.modifiers & Qt.ShiftModifier ? playhead : 0);
                    else if (event.modifiers & Qt.ControlModifier && event.key === Qt.Key_C) copySelected();
                    else if (event.modifiers & Qt.ControlModifier && event.key === Qt.Key_X) cutSelected();
                    else if (event.modifiers & Qt.ControlModifier && event.key === Qt.Key_V) event.modifiers & Qt.ShiftModifier ? pasteSettings() : paste();
                    else if (event.modifiers & Qt.ControlModifier && event.key === Qt.Key_L) link(true);
                    else if (event.modifiers & Qt.ControlModifier && event.key === Qt.Key_U) link(false);
                    else if (event.key === Qt.Key_Up) pickLine(-1, far > 1);
                    else if (event.key === Qt.Key_Down) pickLine(1, far > 1);
                    else if (event.key === Qt.Key_PageUp) goToEdit(-1);
                    else if (event.key === Qt.Key_PageDown) goToEdit(1);
                    else if (event.key === Qt.Key_Home) goTo(0);
                    else if (event.key === Qt.Key_End) goToEnd();
                    else if (event.key === Qt.Key_Plus || event.key === Qt.Key_Equal) zoomBy(2);
                    else if (event.key === Qt.Key_Minus) zoomBy(-2);
                    else if (event.key === Qt.Key_Z && plain) zoomToFit();
                    else if (event.key === Qt.Key_Q && plain) trimToPlayhead(true);
                    else if (event.key === Qt.Key_W && plain) trimToPlayhead(false);
                    else if (event.key === Qt.Key_G && plain) wanted.edit();
                    else if (event.key === Qt.Key_E && plain) rollToPlayhead();
                    else if (event.key === Qt.Key_D && !(event.modifiers & Qt.ControlModifier)) slideSelected(-far);
                    else if (event.key === Qt.Key_F && !(event.modifiers & Qt.ControlModifier)) slideSelected(far);
                    else if (event.key === Qt.Key_X && !(event.modifiers & Qt.ControlModifier)) slipSelected(-far);
                    else if (event.key === Qt.Key_C && !(event.modifiers & Qt.ControlModifier)) slipSelected(far);
                    else if (event.key === Qt.Key_V && plain) scope.asked = !scope.asked;
                    else if (event.key === Qt.Key_T && plain && edit) type();
                    else if (event.key === Qt.Key_B && plain && edit) addCover();
                    else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && placing.enabled)
                        (placing.text ? content : placing.nextItemInFocusChain()).forceActiveFocus(Qt.TabFocusReason);
                    else if (event.key === Qt.Key_S && event.modifiers === Qt.NoModifier) splitAtPlayhead();
                    else if (event.key === Qt.Key_H && plain) freezeAtPlayhead();
                    else if (event.key === Qt.Key_Delete) removeSelected(event.modifiers & Qt.ShiftModifier);
                    else if (event.key === Qt.Key_I && event.modifiers === Qt.NoModifier) setMarkIn();
                    else if (event.key === Qt.Key_O && event.modifiers === Qt.NoModifier) setMarkOut();
                    else if (event.key === Qt.Key_Escape) clearMarks();
                    else if (event.key === Qt.Key_M && event.modifiers === Qt.NoModifier) toggleMarker();
                    else if (event.key === Qt.Key_Left && event.modifiers & Qt.ControlModifier) goToMarker(-1);
                    else if (event.key === Qt.Key_Right && event.modifiers & Qt.ControlModifier) goToMarker(1);
                    else if (event.key === Qt.Key_Left) step(event.modifiers & Qt.ShiftModifier ? -10 : -1);
                    else if (event.key === Qt.Key_Right) step(event.modifiers & Qt.ShiftModifier ? 10 : 1);
                    else return;
                    event.accepted = true;
                }
            }
        }
    }

    Grip {
        property real was
        objectName: "mediaGrip"
        anchors { right: media.right; top: media.top; bottom: media.bottom }
        visible: media.visible
        Accessible.name: qsTr("Width of the media list")
        onBegun: was = media.width
        onMoved: by => panels.media = Math.max(120, Math.min(media.most, was + by))
        onRestored: panels.media = 200
    }
    Grip {
        property real was
        objectName: "fieldsGrip"
        anchors { left: placing.left; top: placing.top; bottom: placing.bottom }
        Accessible.name: qsTr("Width of the values")
        onBegun: was = placing.width
        onMoved: by => panels.fields = Math.max(240, Math.min(placing.most, was - by))
        onRestored: panels.fields = 240
    }
    Grip {
        property real was
        objectName: "tracksGrip"
        upright: false
        anchors { left: parent.left; right: parent.right; top: editing.top }
        Accessible.name: qsTr("Height of the timeline")
        onBegun: was = editing.height
        onMoved: by => panels.tracks = Math.max(editing.least, Math.min(editing.most, was - by))
        onRestored: panels.tracks = 0
    }

    ColumnLayout {
        id: welcome
        anchors.centerIn: parent
        width: Math.min(460, parent.width - 40)
        visible: !window.editor.open
        spacing: 12
        Label {
            Layout.fillWidth: true
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: qsTr("Create or open a project, then import media or drop files here.")
            color: "#aebacd"
        }
        ListView {
            id: recentList
            objectName: "recentList"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, window.height - 220)
            visible: count > 0
            clip: true
            boundsBehavior: Flickable.StopAtBounds
            focus: true
            activeFocusOnTab: true
            model: window.editor.recent
            ScrollBar.vertical: ScrollBar {}
            Keys.onReturnPressed: if (currentItem) window.editor.openProject(currentItem.modelData.url)
            Accessible.role: Accessible.List
            Accessible.name: qsTr("Recent projects")
            delegate: ItemDelegate {
                id: project
                required property var modelData
                required property int index
                objectName: "recent" + index
                width: ListView.view.width
                height: 46
                topPadding: 6
                bottomPadding: 6
                rightPadding: 40
                highlighted: ListView.isCurrentItem && ListView.view.activeFocus
                Accessible.name: modelData.name
                contentItem: Column {
                    Label { width: parent.width; text: project.modelData.name; elide: Text.ElideRight; color: "#f1f4f7" }
                    Label { width: parent.width; text: project.modelData.folder; elide: Text.ElideMiddle; font.pixelSize: 11; color: "#aebacd" }
                }
                background: Rectangle { color: project.hovered || project.highlighted ? "#2a323c" : "#1b2027" }
                onClicked: window.editor.openProject(modelData.url)
                Tool {
                    objectName: "forget" + project.index
                    anchors { right: parent.right; rightMargin: 8; verticalCenter: parent.verticalCenter }
                    height: 24
                    text: "×"
                    Accessible.name: qsTr("Take %1 off the list").arg(project.modelData.name)
                    ToolTip.visible: hovered
                    ToolTip.text: qsTr("Take it off this list. The project stays")
                    onClicked: window.editor.forgetRecent(project.modelData.folder)
                }
            }
        }
    }

    DropArea {
        anchors.fill: parent
        enabled: importFiles.allowed
        onEntered: drag => { drag.accepted = drag.hasUrls; }
        onDropped: drop => window.editor.importMedia(drop.urls)
    }

    footer: ToolBar {
        padding: 0
        background: Rectangle { color: "#1b2027" }
        RowLayout {
            anchors.fill: parent
            spacing: 0
            Label {
                Layout.fillWidth: true
                Layout.fillHeight: true
                padding: 8
                elide: Text.ElideRight
                text: exporter.message || (player.playing && player.message) || window.editor.message || (window.editor.open ? (window.editor.saved ? qsTr("All changes saved") : qsTr("Changes not saved")) : " ")
                color: "#aebacd"
                Accessible.role: Accessible.StatusBar
                Accessible.name: text
            }
            Tool {
                objectName: "stopExport"
                Layout.fillHeight: true
                implicitHeight: 28
                flat: true
                visible: exporter.running
                text: exporter.waiting > 0 ? qsTr("Stop all exports") : qsTr("Stop export")
                onClicked: exporter.cancel()
            }
            Tool {
                objectName: "showKeys"
                Layout.fillHeight: true
                implicitHeight: 28 // the bar stays low
                flat: true
                text: qsTr("Keys")
                ToolTip.visible: hovered
                ToolTip.text: qsTr("Keyboard shortcuts (F1)")
                onClicked: keys.open()
            }
            ComboBox {
                id: shape
                objectName: "shape"
                function refresh() {
                    model = window.editor.shapes;
                    currentIndex = window.editor.shape;
                }
                Layout.preferredWidth: 160
                Layout.fillHeight: true
                implicitHeight: 28
                flat: true
                focusPolicy: Qt.TabFocus // Space plays
                visible: window.editor.open
                enabled: !window.editor.readOnly
                Accessible.name: qsTr("Shape of the picture")
                ToolTip.visible: hovered && !popup.visible
                ToolTip.text: qsTr("Shape of the picture. Vertical is for Shorts, TikTok and Reels. Then select a clip and click Fill")
                Component.onCompleted: refresh()
                onActivated: index => { window.editor.setShape(index); refresh(); timeline.forceActiveFocus(); }
                Connections {
                    target: window.editor
                    function onShapeChanged() { shape.refresh(); }
                }
            }
            ComboBox {
                id: soundDevice
                objectName: "soundDevice"
                function refresh() {
                    model = player.devices();
                    currentIndex = indexOfValue(player.device);
                }
                Layout.preferredWidth: 230
                Layout.fillHeight: true
                implicitHeight: 28
                flat: true
                focusPolicy: Qt.TabFocus // Space plays
                textRole: "text"
                valueRole: "value"
                Accessible.name: qsTr("Sound device for playback")
                ToolTip.visible: hovered && !popup.visible
                ToolTip.text: qsTr("Sound device for playback: %1").arg(displayText)
                Component.onCompleted: refresh()
                popup.onAboutToShow: refresh() // devices come and go
                onActivated: {
                    player.setDevice(currentValue);
                    refresh();
                }
            }
        }
    }
}
