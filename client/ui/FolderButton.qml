import QtQuick
import QtQuick.Controls.Basic as C

Press {
    id: folder
    property color ink: "#dedee9"
    width: 32; height: 32
    Accessible.name: qsTr("Open folder")
    C.ToolTip.visible: hovered
    C.ToolTip.text: Accessible.name
    background: Rectangle { radius: 8; color: folder.hovered ? Qt.rgba(folder.ink.r, folder.ink.g, folder.ink.b, 0.14) : "transparent" }
    onInkChanged: shape.requestPaint()
    contentItem: Canvas {
        id: shape
        onPaint: {
            const pen = getContext("2d")
            pen.reset()
            pen.translate((width - 24) / 2, (height - 24) / 2)
            pen.strokeStyle = folder.ink; pen.lineWidth = 1.5; pen.lineJoin = "round"
            pen.beginPath(); pen.moveTo(3,19); pen.lineTo(3,5); pen.lineTo(9,5)
            pen.lineTo(12,8); pen.lineTo(20,8); pen.lineTo(20,11)
            pen.moveTo(3,19); pen.lineTo(6,11); pen.lineTo(22,11); pen.lineTo(19,19)
            pen.closePath(); pen.stroke()
        }
    }
}
