pragma ComponentBehavior: Bound
import QtQuick

// Windows' own arrangement: true positions, proportions and numbers. One editor below follows the selection.
Item {
    id: map
    required property var root
    property string key
    readonly property var current: root.displays.find(d => d.key === key) || root.displays.find(d => d.device === root.here) || root.displays[0]
    readonly property var bounds: root.displays.map((d, i) => d.bounds || Qt.rect(i * 1920, 0, 1920, 1080))
    readonly property real minX: Math.min(...bounds.map(b => b.x))
    readonly property real minY: Math.min(...bounds.map(b => b.y))
    readonly property real spanX: Math.max(1, Math.max(...bounds.map(b => b.x + b.width)) - minX)
    readonly property real spanY: Math.max(1, Math.max(...bounds.map(b => b.y + b.height)) - minY)
    // A single monitor stays the size it would have next to others.
    readonly property real ratio: Math.min(width / spanX, 230 / spanY, 230 / Math.max(1920, ...bounds.map(b => b.width)))
    function describe(d) {
        if (!d) return ""
        const size = d.nativeWidth > 0 && d.nativeHeight > 0
            ? map.root.resolutionLabel(d.nativeWidth, d.nativeHeight, d) : ""
        const refresh = d.refreshHz > 1 ? qsTr("%1 Hz").arg(d.refreshHz) : ""
        const scaled = d.bounds && (d.nativeWidth !== d.bounds.width || d.nativeHeight !== d.bounds.height)
        const maximum = !(d.maxHz > d.refreshHz) ? "" : scaled
            ? qsTr("%1 Hz max at %2 x %3").arg(d.maxHz).arg(d.bounds.width).arg(d.bounds.height)
            : qsTr("%1 Hz max").arg(d.maxHz)
        return [size, refresh, maximum, d.primary ? qsTr("Main display") : ""].filter(t => t).join(" · ")
    }
    height: root.displays.length ? Math.round(spanY * ratio) + 36 : 0
    Repeater {
        model: root.displays
        Press {
            id: monitorTile
            required property var modelData
            required property int index
            readonly property rect bounds: map.bounds[index] || Qt.rect(0, 0, 1920, 1080)
            readonly property bool selected: map.current?.key === modelData.key
            objectName: "display-" + modelData.key
            text: qsTr("Monitor %1, %2").arg(modelData.number).arg(modelData.title)
            Accessible.role: Accessible.RadioButton
            Accessible.checked: selected
            x: Math.round((map.width - map.spanX * map.ratio) / 2 + (bounds.x - map.minX) * map.ratio)
            y: Math.round(20 + (bounds.y - map.minY) * map.ratio)
            width: Math.round(bounds.width * map.ratio) - 3; height: Math.round(bounds.height * map.ratio) - 3
            onClicked: map.key = modelData.key
            background: Rectangle {
                radius: 8
                color: monitorTile.selected ? "#4b3f73" : monitorTile.hovered ? "#323445" : "#2a2b34"
                border.color: monitorTile.selected ? "#bbabff" : "#3c3d46"
                Behavior on color { ColorAnimation { duration: Look.speed } }
            }
            contentItem: Column {
                topPadding: Math.max(2, (monitorTile.height - number.height - (caption.visible ? caption.height : 0)) / 2)
                Label {
                    id: number
                    width: parent.width; height: 28; horizontalAlignment: Text.AlignHCenter
                    text: monitorTile.modelData.number; font.pixelSize: 22; font.weight: 600
                }
                Label {
                    id: caption
                    visible: monitorTile.height >= 58
                    width: parent.width; height: 18; leftPadding: 6; rightPadding: 6; horizontalAlignment: Text.AlignHCenter
                    text: monitorTile.modelData.title; font.pixelSize: 12; color: monitorTile.selected ? "#e6deff" : "#b9bbcc"
                }
            }
        }
    }
}
