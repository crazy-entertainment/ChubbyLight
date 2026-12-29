import QtQuick

Press {
    id: toggle
    required property bool on
    property bool trailing: false
    implicitWidth: text ? contentItem.implicitWidth + 29 : 30
    implicitHeight: 30
    leftPadding: 29
    Accessible.role: Accessible.CheckBox
    Accessible.checkable: true
    Accessible.checked: on
    background: Item {
        Rectangle {
            width: 18; height: 18; radius: 5
            x: toggle.trailing ? parent.width - 35 : toggle.text ? 0 : 6
            y: (parent.height - height) / 2
            color: toggle.on ? "#bbabff" : "transparent"
            border.color: toggle.on || toggle.hovered ? "#bbabff" : "#87899f"
            Canvas {
                anchors.fill: parent
                visible: toggle.on
                onVisibleChanged: if (visible) requestPaint()
                onPaint: {
                    const pen = getContext("2d")
                    pen.reset()
                    pen.strokeStyle = "#211937"
                    pen.lineWidth = 2
                    pen.lineJoin = pen.lineCap = "round"
                    pen.moveTo(4.5, 9); pen.lineTo(8, 12.5); pen.lineTo(13.5, 5.5)
                    pen.stroke()
                }
            }
        }
    }
    contentItem: Label { text: toggle.text; font.weight: 600; color: toggle.hovered ? "#cabfff" : "#f6f5fc" }
}
