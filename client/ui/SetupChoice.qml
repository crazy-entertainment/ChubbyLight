import QtQuick
import QtQuick.Templates as T

// A box to tick in Setup.
T.CheckBox {
    id: choice
    checked: true
    opacity: enabled ? 1 : 0.5
    hoverEnabled: true
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    implicitHeight: 25
    leftPadding: 27
    indicator: Rectangle {
        width: 18
        height: 18
        y: 3
        radius: 2
        color: choice.checked ? (choice.hovered ? "#cbbfff" : "#bbabff") : "#242531"
        border.color: choice.visualFocus ? "white" : choice.checked ? "transparent" : "#8c8fa1"
        border.width: choice.visualFocus ? 2 : 1
        Canvas {
            anchors.fill: parent
            visible: choice.checked
            onPaint: {
                const c = getContext("2d")
                c.strokeStyle = "#393943"
                c.lineWidth = 2.8
                c.beginPath()
                c.moveTo(3, 9)
                c.lineTo(7, 13)
                c.lineTo(15, 4)
                c.stroke()
            }
        }
    }
    contentItem: SetupLabel { text: choice.text }
}
