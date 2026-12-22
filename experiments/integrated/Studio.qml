// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import LibreStory

Rectangle {
    id: root
    width: 1120
    height: 758
    color: "#15171b"
    readonly property color ink: "#edf0f5"
    readonly property color muted: "#a1abb9"
    readonly property color accent: "#76e0c3"
    readonly property int gutter: 126
    readonly property int extra: studio.layered ? 36 : 0
    readonly property int cut: 60 + studio.roll
    function two(x) { return String(x).padStart(2, "0") }
    function tc(n) { return "00:00:" + two(Math.floor(n / 30)) + ":" + two(n % 30) }

    component Label: Text {
        color: root.ink
        font.family: "Segoe UI"
        font.pixelSize: 13
        verticalAlignment: Text.AlignVCenter
    }
    component Action: Rectangle {
        id: action
        property string label
        property bool active: false
        signal pressed()
        height: 30
        width: Math.max(34, caption.width + 22)
        radius: 5
        color: active ? (hit.containsMouse ? "#a4efda" : root.accent) :
                        (hit.containsMouse ? "#444a56" : "#2b3039")
        Label {
            id: caption
            anchors.centerIn: parent
            text: action.label
            font.weight: Font.DemiBold
            color: action.active ? "#111b19" : root.ink
        }
        MouseArea {
            id: hit
            anchors.fill: parent
            hoverEnabled: true
            cursorShape: Qt.PointingHandCursor
            onClicked: action.pressed()
        }
    }
    Shortcut { sequence: "Space"; onActivated: studio.toggle() }
    Shortcut { sequence: "Left"; onActivated: studio.seek(studio.frame - 1) }
    Shortcut { sequence: "Right"; onActivated: studio.seek(studio.frame + 1) }

    Row {
        x: 20; y: 12; spacing: 12
        Rectangle {
            width: 26; height: 26; radius: 6; color: root.accent
            Row {
                anchors.centerIn: parent; spacing: 3
                Repeater {
                    model: [15,10,6]
                    Rectangle { width: 3; height: modelData; y: 15-height; color: "#132e28"; radius: 1 }
                }
            }
        }
        Label { height: 26; text: "LibreStory"; font.pixelSize: 18; font.bold: true }
        Label { height: 26; text: "  /  "; color: "#626977" }
        Label { height: 26; text: "Multicam study"; color: root.muted; font.pixelSize: 14 }
    }
    Row {
        y: 10; anchors.right: parent.right; anchors.rightMargin: 20; spacing: 18
        Label { height: 30; text: studio.quality; color: root.accent; font.weight: Font.DemiBold }
        Label { height: 30; text: "30 fps    ·    48 kHz"; color: root.muted }
    }
    Rectangle {
        id: well
        y: 50; width: root.width; height: root.height - 348 - root.extra; color: "#090a0d"
        Monitor {
            objectName: "monitor"
            anchors.centerIn: parent
            width: Math.min(parent.width, parent.height * 16/9)
            height: width*9/16
            antialiasing: true
        }
    }
    Item {
        anchors.top: well.bottom; width: root.width; height: 54
        Label {
            x: 20; height: 54
            font.family: "Consolas"; font.pixelSize: 17; color: root.accent
            text: root.tc(studio.frame)
        }
        Label { x: 150; height: 54; text: studio.status; color: root.muted }
        Row {
            spacing: 6; anchors.centerIn: parent
            Action { label: "Start"; onPressed: studio.seek(0) }
            Action { label: "−1"; onPressed: studio.seek(studio.frame - 1) }
            Action { label: studio.running ? "Pause" : "Play"; width: 78; active: true; onPressed: studio.toggle() }
            Action { label: "+1"; onPressed: studio.seek(studio.frame + 1) }
            Action { label: studio.muted ? "Unmute" : "Mute"; onPressed: studio.silence() }
        }
        Label {
            anchors.right: parent.right; anchors.rightMargin: 20; height: 54
            text: "Worker   " + studio.cost; color: root.muted
        }
    }
    Rectangle {
        width: root.width; height: 244 + root.extra; anchors.bottom: parent.bottom; color: "#1d2027"
        Row {
            x: 20; y: 10; spacing: 8
            Label { text: "Sequence 01"; height: 30; width: 118; font.weight: Font.DemiBold }
            Action { visible: studio.layered; label: "V3"; active: studio.third; onPressed: studio.layer() }
            Action { label: "Inset"; active: studio.pip; onPressed: studio.inset() }
            Action { label: "LUT"; active: studio.grade; onPressed: studio.color() }
            Label { text: "    Roll first cut"; height: 30; color: root.muted }
            Action { label: "−"; onPressed: studio.edit(-1) }
            Label { text: root.cut + " f"; height: 30; width: 42; horizontalAlignment: Text.AlignHCenter }
            Action { label: "+"; onPressed: studio.edit(1) }
            Action { label: "Reset cut"; onPressed: studio.edit(-studio.roll) }
        }
        Label {
            anchors.right: parent.right; anchors.rightMargin: 20; y: 10; height: 30
            text: "00:00:12:00"; font.family: "Consolas"; color: root.muted
        }
        Label { visible: studio.layered; x: 20; y: 81; height: 30; color: root.muted; text: "V3    Cutaway" }
        Repeater {
            model: ["V2    Inset", "V1    Camera", "A1    Mix"]
            Label { x: 20; y: 81 + root.extra + index*48; height: 42; color: root.muted; text: modelData }
        }
        Item {
            id: tracks
            x: root.gutter; y: 50; width: parent.width - x - 20; height: 182 + root.extra
            Repeater {
                model: 12
                Item {
                    width: tracks.width / 12; x: index * width; height: tracks.height
                    Label { x: 4; text: root.two(index) + "s"; font.pixelSize: 11; color: root.muted }
                    Rectangle { y: 20; width: 1; height: parent.height-24; color: "#3a3f47" }
                }
            }
            Repeater {
                model: studio.layered ? 24 : 0
                Rectangle {
                    x: index * tracks.width / 24; width: tracks.width / 24 - 2
                    y: 31; height: 30; radius: 3
                    visible: index !== 5 && index !== 17
                    opacity: studio.third ? 1 : 0.22
                    color: index === 12 ? "#99502d" : "#38445a"
                    Label {
                        anchors.centerIn: parent
                        font.pixelSize: 11
                        text: index === 12 ? "REV" : root.two(index + 1)
                    }
                }
            }
            Repeater {
                model: 6
                Item {
                    id: shot
                    required property int index
                    property int begin: index === 1 ? root.cut : index*60
                    property int end: index === 0 ? root.cut : (index+1)*60
                    property bool angle: index % 2 === 0
                    x: begin*tracks.width/360; width: (end-begin)*tracks.width/360-2
                    height: 140; y: 31 + root.extra
                    Repeater {
                        model: 2
                        Rectangle {
                            y: index*48; width: shot.width; height: 42; radius: 4; clip: true
                            property bool a: index === 1 ? shot.angle : !shot.angle
                            opacity: index === 0 && !studio.pip ? 0.2 : 1
                            color: a ? "#324a72" : "#623f66"
                            Rectangle { width: 3; height: parent.height; color: parent.a ? "#83b4ff" : "#df9ce9" }
                            Label { x: 10; height: parent.height; text: parent.a ? "A  ·  HEVC" : "B  ·  AVC"; font.pixelSize: 12 }
                            Rectangle {
                                visible: index === 1 && shot.index !== 5
                                anchors.right: parent.right
                                width: tracks.width/30; height: parent.height
                                gradient: Gradient {
                                    orientation: Gradient.Horizontal
                                    GradientStop { position: 0; color: "#00ffffff" }
                                    GradientStop { position: 1; color: "#55ffffff" }
                                }
                            }
                        }
                    }
                    Rectangle {
                        y: 96; width: shot.width; height: 42; radius: 4; color: "#20493f"
                        Repeater {
                            model: Math.floor(shot.width/3)
                            Rectangle {
                                x: index*3; width: 2; anchors.verticalCenter: parent.verticalCenter
                                height: 2 + 30*Math.exp(-8*((index*3*24/tracks.width + shot.begin/15)%1))
                                color: "#7ad6b8"
                            }
                        }
                    }
                }
            }
            Rectangle {
                x: studio.frame*tracks.width/360; width: 2; height: 175 + root.extra; color: "#ffb568"
                Rectangle { width: 10; height: 10; radius: 2; x: -4; rotation: 45; color: parent.color }
            }
            MouseArea {
                anchors.fill: parent
                cursorShape: Qt.CrossCursor
                function jump(x) { studio.seek(Math.floor(x/width*360)) }
                onPressed: mouse => jump(mouse.x)
                onPositionChanged: mouse => { if (pressed) jump(mouse.x) }
            }
        }
    }
}
