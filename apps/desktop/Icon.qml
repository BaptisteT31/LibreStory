// SPDX-License-Identifier: GPL-3.0-only
import QtQuick
import QtQuick.Shapes

// A small drawing in lines, 16 by 16. Drawn here, so it needs no font and no file.
Item {
    id: icon
    property string name
    property color color: "#f1f4f7"
    readonly property var filled: ["play", "pause", "first", "last"]
    readonly property var lines: ({
        play: "M4 2 L13.5 8 L4 14 Z",
        pause: "M3.5 2 H6.5 V14 H3.5 Z M9.5 2 H12.5 V14 H9.5 Z",
        first: "M3 3 H4 V13 H3 Z M13 3 L6 8 L13 13 Z",
        last: "M12 3 H13 V13 H12 Z M3 3 L10 8 L3 13 Z",
        back: "M10 3.5 L5.5 8 L10 12.5",
        forward: "M6 3.5 L10.5 8 L6 12.5",
        undo: "M6 2.5 L2.5 6 L6 9.5 M2.5 6 H10 A3.5 3.5 0 0 1 10 13 H6",
        redo: "M10 2.5 L13.5 6 L10 9.5 M13.5 6 H6 A3.5 3.5 0 0 0 6 13 H10",
        split: "M5.6 5.4 L13.5 13 M5.6 10.6 L13.5 3 M2 4 A2 2 0 1 0 6 4 A2 2 0 1 0 2 4 M2 12 A2 2 0 1 0 6 12 A2 2 0 1 0 2 12",
        remove: "M3 4.5 H13 M6 4.5 V2.5 H10 V4.5 M4.5 4.5 L5 13.5 H11 L11.5 4.5",
        text: "M3 5 V3 H13 V5 M8 3 V13 M6 13 H10",
        blur: "M8 2 C5.5 5.5 4 7.5 4 10 A4 4 0 0 0 12 10 C12 7.5 10.5 5.5 8 2 Z",
        marker: "M4 14 V2.5 H12.5 L10 5.5 L12.5 8.5 H4",
        track: "M2 4 H14 M2 8 H14 M2 12 H8 M12 10 V14 M10 12 H14",
        "import": "M8 2 V10 M5 7 L8 10 L11 7 M2.5 10.5 V13.5 H13.5 V10.5",
        "export": "M8 10 V2 M5 5 L8 2 L11 5 M2.5 10.5 V13.5 H13.5 V10.5",
        subtitles: "M1.5 3 H14.5 V13 H1.5 Z M4 10.5 H8 M10 10.5 H12 M4 8 H6 M8 8 H12",
        globe: "M8 2 A6 6 0 1 0 8 14 A6 6 0 1 0 8 2 M2 8 H14 M8 2 C5 5 5 11 8 14 C11 11 11 5 8 2",
        folder: "M2 13 V3.5 H6.5 L8 5.5 H14 V13 Z",
        add: "M8 3 V13 M3 8 H13",
        less: "M3 8 H13",
        fit: "M2.5 3 V13 M13.5 3 V13 M5 8 H11 M6.5 6 L4.5 8 L6.5 10 M9.5 6 L11.5 8 L9.5 10",
        histogram: "M2 13.5 H14 M4 13 V9 M7 13 V4 M10 13 V7 M13 13 V11",
        seen: "M1.5 8 C4 3.5 12 3.5 14.5 8 C12 12.5 4 12.5 1.5 8 Z M6 8 A2 2 0 1 0 10 8 A2 2 0 1 0 6 8",
        hidden: "M1.5 8 C4 3.5 12 3.5 14.5 8 C12 12.5 4 12.5 1.5 8 Z M3 13.5 L13 2.5",
        heard: "M2 6 H4.5 L8 3 V13 L4.5 10 H2 Z M10.5 5.5 A3.5 3.5 0 0 1 10.5 10.5",
        silent: "M2 6 H4.5 L8 3 V13 L4.5 10 H2 Z M10.5 6 L14 10 M14 6 L10.5 10",
        locked: "M3.5 7 H12.5 V13.5 H3.5 Z M5.5 7 V5 A2.5 2.5 0 0 1 10.5 5 V7",
        open: "M3.5 7 H12.5 V13.5 H3.5 Z M5.5 7 V4.5 A2.5 2.5 0 0 1 10.3 3.6"
    })
    implicitWidth: 16
    implicitHeight: 16
    Shape {
        width: 16
        height: 16
        scale: icon.width / 16
        transformOrigin: Item.TopLeft
        preferredRendererType: Shape.CurveRenderer
        ShapePath {
            strokeColor: icon.filled.includes(icon.name) ? "transparent" : icon.color
            fillColor: icon.filled.includes(icon.name) ? icon.color : "transparent"
            strokeWidth: 1.4
            capStyle: ShapePath.RoundCap
            joinStyle: ShapePath.RoundJoin
            PathSvg { path: icon.lines[icon.name] ?? "" }
        }
    }
}
