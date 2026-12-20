// SPDX-License-Identifier: GPL-3.0-only
import QtQuick

Rectangle {
    id: scene
    width: 960
    height: 540
    color: "#15191e"
    property int step: 0
    property int frames: 0
    property var spans: []
    readonly property int offset: step * 41 % 95000
    readonly property real zoom: 0.45 + (Math.floor(step / 100) % 3) * 0.22
    readonly property int first: Math.floor(offset / 120)
    Text {
        x: 28
        y: 18
        text: "LibreStory     /     Timeline benchmark"
        color: "#f1f4f7"
        font { family: "Segoe UI"; pixelSize: 18; weight: Font.DemiBold }
    }
    Column {
        x: 28
        y: 63
        spacing: 6
        Text { text: "10,000 clips     •     12 tracks"; color: "#91a1b5" }
        Text { text: "Viewport updates     " + scene.step; color: "#91a1b5" }
        Text { text: "Decoded frames       " + scene.frames; color: "#91a1b5" }
    }
    Text {
        x: 28
        y: 150
        text: "Independent playback load    /    1080p source"
        color: "#91a1b5"
    }
    Rectangle {
        y: 192
        width: 960
        height: 348
        color: "#20262e"
        Repeater {
            model: 12
            delegate: Rectangle {
                required property int index
                x: 58
                y: 29 + index * 26
                width: 900
                height: 23
                color: "#12171b"
                Text {
                    x: -42
                    y: 4
                    text: (parent.index % 2 ? "A" : "V") + (Math.floor(parent.index/2)+1)
                    color: "#aebacd"
                    font { family: "Consolas"; pixelSize: 12 }
                }
            }
        }
        Item {
            x: 58
            width: 900
            height: 348
            clip: true
            Repeater {
                model: 18
                delegate: Item {
                    id: column
                    required property int index
                    readonly property int slot: scene.first + index
                    x: Math.floor((slot * 120 - scene.offset) * scene.zoom)
                    visible: x < 900
                    Text {
                        y: 6
                        color: "#aebacd"
                        text: (column.slot * 4) + "s"
                        font { family: "Consolas"; pixelSize: 12 }
                    }
                    Repeater {
                        model: 12
                        delegate: Rectangle {
                            required property int index
                            readonly property int clipId: column.slot * 12 + index
                            y: 29 + index * 26
                            width: Math.floor((scene.spans[clipId] || 80) * scene.zoom) - 1
                            height: 23
                            color: index % 2 ? "#19665f" : "#305981"
                            Text {
                                x: 4
                                y: 4
                                color: "#f1f4f7"
                                text: parent.clipId
                                font { family: "Consolas"; pixelSize: 12 }
                            }
                        }
                    }
                }
            }
        }
        Rectangle { x: 480; y: 3; width: 2; height: 340; color: "#ffb363" }
    }
}
