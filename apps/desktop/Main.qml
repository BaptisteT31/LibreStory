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
    height: 740
    minimumWidth: 780
    minimumHeight: 480
    visible: true
    title: window.editor.open ? window.editor.name + " - LibreStory" : "LibreStory"
    color: "#15191e"
    palette {
        window: "#15191e"; windowText: "#f1f4f7"; button: "#2a323c"; buttonText: "#f1f4f7"
        text: "#f1f4f7"; base: "#20262e"; highlight: "#ffb363"; mid: "#4a5665"
    }

    required property Editor editor
    readonly property Timeline tracks: timeline // where a property hides the id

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
        property real values: 310 // "fields" was narrower, for a panel without sliders
        property real tracks: 0 // as high as the tracks need
    }

    Languages { id: languages }
    // Shows the interface in another language, at once and without losing the edit.
    function speak(code) {
        const lists = [format, quality, loudness, part, ...placing.lists]; // new names start at the first one again
        const kept = lists.map(list => list.currentIndex);
        languages.chosen = code;
        lists.forEach((list, i) => list.currentIndex = kept[i]);
        shape.refresh();
        soundDevice.refresh();
        window.editor.tell(""); // the last message was in the other language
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
    SpeechDialog { id: speechDialog; editor: window.editor; timeline: timeline }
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
                ["G", qsTr("Go to a time, such as 1:15.5, +2 or 120f for a frame")],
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
                ["S", qsTr("Split the selected clip at the playhead")],
                ["H", qsTr("Hold the picture at the playhead for two seconds. What follows moves")],
                ["Q, W", qsTr("Bring the start or the end of the selected clip to the playhead")],
                ["E", qsTr("Move the nearest cut to the playhead. With the mouse, drag it with Alt")],
                ["X, C", qsTr("Show an earlier or later part of the file in the same place, by one frame or ten with Shift. With the mouse, drag the clip with Alt")],
                ["D, F", qsTr("Move the clip earlier or later between the two that touch it, by one frame or ten with Shift. They give way")],
                [qsTr("Delete", "key"), qsTr("Delete the selected clip. With Shift, close the gap too")],
                ["T", qsTr("Add a text at the playhead")],
                ["B", qsTr("Add a blur at the playhead")],
                ["M", qsTr("Add or remove a marker at the playhead")],
                ["V", qsTr("Show or hide the histogram on the picture")],
                ["I, O", qsTr("Mark the first or the last frame to export. Escape removes the marks")],
                ["+, -", qsTr("Zoom in or out on the timeline")],
                [qsTr("Shift and the wheel"), qsTr("Show other tracks, if they do not all fit")],
                ["Z", qsTr("Show the whole edit")],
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
    component List: Menu {
        width: 270
        delegate: Entry {}
    }
    component Entry: MenuItem {
        id: entry
        property string keys
        contentItem: RowLayout {
            spacing: 24
            Label { text: entry.text; color: entry.enabled ? "#f1f4f7" : "#76818e"; elide: Text.ElideRight; Layout.fillWidth: true }
            Label { visible: !entry.subMenu; text: entry.keys; color: entry.enabled ? "#aebacd" : "#76818e" }
            Icon { visible: entry.subMenu !== null; name: "forward"; implicitWidth: 12; implicitHeight: 12; color: "#aebacd" }
        }
        arrow: null
        implicitHeight: visible ? 26 : 0
        background: Rectangle { color: entry.highlighted ? "#3a434e" : "transparent" }
    }
    // What the right button offers on the timeline. The click moves the playhead first.
    List {
        id: actions
        objectName: "actions"
        readonly property bool any: timeline.levels.fadeIn !== undefined && !window.editor.readOnly
        readonly property bool file: any && placing.file
        Entry { objectName: "splitHere"; text: qsTr("Split here"); keys: "S"; enabled: actions.any; onTriggered: timeline.splitAtPlayhead() }
        Entry { objectName: "freezeHere"; text: qsTr("Hold this picture"); keys: "H"; enabled: actions.file && timeline.levels.volume === undefined; onTriggered: timeline.freezeAtPlayhead() }
        List {
            title: qsTr("Shorten or extend")
            enabled: actions.any
            Entry { objectName: "startHere"; text: qsTr("Start here"); keys: "Q"; enabled: actions.any; onTriggered: timeline.trimToPlayhead(true) }
            Entry { objectName: "endHere"; text: qsTr("End here"); keys: "W"; enabled: actions.any; onTriggered: timeline.trimToPlayhead(false) }
            Entry { objectName: "cutHere"; text: qsTr("Move the nearest cut here"); keys: "E"; enabled: actions.any; onTriggered: timeline.rollToPlayhead() }
        }
        MenuSeparator {}
        Entry { objectName: "copy"; text: qsTr("Copy"); keys: qsTr("Ctrl+C"); enabled: timeline.levels.fadeIn !== undefined; onTriggered: timeline.copySelected() }
        Entry { text: qsTr("Cut"); keys: qsTr("Ctrl+X"); enabled: actions.any; onTriggered: timeline.cutSelected() }
        Entry { objectName: "paste"; text: qsTr("Paste here"); keys: qsTr("Ctrl+V"); enabled: timeline.canPaste && !window.editor.readOnly; onTriggered: timeline.paste() }
        Entry { objectName: "pasteSettings"; text: qsTr("Paste only the settings"); keys: qsTr("Ctrl+Shift+V"); enabled: timeline.canPaste && actions.any; onTriggered: timeline.pasteSettings() }
        MenuSeparator {}
        Entry { text: qsTr("Delete"); keys: qsTr("Delete", "key"); enabled: actions.any; onTriggered: timeline.removeSelected() }
        Entry {
            objectName: "deleteClose"
            text: timeline.gapSelected ? qsTr("Close the gap") : qsTr("Delete and close the gap")
            keys: qsTr("Shift+Delete")
            enabled: actions.any || timeline.gapSelected && !window.editor.readOnly
            onTriggered: timeline.removeSelected(true)
        }
        MenuSeparator {}
        List {
            title: qsTr("Clip")
            enabled: actions.any
            Entry { objectName: "link"; text: qsTr("Link"); keys: qsTr("Ctrl+L"); enabled: actions.any && (timeline.selection.linkable ?? false); onTriggered: timeline.link(true) }
            Entry { objectName: "unlink"; text: qsTr("Unlink"); keys: qsTr("Ctrl+U"); enabled: actions.any && (timeline.selection.linked ?? false); onTriggered: timeline.link(false) }
            Entry { text: placing.values.reversed ? qsTr("Play forwards") : qsTr("Play backwards"); enabled: actions.file && timeline.levels.held === undefined; onTriggered: timeline.setReversed(!placing.values.reversed) }
            Entry { text: qsTr("Cut silences…"); enabled: actions.file; onTriggered: silences.open() }
        }
        List {
            title: qsTr("Add")
            enabled: !window.editor.readOnly
            Entry { text: qsTr("Add a text"); keys: "T"; enabled: !window.editor.readOnly; onTriggered: timeline.type() }
            Entry { objectName: "subtitlesFromSpeech"; text: qsTr("Subtitles from speech…"); enabled: !window.editor.readOnly; onTriggered: speechDialog.open() }
            Entry { text: qsTr("Add a blur"); keys: "B"; enabled: !window.editor.readOnly; onTriggered: timeline.addCover() }
            Entry { text: qsTr("Add or remove a marker"); keys: "M"; enabled: !window.editor.readOnly; onTriggered: timeline.toggleMarker() }
        }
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
        padding: 0
        implicitHeight: 42
        background: Rectangle { color: "#1b2027" }
        RowLayout {
            id: bar
            readonly property bool brief: window.width < 1000
            readonly property bool edits: window.editor.open && !window.editor.readOnly
            anchors { fill: parent; leftMargin: 8; rightMargin: 8 }
            spacing: 5
            Tool {
                id: opening
                objectName: "open"
                text: qsTr("Project")
                symbol: "folder"
                onClicked: recentMenu.popup(opening, 0, height + 2)
                List {
                    id: recentMenu
                    objectName: "recentMenu"
                    width: 320
                    Entry { text: qsTr("New…"); keys: qsTr("Ctrl+N"); onTriggered: newFolder.open() }
                    Entry { text: qsTr("Open…"); keys: qsTr("Ctrl+O"); onTriggered: openFolder.open() }
                    Entry { text: qsTr("Sample…"); onTriggered: sampleFolder.open() }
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
                        onObjectAdded: (index, object) => recentMenu.insertItem(index + 4, object)
                        onObjectRemoved: (index, object) => recentMenu.removeItem(object)
                    }
                    MenuSeparator { visible: window.editor.recent.length > 0; height: visible ? implicitHeight : 0 }
                    Entry { objectName: "showChapters"; text: qsTr("Chapters for YouTube…"); enabled: window.editor.open; onTriggered: chapters.open() }
                }
            }
            Tool {
                text: window.editor.importing ? qsTr("Stop import") : qsTr("Import")
                symbol: "import"
                hint: qsTr("Import media")
                enabled: window.editor.importing || importFiles.allowed
                onClicked: window.editor.importing ? window.editor.cancelImport() : importFiles.open()
            }
            Item { Layout.preferredWidth: 6 }
            Tool { objectName: "undo"; text: qsTr("Undo"); symbol: "undo"; brief: true; enabled: window.editor.canUndo; onClicked: window.editor.undo() }
            Tool { objectName: "redo"; text: qsTr("Redo"); symbol: "redo"; brief: true; enabled: window.editor.canRedo; onClicked: window.editor.redo() }
            Item { Layout.preferredWidth: 6 }
            Tool {
                text: qsTr("Split")
                symbol: "split"
                brief: bar.brief
                hint: qsTr("Split the selected clip at the playhead (S)")
                enabled: bar.edits
                onClicked: timeline.splitAtPlayhead()
            }
            Tool {
                text: qsTr("Ripple delete")
                symbol: "remove"
                brief: true
                hint: qsTr("Delete the selected clip and close the gap (Shift+Delete), or close the selected gap")
                enabled: (timeline.levels.fadeIn !== undefined || timeline.gapSelected) && !window.editor.readOnly
                onClicked: timeline.removeSelected(true)
            }
            Item { Layout.preferredWidth: 6 }
            Tool {
                objectName: "addText"
                text: qsTr("Text")
                symbol: "text"
                brief: bar.brief
                hint: qsTr("Add five seconds of text at the playhead")
                enabled: bar.edits
                onClicked: timeline.type()
            }
            Tool {
                objectName: "addSubtitles"
                text: qsTr("Subtitles")
                symbol: "subtitles"
                brief: bar.brief
                hint: qsTr("Write subtitles from what is said")
                enabled: bar.edits
                onClicked: speechDialog.open()
            }
            Tool {
                objectName: "addCover"
                text: qsTr("Blur")
                symbol: "blur"
                brief: bar.brief
                hint: qsTr("Hide a part of the picture for five seconds from the playhead on")
                enabled: bar.edits
                onClicked: timeline.addCover()
            }
            Tool {
                text: qsTr("Marker")
                symbol: "marker"
                brief: bar.brief
                hint: qsTr("Add or remove a marker at the playhead (M). Ctrl+Left and Ctrl+Right go from one to the next")
                enabled: bar.edits
                onClicked: timeline.toggleMarker()
            }
            Tool {
                objectName: "addTrack"
                text: qsTr("Track")
                symbol: "track"
                brief: bar.brief
                hint: qsTr("Add a video track above the others")
                enabled: bar.edits
                onClicked: window.editor.addTrack(true)
            }
            Item { Layout.fillWidth: true }
            Tool {
                objectName: "export"
                text: qsTr("Export")
                symbol: "export"
                strong: true
                font.bold: true
                hint: qsTr("Make a file of the edit (Ctrl+E)")
                enabled: window.editor.open
                onClicked: exportOptions.open()
            }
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
        anchors { left: media.right; right: placing.left; top: parent.top; bottom: transport.top }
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
                // Around the middle of the whole picture, also of its hidden part.
                transform: Rotation { origin { x: outline.middleX - outline.x; y: outline.middleY - outline.y } angle: outline.place.turn ?? 0 }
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
                        // Inside the preview, also when the picture is larger. Not if it is turned.
                        readonly property bool turned: (outline.place.turn ?? 0) % 360 !== 0
                        x: turned ? (index % 2 ? outline.width : 0) - width / 2 : Math.max(-outline.x, Math.min(preview.width - outline.x - width, (index % 2 ? outline.width : 0) - width / 2))
                        y: turned ? (index > 1 ? outline.height : 0) - height / 2 : Math.max(-outline.y, Math.min(preview.height - outline.y - height, (index > 1 ? outline.height : 0) - height / 2))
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
        // How bright the picture is and which colors it has, on top of it. V shows and hides it.
        Rectangle {
            id: scope
            objectName: "scope"
            property bool asked: false
            anchors { right: meter.left; bottom: parent.bottom; margins: 6 }
            width: Math.min(270, meter.x - 12)
            height: histogram.view === 2 ? Math.min(270, parent.height - 12) : Math.min(134, parent.height * .6)
            visible: asked && window.editor.open
            color: "#d014181e"
            radius: 3
            HoverHandler { id: overScope }
            ToolTip.visible: overScope.hovered && !views.hovered
            ToolTip.delay: 600
            ToolTip.text: histogram.view === 1 ? qsTr("Each point is above its place in the picture. Black is at the bottom and white at the top, where details are lost")
                : histogram.view === 2 ? qsTr("Gray is in the middle, and stronger colors are farther away. Skin of every shade lies near the line")
                : qsTr("Dark values are at the left and bright ones at the right. Details are lost where the picture is all black or all white")
            Row {
                id: views
                readonly property bool hovered: first.hovered || second.hovered || third.hovered
                anchors { left: parent.left; right: parent.right; top: parent.top; leftMargin: 6; rightMargin: 6 }
                component View: AbstractButton {
                    property int view
                    width: views.width / 3
                    height: 22
                    focusPolicy: Qt.TabFocus
                    checked: histogram.view === view
                    Accessible.role: Accessible.PageTab
                    Accessible.name: text
                    contentItem: Label { text: parent.text; font.pixelSize: 11; elide: Text.ElideRight; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; color: parent.checked || parent.hovered ? "#f1f4f7" : "#aebacd" }
                    background: Item { Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: parent.parent.visualFocus ? 2 : 1; color: parent.parent.visualFocus ? "#65c7ff" : parent.parent.checked ? "#ffb363" : "#2f3843" } }
                    onClicked: histogram.view = view
                }
                View { id: first; objectName: "view0"; view: 0; text: qsTr("Histogram") }
                View { id: second; objectName: "view1"; view: 1; text: qsTr("Waveform", "brightness of the picture from left to right") }
                View { id: third; objectName: "view2"; view: 2; text: qsTr("Colors", "vectorscope") }
            }
            Histogram {
                id: histogram
                objectName: "histogram"
                source: preview
                anchors { left: parent.left; right: parent.right; top: views.bottom; bottom: view === 2 ? parent.bottom : ends.top; margins: 6; bottomMargin: view === 2 ? 6 : 2 }
                Accessible.role: Accessible.Graphic
                Accessible.name: [first, second, third][view].text
                Accessible.description: ends.words
            }
            RowLayout {
                id: ends
                visible: histogram.view !== 2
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

    // Playback, below the picture that it moves.
    Rectangle {
        id: transport
        // Rounded first, because 59.9996 seconds are one minute.
        function clock(seconds) {
            const thousandths = Math.round(seconds * 1000);
            return Math.floor(thousandths / 60000) + ":" + (thousandths % 60000 / 1000).toFixed(3).padStart(6, "0");
        }
        anchors { left: media.right; right: placing.left; bottom: editing.top }
        height: 44
        visible: window.editor.open
        color: "#1b2027"
        RowLayout {
            anchors { left: parent.left; right: controls.left; top: parent.top; bottom: parent.bottom; leftMargin: 10; rightMargin: 4 }
            spacing: 4
            Label {
                objectName: "time"
                Layout.preferredWidth: 78
                Layout.fillHeight: true
                verticalAlignment: Text.AlignVCenter
                text: transport.clock(timeline.seconds)
                font { family: "Consolas"; pixelSize: 14 }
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
                    leftPadding: 0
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
            Label {
                objectName: "whole"
                visible: transport.width > 560
                text: "/ " + transport.clock(timeline.length)
                font { family: "Consolas"; pixelSize: 14 }
                color: "#8d99a8"
                Accessible.name: qsTr("Length of the edit: %1").arg(transport.clock(timeline.length))
            }
            Item { Layout.fillWidth: true }
        }
        Row {
            id: controls
            anchors.centerIn: parent
            spacing: 4
            Tool { flat: true; objectName: "toStart"; symbol: "first"; brief: true; text: qsTr("Start of the edit (Home)"); anchors.verticalCenter: parent.verticalCenter; onClicked: timeline.goTo(0) }
            Tool { flat: true; objectName: "oneBack"; symbol: "back"; brief: true; text: qsTr("One frame back (Left)"); anchors.verticalCenter: parent.verticalCenter; onClicked: timeline.step(-1) }
            AbstractButton {
                id: play
                objectName: "play"
                width: 36
                height: 36
                anchors.verticalCenter: parent.verticalCenter
                focusPolicy: Qt.NoFocus // Space plays
                text: player.playing ? qsTr("Pause") : qsTr("Play")
                Accessible.name: text
                onClicked: player.toggle()
                contentItem: Item { Icon { anchors.centerIn: parent; name: player.playing ? "pause" : "play"; color: "#15191e" } }
                background: Rectangle { radius: 18; color: play.down ? "#aebacd" : play.hovered ? "#ffffff" : "#f1f4f7" }
                ToolTip.visible: hovered
                ToolTip.delay: 400
                ToolTip.text: qsTr("Play or pause (Space)")
            }
            Tool { flat: true; objectName: "oneForward"; symbol: "forward"; brief: true; text: qsTr("One frame forward (Right)"); anchors.verticalCenter: parent.verticalCenter; onClicked: timeline.step(1) }
            Tool { flat: true; objectName: "toEnd"; symbol: "last"; brief: true; text: qsTr("End of the edit (End)"); anchors.verticalCenter: parent.verticalCenter; onClicked: timeline.goToEnd() }
        }
        RowLayout {
            anchors { left: controls.right; right: parent.right; top: parent.top; bottom: parent.bottom; leftMargin: 4; rightMargin: 4 }
            spacing: 2
            Item { Layout.fillWidth: true }
            Tool { objectName: "showScope"; flat: true; symbol: "histogram"; brief: true; text: scope.asked ? qsTr("Hide the histogram (V)") : qsTr("Show the histogram (V)"); onClicked: scope.asked = !scope.asked }
            ComboBox {
                id: shape
                objectName: "shape"
                function refresh() {
                    model = window.editor.shapes;
                    currentIndex = window.editor.shape;
                }
                Layout.preferredWidth: Math.min(150, transport.width / 2 - 140)
                Layout.fillHeight: true
                popup.width: 220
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
        }
    }

    // Always there, so that a selection does not resize the preview.
    ClipPanel {
        id: placing
        editor: window.editor
        timeline: window.tracks
        preview: preview
        anchors { right: parent.right; top: parent.top; bottom: editing.top }
        readonly property real most: Math.min(480, window.width - 320 - (media.visible ? 120 : 0))
        width: Math.max(240, Math.min(most, panels.values))
        visible: window.editor.open
        onSilencesAsked: silences.open()
    }

    RowLayout {
        id: editing
        anchors { left: parent.left; right: parent.right; bottom: parent.bottom }
        // Room for every track, up to 60 % of the window. More of them scroll.
        readonly property real least: Math.min(parent.height * 0.6, 52 + timeline.trackNames.length * timeline.rowHeight)
        readonly property real most: parent.height * 0.75
        height: Math.max(least, Math.min(most, panels.tracks || Math.max(172, least)))
        spacing: 0
        visible: window.editor.open
        Column {
            Layout.preferredWidth: 108
            Layout.alignment: Qt.AlignTop
            Keys.onEscapePressed: timeline.forceActiveFocus()
            Row {
                width: 108
                height: ruler.height
                leftPadding: 6
                spacing: 2
                Tool { flat: true; symbol: "less"; brief: true; text: qsTr("Zoom out (-)"); anchors.verticalCenter: parent.verticalCenter; onClicked: timeline.zoomBy(-2) }
                Tool { flat: true; symbol: "fit"; brief: true; text: qsTr("Show the whole edit (Z)"); anchors.verticalCenter: parent.verticalCenter; onClicked: timeline.zoomToFit() }
                Tool { flat: true; symbol: "add"; brief: true; text: qsTr("Zoom in (+)"); anchors.verticalCenter: parent.verticalCenter; onClicked: timeline.zoomBy(2) }
            }
            // The names scroll with their tracks.
            Item {
                objectName: "heads"
                width: 108
                height: editing.height - ruler.height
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
                                    contentItem: Item {
                                        readonly property color ink: button.on ? "#17191d" : "#aebacd"
                                        Icon {
                                            anchors.centerIn: parent
                                            visible: button.modelData !== "solo"
                                            name: button.modelData === "locked" ? (button.on ? "locked" : "open") : head.state.picture ? (button.on ? "hidden" : "seen") : button.on ? "silent" : "heard"
                                            color: parent.ink
                                        }
                                        Label { anchors.centerIn: parent; visible: button.modelData === "solo"; text: qsTr("S", "solo"); color: parent.ink }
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
                Layout.preferredHeight: 40
                clip: true
                // A click or a drag shows that moment.
                MouseArea {
                    objectName: "scrub"
                    anchors.fill: parent
                    function go(x) { timeline.goTo(Math.max(0, Math.round(timeline.origin + x / timeline.zoom))); }
                    onPressed: mouse => { timeline.forceActiveFocus(); go(mouse.x); }
                    onPositionChanged: mouse => go(mouse.x)
                }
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
                        y: 3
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
                        y: 22
                        visible: x > -width && x < ruler.width
                        width: Math.max(10, flag.width + 6)
                        height: 16
                        radius: 2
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
                // The head of the line that marks this moment.
                Rectangle {
                    x: (timeline.playhead - timeline.origin) * timeline.zoom + 1 - width / 2
                    y: parent.height - 7
                    width: 9
                    height: 9
                    rotation: 45
                    color: "#f1f4f7"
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
                    y: parent.height - height
                    height: 26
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
                function type() { addText(); placing.type(); }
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
                    else if ((event.key === Qt.Key_Return || event.key === Qt.Key_Enter) && placing.enabled) placing.enter();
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
        onMoved: by => panels.values = Math.max(240, Math.min(placing.most, was - by))
        onRestored: panels.values = 310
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
        Label { Layout.alignment: Qt.AlignHCenter; text: "LibreStory"; font { pixelSize: 30; bold: true } }
        Label {
            Layout.fillWidth: true
            Layout.bottomMargin: 8
            horizontalAlignment: Text.AlignHCenter
            wrapMode: Text.Wrap
            text: qsTr("Create or open a project, then import media or drop files here.")
            color: "#aebacd"
        }
        RowLayout {
            Layout.fillWidth: true
            spacing: 10
            Tool { objectName: "welcomeNew"; Layout.fillWidth: true; Layout.preferredWidth: 100; implicitHeight: 48; strong: true; font { pixelSize: 15; bold: true } symbol: "add"; text: qsTr("New project"); onClicked: newFolder.open() }
            Tool { objectName: "welcomeOpen"; Layout.fillWidth: true; Layout.preferredWidth: 100; implicitHeight: 48; font.pixelSize: 15; symbol: "folder"; text: qsTr("Open a project"); onClicked: openFolder.open() }
        }
        Label { visible: recentList.count > 0; Layout.topMargin: 10; text: qsTr("Recent projects"); color: "#aebacd" }
        ListView {
            id: recentList
            objectName: "recentList"
            Layout.fillWidth: true
            Layout.preferredHeight: Math.min(contentHeight, window.height - 330)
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
                height: 56
                topPadding: 0
                bottomPadding: 0
                leftPadding: 8
                rightPadding: 40
                highlighted: ListView.isCurrentItem && ListView.view.activeFocus
                Accessible.name: modelData.name
                contentItem: RowLayout {
                    spacing: 12
                    Rectangle {
                        Layout.preferredWidth: 74
                        Layout.preferredHeight: 42
                        color: "#20262e"
                        Icon { anchors.centerIn: parent; name: "folder"; color: "#4a5665" }
                        Image { objectName: "poster" + project.index; anchors.fill: parent; source: project.modelData.poster; fillMode: Image.PreserveAspectCrop; cache: false }
                    }
                    ColumnLayout {
                        spacing: 1
                        Label { Layout.fillWidth: true; text: project.modelData.name; elide: Text.ElideRight; color: "#f1f4f7" }
                        Label { Layout.fillWidth: true; text: project.modelData.folder; elide: Text.ElideMiddle; font.pixelSize: 11; color: "#aebacd" }
                    }
                }
                background: Rectangle { radius: 4; color: project.hovered || project.highlighted ? "#2a323c" : "#1b2027" }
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
                id: language
                objectName: "language"
                Layout.fillHeight: true
                implicitHeight: 28
                flat: true
                symbol: "globe"
                text: languages.list.find(one => one.code === languages.current)?.name ?? "English"
                hint: qsTr("Language of the interface")
                onClicked: languageMenu.popup(language, 0, -languageMenu.implicitHeight - 2)
                List {
                    id: languageMenu
                    objectName: "languageMenu"
                    Entry { text: qsTr("As on this computer"); keys: languages.chosen === "" ? "✓" : ""; onTriggered: Qt.callLater(window.speak, "") }
                    MenuSeparator {}
                    Instantiator {
                        model: languages.list
                        delegate: Entry {
                            required property var modelData
                            objectName: "language_" + modelData.code
                            text: modelData.name
                            keys: languages.chosen === modelData.code ? "✓" : ""
                            onTriggered: Qt.callLater(window.speak, modelData.code)
                        }
                        onObjectAdded: (index, object) => languageMenu.insertItem(index + 2, object)
                        onObjectRemoved: (index, object) => languageMenu.removeItem(object)
                    }
                }
            }
            Tool {
                objectName: "showKeys"
                Layout.fillHeight: true
                implicitHeight: 28 // the bar stays low
                flat: true
                text: qsTr("Shortcuts")
                hint: qsTr("Keyboard shortcuts (F1)")
                onClicked: keys.open()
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
