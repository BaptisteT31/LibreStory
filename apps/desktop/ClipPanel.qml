// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Controls.Basic
import QtQuick.Dialogs
import QtQuick.Layouts
import LibreStory

// The values of the selected clip, on tabs. A picture and its linked sound share the
// tabs: the one of the other part selects that part.
Item {
    id: panel
    objectName: "placing"

    required property Editor editor
    required property Timeline timeline
    required property Preview preview
    signal silencesAsked

    readonly property var lists: [target] // see speak in Main.qml
    readonly property var values: Object.assign({}, timeline.placement, timeline.levels, timeline.cover, timeline.grade, timeline.edge, look !== "" ? { strength: timeline.cube.strength } : {})
    readonly property string look: timeline.cube.name ?? "" // the file of it
    readonly property bool some: values.fadeIn !== undefined // a clip is selected
    readonly property bool text: timeline.text.clip !== undefined
    readonly property bool cover: values.width !== undefined
    readonly property bool sound: values.volume !== undefined
    readonly property bool file: !text && !cover // shows or plays one

    // The tabs of this clip, its usual one first.
    readonly property var own: !some ? [] : text ? ["text", "image", "time"] : cover ? ["cover", "image", "time"] : sound ? ["sound", "time"] : ["image", "color", "time"]
    readonly property var tabs: !some || !file || !timeline.selection.partner ? own : ["image", "color", "time", "sound"]
    readonly property string kind: own[0] ?? ""
    property var last: ({}) // the tab that was used last, for each kind
    readonly property string tab: last[kind] ?? kind

    function show(tab) {
        if (some && !own.includes(tab) && tabs.includes(tab)) timeline.pickPartner();
        if (own.includes(tab)) last = Object.assign({}, last, { [kind]: tab });
    }
    // Where the keyboard starts.
    function enter() { (tab === "text" ? content : first.nextItemInFocusChain()).forceActiveFocus(Qt.TabFocusReason); }
    function type() {
        show("text");
        content.forceActiveFocus();
        content.selectAll();
    }

    enabled: some && !editor.readOnly
    Keys.onEscapePressed: timeline.forceActiveFocus()

    component Heading: Label {
        property string tab
        property bool offered: true
        visible: offered && panel.tab === tab
        Layout.fillWidth: true
        Layout.topMargin: 10
        color: "#aebacd"
        font.pixelSize: 11
        elide: Text.ElideRight
        Rectangle { width: parent.width; height: 1; y: -5; color: "#2a323c" }
    }

    // A value with a slider for the usual range and a box for exact numbers. Orange if it
    // is not what a new clip has.
    component Field: RowLayout {
        id: line
        property string tab
        property string field
        property string name: field // for the tests
        property string label
        property string hint
        property string unit: "%"
        property real from
        property real to
        property real low: from // of the slider
        property real high: to
        property bool even: true // or each step multiplies, for sizes and speeds
        property real step: 1
        property var usual: 0
        property var values: panel.values
        readonly property bool offered: values[field] !== undefined
        readonly property real value: values[field] ?? 0
        readonly property bool changed: usual !== undefined && Math.abs(value - usual) > .04

        function spot(value) { return Math.max(0, Math.min(1, even ? (value - low) / (high - low) : Math.log(Math.max(value, low) / low) / Math.log(high / low))); }
        function under(spot) {
            if (usual !== undefined && Math.abs(spot - line.spot(usual)) < .02) return usual;
            const value = even ? low + spot * (high - low) : low * Math.pow(high / low, spot), grain = step < 1 ? 10 : 1;
            return Math.max(from, Math.round(value * grain) / grain);
        }

        visible: offered && panel.tab === tab
        spacing: 6
        Label {
            Layout.fillWidth: true
            Layout.minimumWidth: 60
            Layout.preferredWidth: 100
            text: line.label
            elide: Text.ElideRight
            color: line.changed ? "#ffb363" : "#f1f4f7"
            opacity: panel.enabled ? 1 : .4
            HoverHandler { id: overLabel }
            ToolTip.visible: overLabel.hovered && (line.hint !== "" || truncated)
            ToolTip.delay: 300
            ToolTip.text: line.hint || line.label
        }
        Slider {
            id: slider
            objectName: line.name + "Slider"
            property bool first
            function send() {
                panel.timeline.adjust(line.field, line.under(value), first);
                first = false;
            }
            Layout.fillWidth: true
            Layout.preferredWidth: 64
            Layout.minimumWidth: 40
            implicitHeight: 28
            padding: 0
            focusPolicy: Qt.NoFocus // the box has the keyboard
            Accessible.ignored: true
            Binding on value { value: line.spot(line.value); when: !slider.pressed; restoreMode: Binding.RestoreNone }
            // All steps of one drag are one edit.
            onPressedChanged: {
                if (pressed) first = true;
                else if (steps.running) { steps.stop(); send(); }
            }
            onMoved: if (!steps.running) steps.start()
            Timer { id: steps; interval: 50; onTriggered: slider.send() }
            background: Rectangle {
                readonly property real zero: slider.leftPadding + 6 + line.spot(line.usual ?? line.low) * (slider.availableWidth - 12)
                readonly property real at: slider.leftPadding + 6 + slider.visualPosition * (slider.availableWidth - 12)
                x: slider.leftPadding
                y: (slider.height - height) / 2
                width: slider.availableWidth
                height: 3
                radius: 1.5
                color: "#2f3843"
                Rectangle {
                    x: Math.min(parent.zero, parent.at)
                    width: Math.abs(parent.at - parent.zero)
                    height: parent.height
                    color: line.changed || line.usual === undefined ? "#ffb363" : "#4a5665"
                }
            }
            handle: Rectangle {
                x: slider.leftPadding + slider.visualPosition * (slider.availableWidth - width)
                y: (slider.height - height) / 2
                width: 12
                height: 12
                radius: 6
                color: !panel.enabled ? "#76818e" : slider.pressed || slider.hovered ? "#ffffff" : "#d5dbe3"
            }
        }
        SpinBox {
            id: box
            objectName: line.name
            Layout.preferredWidth: 62
            Layout.preferredHeight: 26
            editable: true
            leftPadding: 4
            rightPadding: units.width + 7
            up.indicator: Item {}
            down.indicator: Item {}
            // Tenths, because a SpinBox only holds integers.
            from: Math.round(line.from * 10)
            to: Math.round(line.to * 10)
            stepSize: Math.round(line.step * 10)
            value: Math.round((line.values[line.field] ?? 0) * 10) // again after each edit, also a refused one
            textFromValue: (value, locale) => Number(value / 10).toLocaleString(locale, "f", value % 10 ? 1 : 0)
            valueFromText: (text, locale) => Math.round(Number.fromLocaleString(locale, text) * 10)
            validator: DoubleValidator { decimals: 1; notation: DoubleValidator.StandardNotation }
            onValueModified: panel.timeline.set(line.field, value / 10)
            Accessible.name: line.unit ? line.label + " (" + line.unit + ")" : line.label
            Accessible.description: line.hint
            contentItem: TextInput {
                text: box.displayText
                font: box.font
                color: box.enabled ? "#f1f4f7" : "#76818e"
                selectionColor: "#ffb363"
                selectedTextColor: "#17191d"
                horizontalAlignment: Text.AlignRight
                verticalAlignment: Text.AlignVCenter
                validator: box.validator
                inputMethodHints: Qt.ImhFormattedNumbersOnly
                selectByMouse: true
                clip: true
                // Enter ends the typing, so that Ctrl+Z and Space work on the edit again.
                onAccepted: panel.timeline.forceActiveFocus()
            }
            background: Rectangle {
                radius: 3
                color: "#20262e"
                border { width: box.activeFocus ? 1 : 0; color: "#65c7ff" }
                Label {
                    id: units
                    anchors { right: parent.right; rightMargin: 5; verticalCenter: parent.verticalCenter }
                    text: line.unit
                    font.pixelSize: 11
                    color: "#8d99a8"
                }
            }
        }
        AbstractButton {
            objectName: line.name + "Reset"
            Layout.preferredWidth: 18
            Layout.preferredHeight: 26
            enabled: line.changed && panel.enabled
            opacity: enabled ? 1 : 0
            focusPolicy: Qt.NoFocus
            contentItem: Label { text: "↺"; color: parent.hovered ? "#ffffff" : "#ffb363"; font.pixelSize: 15; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter }
            Accessible.name: qsTr("Reset: %1").arg(line.label)
            ToolTip.visible: hovered
            ToolTip.delay: 300
            ToolTip.text: qsTr("Back to the usual value")
            onClicked: panel.timeline.set(line.field, line.usual)
        }
    }

    component Check: CheckBox {
        property string tab
        property bool offered: true
        property string hint
        visible: offered && panel.tab === tab
        Layout.fillWidth: true
        leftPadding: 0
        implicitHeight: 28
        indicator: Rectangle {
            y: (parent.height - height) / 2
            width: 17
            height: 17
            radius: 3
            opacity: parent.enabled ? 1 : .4
            color: parent.checked ? "#ffb363" : "#20262e"
            border { width: parent.visualFocus ? 2 : parent.checked ? 0 : 1; color: parent.visualFocus ? "#65c7ff" : "#4a5665" }
            Label { anchors.centerIn: parent; visible: parent.parent.checked; text: "✓"; color: "#17191d"; font { pixelSize: 13; bold: true } }
        }
        focusPolicy: Qt.TabFocus
        nextCheckState: () => checkState // stays as stored until the edit is done
        contentItem: Label { text: parent.text; leftPadding: parent.indicator.width + 8; wrapMode: Text.Wrap; verticalAlignment: Text.AlignVCenter; opacity: parent.enabled ? 1 : .4 }
        ToolTip.visible: hovered && hint !== ""
        ToolTip.delay: 300
        ToolTip.text: hint
    }

    component Action: Tool {
        property string tab
        property bool offered: true
        visible: offered && panel.tab === tab
    }

    // A label with something else than a number behind it.
    component Choice: RowLayout {
        property string tab
        property string label
        property bool offered: true
        default property alias control: place.data
        visible: offered && panel.tab === tab
        spacing: 6
        Label { text: parent.label; elide: Text.ElideRight; opacity: parent.enabled && panel.enabled ? 1 : .4; Layout.fillWidth: true; Layout.minimumWidth: 60; Layout.preferredWidth: 86 }
        RowLayout { id: place; Layout.fillWidth: true; Layout.preferredWidth: 158; Layout.rightMargin: 24 }
    }

    // One color of the selected text, or of another part of the clip.
    component Shade: Choice {
        id: shade
        property string field
        property string hint
        property var values: panel.timeline.text
        property var set: color => panel.timeline.setText(field, color)
        tab: "text"
        Button {
            Layout.fillWidth: true
            Layout.preferredHeight: 26
            opacity: enabled ? 1 : .5
            focusPolicy: Qt.TabFocus
            Accessible.name: shade.hint
            background: Rectangle { radius: 3; color: shade.values[shade.field] ?? "white"; border { color: parent.visualFocus ? "#65c7ff" : "#aebacd"; width: parent.visualFocus ? 2 : 1 } }
            onClicked: { picker.selectedColor = shade.values[shade.field]; picker.open(); }
            ColorDialog { id: picker; title: shade.hint; onAccepted: shade.set(selectedColor) }
        }
    }

    FileDialog {
        id: lookFile
        objectName: "lookFile"
        title: qsTr("Choose a look")
        nameFilters: [qsTr("Looks") + " (*.cube)"]
        onAccepted: panel.timeline.addLook(selectedFile)
    }

    Label {
        anchors.centerIn: parent
        width: parent.width - 40
        visible: !panel.some
        horizontalAlignment: Text.AlignHCenter
        wrapMode: Text.Wrap
        text: qsTr("Click a clip on the timeline to change it")
        color: "#aebacd"
    }

    ColumnLayout {
        anchors { fill: parent; leftMargin: 12 }
        spacing: 0
        visible: panel.some
        Label {
            objectName: "selected"
            Layout.fillWidth: true
            Layout.topMargin: 8
            Layout.rightMargin: 10
            text: panel.timeline.selection.several ? qsTr("%1 clips. Values of the last one").arg(panel.timeline.selection.count) : panel.timeline.selection.name ?? ""
            textFormat: Text.PlainText
            elide: Text.ElideMiddle
            color: "#aebacd"
        }
        RowLayout {
            Layout.fillWidth: true
            Layout.rightMargin: 10
            spacing: 3
            Repeater {
                // All of them, so that a tab keeps the focus when the clip changes.
                model: ["text", "cover", "image", "color", "time", "sound"]
                AbstractButton {
                    id: head
                    required property string modelData
                    readonly property bool current: panel.tab === modelData
                    objectName: modelData + "Tab"
                    visible: panel.tabs.includes(modelData)
                    Layout.fillWidth: true
                    Layout.preferredWidth: 10 + contentItem.implicitWidth
                    implicitHeight: 32
                    focusPolicy: Qt.TabFocus
                    text: ({ text: qsTr("Text"), cover: qsTr("Blur"), image: panel.file ? qsTr("Picture") : qsTr("Place"), color: qsTr("Color"), time: qsTr("Time"), sound: qsTr("Sound") })[modelData]
                    onClicked: panel.show(modelData)
                    Accessible.role: Accessible.PageTab
                    Accessible.name: text
                    Accessible.selected: current
                    contentItem: Label { text: head.text; elide: Text.ElideRight; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; color: head.current || head.hovered ? "#f1f4f7" : "#aebacd" }
                    background: Item {
                        Rectangle { anchors { left: parent.left; right: parent.right; bottom: parent.bottom } height: 2; color: head.current ? "#ffb363" : "#2a323c" }
                        Rectangle { anchors.fill: parent; visible: head.visualFocus; color: "transparent"; border { color: "#65c7ff"; width: 1 } }
                    }
                }
            }
        }
        Item { id: first; Layout.preferredHeight: 6 }
        ScrollView {
            id: scroll
            Layout.fillWidth: true
            Layout.fillHeight: true
            contentWidth: availableWidth
            clip: true
            ColumnLayout {
                width: scroll.availableWidth - 10
                spacing: 3

                // Words
                TextArea {
                    id: content
                    objectName: "content"
                    property var clip // the one that the words belong to
                    function keep() {
                        pause.stop();
                        panel.timeline.write(clip ?? 0, text);
                    }
                    function show() {
                        if (pause.running && clip === panel.timeline.text.clip) return; // still typing
                        if (pause.running) keep();
                        clip = panel.timeline.text.clip;
                        const stored = panel.timeline.text.content ?? "";
                        if (text !== stored && (text !== "" || !activeFocus)) text = stored;
                        pause.stop();
                    }
                    Layout.fillWidth: true
                    Layout.bottomMargin: 4
                    visible: panel.tab === "text"
                    wrapMode: TextArea.Wrap
                    textFormat: TextArea.PlainText
                    selectByMouse: true
                    Accessible.name: qsTr("Words of the text")
                    background: Rectangle { radius: 3; color: "#20262e"; border { color: content.activeFocus ? "#65c7ff" : "#4a5665"; width: 1 } }
                    // A pause in the typing is one edit.
                    onTextChanged: if (activeFocus) pause.restart()
                    onActiveFocusChanged: if (!activeFocus) { keep(); show(); }
                    Keys.onEscapePressed: panel.timeline.forceActiveFocus()
                    Timer { id: pause; interval: 300; onTriggered: content.keep() }
                    Connections {
                        target: panel.timeline
                        function onSelectionChanged() { content.show(); }
                    }
                }
                Field { tab: "text"; field: "size"; name: "letters"; values: panel.timeline.text; label: qsTr("Size"); from: 1; to: 100; low: 2; high: 32; even: false; usual: 8; hint: qsTr("Size of the letters, in percent of the height") }
                Choice {
                    tab: "text"
                    label: qsTr("Font")
                    ComboBox {
                        id: families
                        objectName: "font"
                        readonly property string stored: panel.timeline.text.font ?? ""
                        Layout.fillWidth: true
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
                        onActivated: index => { panel.timeline.setText("font", model[index]); currentIndex = Qt.binding(() => model.indexOf(stored)); }
                    }
                }
                Check { tab: "text"; objectName: "bold"; text: qsTr("Bold"); checked: panel.timeline.text.bold ?? false; onClicked: panel.timeline.setText("bold", !panel.timeline.text.bold) }
                Shade { field: "color"; label: qsTr("Color"); hint: qsTr("Color of the letters") }
                Field { tab: "text"; field: "outline"; name: "letterEdge"; values: panel.timeline.text; label: qsTr("Outline"); from: 0; to: 50; high: 20; hint: qsTr("Width of the outline, in percent of the letters") }
                Shade { field: "outlineColor"; label: qsTr("Outline color"); hint: qsTr("Color of the outline"); enabled: (panel.timeline.text.outline ?? 0) > 0 }
                Check { tab: "text"; objectName: "darkBox"; text: qsTr("Dark background"); checked: panel.timeline.text.box ?? false; onClicked: panel.timeline.setText("box", !panel.timeline.text.box) }
                Action {
                    tab: "text"
                    objectName: "styleTrack"
                    text: qsTr("Same look for the track")
                    hint: qsTr("Give every text on this track the font, size, colors, background and place of this one")
                    onClicked: panel.timeline.styleTrack()
                }

                // Blur
                Field { tab: "cover"; field: "blur"; label: qsTr("Strength"); from: .1; to: 50; low: .5; high: 20; usual: undefined; visible: offered && panel.tab === tab && value > 0 }
                Field { tab: "cover"; field: "width"; label: qsTr("Width"); from: .1; to: 200; low: 1; high: 100; usual: undefined }
                Field { tab: "cover"; field: "height"; label: qsTr("Height"); from: .1; to: 200; low: 1; high: 100; usual: undefined }
                Check {
                    tab: "cover"
                    objectName: "solid"
                    text: qsTr("Plain black")
                    hint: qsTr("The safe choice for passwords and names. A weak blur can sometimes be read")
                    checked: panel.values.blur === 0
                    onClicked: panel.timeline.setCover("blur", panel.values.blur === 0 ? 5 : 0)
                }

                // Place
                Field { tab: "image"; field: "scale"; label: qsTr("Size"); from: .1; to: 10000; low: 10; high: 1000; even: false; usual: 100 }
                Field { tab: "image"; field: "x"; label: qsTr("Horizontal"); from: -10000; to: 10000; low: -100; high: 100; usual: panel.file ? 0 : undefined }
                Field { tab: "image"; field: "y"; label: qsTr("Vertical"); from: -10000; to: 10000; low: -100; high: 100; usual: panel.file ? 0 : undefined }
                Field { tab: "image"; field: "turn"; label: qsTr("Rotation"); unit: "°"; from: -3600; to: 3600; low: -180; high: 180; hint: qsTr("In degrees, clockwise. With movement over time, more than 360 makes several turns") }
                RowLayout {
                    visible: panel.tab === "image" && panel.values.turn !== undefined
                    Action {
                        tab: "image"
                        objectName: "quarter"
                        text: qsTr("Turn by 90°")
                        // Stays between -180 and 180.
                        onClicked: panel.timeline.set("turn", panel.values.turn > 90 && panel.values.turn <= 180 ? panel.values.turn - 270 : panel.values.turn + 90)
                    }
                    Check {
                        tab: "image"
                        objectName: "mirrored"
                        text: qsTr("Mirror")
                        hint: qsTr("Left and right change places. This goes for the whole recording on this track")
                        offered: panel.timeline.mirrored >= 0
                        checked: panel.timeline.mirrored > 0
                        onClicked: panel.timeline.mirrored = checked ? 0 : 1
                    }
                }
                Field { tab: "image"; field: "opacity"; label: qsTr("Opacity"); from: 0; to: 100; usual: 100 }
                Choice {
                    tab: "image"
                    label: qsTr("Blend")
                    offered: panel.timeline.blend >= 0
                    ComboBox {
                        id: blend
                        objectName: "blend"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        // In the order of Blend.
                        model: [qsTr("Normal"), qsTr("Screen"), qsTr("Add"), qsTr("Multiply"), qsTr("Overlay")]
                        currentIndex: panel.timeline.blend
                        onModelChanged: currentIndex = Qt.binding(() => panel.timeline.blend) // names in another language
                        ToolTip.visible: hovered && !popup.visible
                        ToolTip.delay: 300
                        ToolTip.text: qsTr("How this picture meets the tracks below. Screen and Add hide its black, for fire, smoke and light. Multiply hides its white, for a drawing on paper. Overlay adds contrast, for a texture")
                        Accessible.name: qsTr("How this picture meets the tracks below")
                        // A choice ends the binding above.
                        onActivated: index => { panel.timeline.blend = index; currentIndex = Qt.binding(() => panel.timeline.blend); panel.timeline.forceActiveFocus(); }
                    }
                }
                RowLayout {
                    visible: panel.tab === "image" && panel.file
                    enabled: panel.preview.fitted.width > 0 // the playhead is on the clip
                    Action { tab: "image"; objectName: "fit"; text: qsTr("Fit"); hint: qsTr("Show all of the picture that is left after its crop"); onClicked: panel.preview.fit(false) }
                    Action { tab: "image"; objectName: "fill"; text: qsTr("Fill"); hint: qsTr("Enlarge the picture until it covers the whole canvas"); onClicked: panel.preview.fit(true) }
                }
                Heading { tab: "image"; text: qsTr("Crop"); offered: panel.file }
                Field { tab: "image"; field: "left"; label: qsTr("Left"); from: 0; to: 99.9; high: 90 }
                Field { tab: "image"; field: "right"; label: qsTr("Right"); from: 0; to: 99.9; high: 90 }
                Field { tab: "image"; field: "top"; label: qsTr("Top"); from: 0; to: 99.9; high: 90 }
                Field { tab: "image"; field: "bottom"; label: qsTr("Bottom"); from: 0; to: 99.9; high: 90 }
                Action {
                    tab: "image"
                    objectName: "square"
                    offered: panel.file
                    enabled: panel.preview.fitted.width > 0 // the playhead is on the clip
                    text: qsTr("Square")
                    hint: qsTr("Crop the longer side until a square is left. With round corners at 100, it is a circle")
                    onClicked: panel.preview.square()
                }
                Heading { tab: "image"; text: qsTr("Edge"); offered: panel.file }
                Field { tab: "image"; field: "round"; label: qsTr("Round corners"); from: 0; to: 100; step: 5; hint: qsTr("For a camera over a recording. This goes for the whole recording on this track") }
                Field { tab: "image"; field: "border"; label: qsTr("Border"); from: 0; to: 50; high: 5; step: .1; hint: qsTr("Width of a line around the picture, in percent of the height of the canvas") }
                Shade {
                    tab: "image"
                    objectName: "borderColor"
                    field: "borderColor"
                    label: qsTr("Border color")
                    hint: qsTr("Color of the border")
                    offered: panel.values.borderColor !== undefined
                    enabled: (panel.values.border ?? 0) > 0
                    values: panel.values
                    set: color => panel.timeline.setEdge("borderColor", color)
                }
                Heading { tab: "image"; text: qsTr("Movement") }
                Check {
                    tab: "image"
                    objectName: "moving"
                    offered: panel.timeline.path.points !== undefined
                    enabled: panel.timeline.path.inside ?? false
                    text: qsTr("Move over time")
                    hint: qsTr("Each change of place or size then belongs to the playhead, and the clip moves from one to the next")
                    checked: (panel.timeline.path.points ?? 0) > 0
                    onClicked: panel.timeline.setMoving(!checked)
                }
                Check {
                    tab: "image"
                    objectName: "smooth"
                    offered: (panel.timeline.path.points ?? 0) > 0
                    text: qsTr("Start and stop gently")
                    hint: qsTr("Slows down before each point and speeds up after it")
                    checked: panel.timeline.path.smooth ?? false
                    onClicked: panel.timeline.setSmooth(!checked)
                }

                // Color
                Field { tab: "color"; field: "brightness"; label: qsTr("Brightness"); from: -100; to: 100; step: 5; hint: qsTr("Lighter or darker, without losing black and white, in every part of this recording on the track. 0 changes nothing") }
                Field { tab: "color"; field: "shadows"; label: qsTr("Dark parts"); from: -100; to: 100; step: 5; hint: qsTr("Lighter or darker shadows, in every part of this recording on the track. Raise it to see more of a dark game, 0 changes nothing") }
                Field { tab: "color"; field: "highlights"; label: qsTr("Light parts"); from: -100; to: 100; step: 5; hint: qsTr("Lighter or darker sky and lamps, in every part of this recording on the track. 0 changes nothing") }
                Field { tab: "color"; field: "contrast"; label: qsTr("Contrast"); from: -100; to: 100; step: 5; hint: qsTr("More or less difference between dark and light, in every part of this recording on the track. 0 changes nothing") }
                Field { tab: "color"; field: "saturation"; label: qsTr("Saturation"); from: -100; to: 100; step: 5; hint: qsTr("Stronger or weaker colors, -100 is gray, in every part of this recording on the track. 0 changes nothing") }
                Field { tab: "color"; field: "warmth"; label: qsTr("Warmth"); from: -100; to: 100; step: 5; hint: qsTr("More orange or more blue, in every part of this recording on the track. 0 changes nothing") }
                Heading { tab: "color"; text: qsTr("Curves") }
                Row {
                    id: colors
                    visible: panel.tab === "color"
                    Layout.fillWidth: true
                    Repeater {
                        model: 4
                        AbstractButton {
                            id: one
                            required property int index
                            readonly property bool current: curve.which === index
                            readonly property bool changed: (panel.timeline.curves[index] ?? []).length > 0
                            objectName: "curve" + index
                            width: colors.width / 4
                            height: 26
                            focusPolicy: Qt.TabFocus
                            text: [qsTr("All", "colors"), qsTr("Red"), qsTr("Green"), qsTr("Blue")][index]
                            onClicked: curve.which = index
                            Accessible.role: Accessible.PageTab
                            Accessible.name: text
                            Accessible.selected: current
                            contentItem: Label { text: one.text; font.pixelSize: 11; elide: Text.ElideRight; horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter; color: one.changed ? "#ffb363" : one.current || one.hovered ? "#f1f4f7" : "#aebacd" }
                            background: Item { Rectangle { anchors.bottom: parent.bottom; width: parent.width; height: one.visualFocus ? 2 : 1; color: one.visualFocus ? "#65c7ff" : one.current ? "#ffb363" : "#2f3843" } }
                        }
                    }
                }
                CurveEditor {
                    id: curve
                    objectName: "curve"
                    property int which: 0
                    readonly property string words: chosen < 0 ? "" : qsTr("%1 % becomes %2 %").arg(Math.round(at.x * 100)).arg(Math.round(at.y * 100))
                    visible: panel.tab === "color"
                    Layout.fillWidth: true
                    Layout.preferredHeight: Math.min(width, 190)
                    points: panel.timeline.curves[which] ?? []
                    ink: ["#f1f4f7", "#ff6b6b", "#5fd38a", "#7aa8ff"][which]
                    onMoved: (points, first) => panel.timeline.setCurve(which, points, first)
                    Keys.priority: Keys.AfterItem
                    Keys.forwardTo: [panel.timeline] // to play or undo
                    Accessible.role: Accessible.Graphic
                    Accessible.name: qsTr("Curve: %1").arg([qsTr("All", "colors"), qsTr("Red"), qsTr("Green"), qsTr("Blue")][which])
                    Accessible.description: words
                    HoverHandler { id: overCurve }
                    ToolTip.visible: overCurve.hovered && chosen < 0
                    ToolTip.delay: 600
                    ToolTip.text: qsTr("Click the line and drag it up for lighter or down for darker, dark parts are at the left. A double click removes a point")
                }
                RowLayout {
                    visible: panel.tab === "color"
                    Label { Layout.fillWidth: true; text: curve.words; font.pixelSize: 11; color: "#aebacd"; elide: Text.ElideRight }
                    Action {
                        tab: "color"
                        objectName: "resetCurve"
                        enabled: (panel.timeline.curves[curve.which] ?? []).length > 0
                        text: qsTr("Straight again")
                        onClicked: panel.timeline.setCurve(curve.which, [])
                    }
                }
                Heading { tab: "color"; text: qsTr("Look", "colors from a file") }
                RowLayout {
                    visible: panel.tab === "color"
                    spacing: 6
                    Action {
                        tab: "color"
                        objectName: "chooseLook"
                        Layout.fillWidth: true
                        Layout.preferredWidth: 100
                        text: panel.look !== "" ? panel.look.replace(/\.cube$/i, "") : qsTr("Choose a .cube file…")
                        hint: qsTr("Gives every part of this recording on the track the colors of a .cube file, also called a LUT. The project keeps a copy of it")
                        clip: true
                        onClicked: lookFile.open()
                    }
                    Action {
                        tab: "color"
                        objectName: "removeLook"
                        offered: panel.look !== ""
                        text: qsTr("Remove", "the look")
                        onClicked: panel.timeline.setLook(0)
                    }
                }
                Field { tab: "color"; field: "strength"; label: qsTr("Strength"); from: 1; to: 100; step: 5; usual: 100; hint: qsTr("How much of the look is used. 100 is all of it") }
                Heading { tab: "color"; text: qsTr("Green or blue screen") }
                Field { tab: "color"; field: "noGreen"; label: qsTr("No green"); from: 0; to: 100; step: 5; hint: qsTr("Makes a green screen transparent, in every part of this recording on the track. Start with 50. Green clothes go too, 0 is off") }
                Field { tab: "color"; field: "noBlue"; label: qsTr("No blue"); from: 0; to: 100; step: 5; hint: qsTr("Makes a blue screen transparent, in every part of this recording on the track. Start with 50. Blue clothes go too, 0 is off") }

                // Time
                Field { tab: "time"; field: "speed"; label: qsTr("Speed"); from: 10; to: 1000; low: 25; high: 400; even: false; usual: 100; visible: offered && panel.file && panel.tab === tab }
                Field { tab: "time"; field: "endSpeed"; label: qsTr("Speed at the end"); from: 10; to: 1000; low: 25; high: 400; even: false; usual: panel.values.speed ?? 100; visible: offered && panel.file && panel.tab === tab; hint: qsTr("The speed changes evenly from the start to the end of the clip. Cut the clip first to change only a part of it") }
                Field { tab: "time"; field: "held"; label: qsTr("Stands still"); unit: qsTr("s"); from: .1; to: 3600; low: .5; high: 20; even: false; step: .5; usual: undefined; hint: qsTr("How long this picture is shown. What follows on the track moves") }
                Check {
                    tab: "time"
                    objectName: "keepPitch"
                    text: qsTr("Keep the pitch")
                    hint: qsTr("A faster voice does not sound higher, and a slower one not deeper")
                    offered: panel.values.keepPitch !== undefined
                    checked: panel.values.keepPitch ?? false
                    onClicked: panel.timeline.setKeepPitch(!checked)
                }
                Check {
                    tab: "time"
                    objectName: "reversed"
                    text: qsTr("Play backwards")
                    offered: panel.file && panel.values.held === undefined
                    checked: panel.values.reversed ?? false
                    onClicked: panel.timeline.setReversed(!panel.values.reversed)
                }
                Heading { tab: "time"; text: qsTr("Fades") }
                Field { tab: "time"; field: "fadeIn"; label: qsTr("Fade in"); unit: qsTr("s"); from: 0; to: 3600; high: 5; step: .1 }
                Field { tab: "time"; field: "fadeOut"; label: qsTr("Fade out"); unit: qsTr("s"); from: 0; to: 3600; high: 5; step: .1 }
                Field { tab: "time"; field: "crossfade"; label: qsTr("Crossfade"); unit: qsTr("s"); from: 0; to: 3600; high: 5; step: .1; hint: qsTr("Goes over from the clip directly before this one") }
                Choice {
                    tab: "time"
                    label: qsTr("Transition")
                    offered: panel.timeline.crossing >= 0
                    ComboBox {
                        id: crossing
                        objectName: "crossing"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        // In the order of Crossing.
                        model: [qsTr("Mix", "both pictures"), qsTr("Uncover to the right"), qsTr("Uncover to the left"), qsTr("Uncover downward"), qsTr("Uncover upward"), qsTr("Push to the right"), qsTr("Push to the left"), qsTr("Push downward"), qsTr("Push upward")]
                        currentIndex: panel.timeline.crossing
                        onModelChanged: currentIndex = Qt.binding(() => panel.timeline.crossing) // names in another language
                        ToolTip.visible: hovered && !popup.visible
                        ToolTip.delay: 300
                        ToolTip.text: qsTr("How this picture takes the place of the one before it during the crossfade")
                        Accessible.name: qsTr("Transition")
                        // A choice ends the binding above.
                        onActivated: index => { panel.timeline.crossing = index; currentIndex = Qt.binding(() => panel.timeline.crossing); panel.timeline.forceActiveFocus(); }
                    }
                }

                // Sound
                Field { tab: "sound"; field: "volume"; label: qsTr("Volume"); from: 0; to: 1000; high: 200; usual: 100 }
                Field { tab: "sound"; field: "balance"; label: qsTr("Balance"); from: -100; to: 100; hint: qsTr("-100 is the left side only, 100 the right side only") }
                Field { tab: "sound"; field: "under"; label: qsTr("Lower under"); unit: "dB"; from: 0; to: 40; step: 3; hint: qsTr("For music. It plays this much lower while a sound without this is heard, and comes back in longer pauses. 12 suits most music, 0 is off") }
                Check {
                    tab: "sound"
                    objectName: "varying"
                    offered: panel.timeline.line.points !== undefined
                    enabled: panel.timeline.line.inside ?? false
                    text: qsTr("Volume over time")
                    hint: qsTr("Adds a volume at the playhead. Each change of it then belongs to one moment")
                    checked: (panel.timeline.line.points ?? 0) > 0
                    onClicked: panel.timeline.setVarying(!checked)
                }
                Field { tab: "sound"; field: "here"; label: qsTr("At playhead"); from: 0; to: 1000; high: 200; usual: undefined; hint: qsTr("The volume of this moment, on top of the volume of the clip. It changes evenly from one point to the next") }

                // The points of a movement or of a volume
                RowLayout {
                    readonly property string tab: panel.sound ? "sound" : "image"
                    visible: panel.tab === tab && (panel.timeline.path.points ?? panel.timeline.line.points ?? 0) > 0
                    Action { tab: parent.tab; objectName: "pointBefore"; symbol: "back"; brief: true; text: qsTr("Previous point"); onClicked: panel.timeline.goToPoint(-1) }
                    Action { tab: parent.tab; objectName: "pointAfter"; symbol: "forward"; brief: true; text: qsTr("Next point"); onClicked: panel.timeline.goToPoint(1) }
                    Action { tab: parent.tab; objectName: "removePoint"; text: qsTr("Remove point"); enabled: panel.timeline.path.here ?? panel.timeline.line.here ?? false; onClicked: panel.timeline.removePoint() }
                }

                Heading {
                    tab: "sound"
                    objectName: "loudness"
                    text: panel.values.loudness === undefined ? qsTr("Loudness: not known") : qsTr("Loudness: %1 LUFS").arg(Number(panel.values.loudness).toLocaleString(Qt.locale(), "f", 1))
                }
                RowLayout {
                    visible: panel.tab === "sound"
                    ComboBox {
                        id: target
                        objectName: "target"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        textRole: "text"
                        valueRole: "value"
                        model: [{ text: qsTr("Online video, -14"), value: -14 }, { text: qsTr("Podcast, -16"), value: -16 }, { text: qsTr("Television, -23"), value: -23 }]
                        Accessible.name: qsTr("Wanted loudness")
                    }
                    Action {
                        tab: "sound"
                        objectName: "setLoudness"
                        text: qsTr("Set")
                        enabled: panel.values.loudness !== undefined
                        hint: qsTr("Give every part of this recording on the track the volume that reaches this loudness")
                        onClicked: panel.timeline.setLoudness(target.currentValue)
                    }
                }
                Heading { tab: "sound"; text: qsTr("Voice") }
                Field { tab: "sound"; field: "lowCut"; label: qsTr("Low cut"); unit: "Hz"; from: 0; to: 500; high: 300; step: 10; hint: qsTr("Removes rumble below this frequency from every part of this recording on the track. 80 suits most voices, 0 is off") }
                Field { tab: "sound"; field: "denoise"; label: qsTr("Less noise"); unit: "dB"; from: 0; to: 40; step: 3; hint: qsTr("For voices. Lowers a fan or hiss that is always there, in every part of this recording on the track. Start with 12, 0 is off") }
                Field { tab: "sound"; field: "even"; label: qsTr("Even level"); from: 0; to: 100; step: 10; hint: qsTr("Raises quiet words and lowers loud ones, in every part of this recording on the track. Start with 50, 0 is off") }
                Field { tab: "sound"; field: "bass"; label: qsTr("Bass"); unit: "dB"; from: -12; to: 12; hint: qsTr("Below 200 Hz, in every part of this recording on the track. Lower it for a voice too close to the microphone, 0 changes nothing") }
                Field { tab: "sound"; field: "clarity"; label: qsTr("Clarity"); unit: "dB"; from: -12; to: 12; hint: qsTr("From 1000 to 5000 Hz, in every part of this recording on the track. Raise it by 3 for a dull voice, 0 changes nothing") }
                Field { tab: "sound"; field: "treble"; label: qsTr("Treble"); unit: "dB"; from: -12; to: 12; hint: qsTr("Above 5000 Hz, in every part of this recording on the track. Lower it for a sharp s, 0 changes nothing") }
                Heading { tab: "sound"; text: qsTr("Space", "where a sound seems to be") }
                Choice {
                    tab: "sound"
                    label: qsTr("Place", "where a sound seems to be")
                    offered: panel.values.room !== undefined
                    ComboBox {
                        id: room
                        objectName: "room"
                        Layout.fillWidth: true
                        Layout.preferredHeight: 28
                        // Nothing, then in the order of Room.
                        model: [qsTr("As recorded"), qsTr("Small room"), qsTr("Large hall"), qsTr("Echo")]
                        currentIndex: panel.values.room ?? 0
                        onModelChanged: currentIndex = Qt.binding(() => panel.values.room ?? 0) // names in another language
                        ToolTip.visible: hovered && !popup.visible
                        ToolTip.delay: 300
                        ToolTip.text: qsTr("Lets this recording sound as if it were made there, in every part of it on the track")
                        Accessible.name: qsTr("Place", "where a sound seems to be")
                        // A choice ends the binding above.
                        onActivated: index => { panel.timeline.setLevel("room", index); currentIndex = Qt.binding(() => panel.values.room ?? 0); panel.timeline.forceActiveFocus(); }
                    }
                }
                Field { tab: "sound"; field: "space"; label: qsTr("Amount"); from: 1; to: 100; step: 5; usual: 30; hint: qsTr("How much comes back from there. 30 suits a voice") }
                Action { tab: "sound"; objectName: "silences"; text: qsTr("Cut silences…"); onClicked: panel.silencesAsked() }

                Heading { tab: panel.tab; text: "" }
                Action {
                    tab: "image"
                    objectName: "placeParts"
                    offered: panel.file
                    text: qsTr("Same place for the recording")
                    hint: qsTr("Give every part of this recording on the track the place, size, crop, opacity and movement of this one")
                    onClicked: panel.timeline.placeParts()
                }
                Action { tab: panel.tab; objectName: "resetAll"; text: qsTr("Reset the clip"); hint: qsTr("Removes its place, size, crop, movement, volume and fades"); onClicked: panel.timeline.resetSelected() }
                Item { Layout.preferredHeight: 8 }
            }
        }
    }
}
