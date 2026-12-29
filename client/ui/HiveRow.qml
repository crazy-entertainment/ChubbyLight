import QtQuick
import QtQuick.Controls.Basic as C

Item {
    id: hiveRow
    default property alias actions: controls.data
    required property string title
    property string detail
    property var pinHome: null
    property string pinKey
    property bool separator: y > 0
    width: parent.width; height: detail ? Math.max(80, description.implicitHeight + 58) : 62
    Rectangle { width: parent.width; height: 1; visible: hiveRow.separator; color: "#30313d" }
    Label {
        id: caption
        y: hiveRow.detail ? 18 : (parent.height - height) / 2
        width: controls.x - 12 - (slot.active ? slot.width : 0)
        text: hiveRow.title; font.weight: 650
    }
    // Observe the whole row above its child controls, without taking their clicks.
    Item {
        anchors.fill: parent; z: 2; visible: slot.active
        HoverHandler { id: over; blocking: false }
    }
    Loader {
        id: slot
        active: !!hiveRow.pinHome && !!hiveRow.pinKey
        x: Math.min(caption.width, caption.implicitWidth) + 1
        y: Math.round(caption.y + (caption.height - height) / 2)
        width: 32; height: 32
        sourceComponent: Press {
            id: pin
            objectName: "pin-" + hiveRow.pinKey
            readonly property bool pinned: !!hiveRow.pinHome?.pinned(hiveRow.pinKey)
            text: pinned ? qsTr("Remove from stream options") : qsTr("Pin to stream options")
            Accessible.name: text + " · " + hiveRow.title
            Accessible.checkable: true; Accessible.checked: pinned
            C.ToolTip.visible: hovered || visualFocus
            C.ToolTip.delay: 400
            C.ToolTip.text: text
            onClicked: hiveRow.pinHome.togglePin(hiveRow.pinKey)
            background: Item {}
            contentItem: Item {
                opacity: pin.pinned || over.hovered || pin.hovered || pin.visualFocus ? 1 : 0
                Behavior on opacity { NumberAnimation { duration: Look.speed } }
                Canvas {
                    anchors.centerIn: parent
                    width: 16; height: 16; rotation: 35
                    readonly property bool filled: pin.pinned
                    readonly property color ink: pin.hovered || pin.visualFocus ? "#d2c6ff" : filled ? "#ac9bd9" : "#9999ae"
                    onVisibleChanged: if (visible) requestPaint()
                    onAvailableChanged: if (available) requestPaint()
                    onInkChanged: requestPaint()
                    onFilledChanged: requestPaint()
                    onPaint: {
                        const p = getContext("2d")
                        p.reset()
                        p.strokeStyle = p.fillStyle = ink
                        p.lineWidth = 1.2; p.lineJoin = p.lineCap = "round"
                        p.beginPath(); p.moveTo(4,2); p.lineTo(12,2); p.lineTo(10.5,4); p.lineTo(10.5,7)
                        p.lineTo(13,10); p.lineTo(3,10); p.lineTo(5.5,7); p.lineTo(5.5,4); p.closePath()
                        if (filled) p.fill()
                        p.moveTo(8,10); p.lineTo(8,15); p.stroke()
                    }
                }
            }
        }
    }
    Label { id: description; y: 43; width: controls.x - 12; text: hiveRow.detail; wrapMode: Text.Wrap; color: "#b9bbcc"; font.pixelSize: 13 }
    Row { id: controls; x: parent.width - width; y: Math.round((parent.height - height) / 2); spacing: 12 }
}
