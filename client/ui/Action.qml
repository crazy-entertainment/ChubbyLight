import QtQuick

Press {
    id: button
    property bool primary
    implicitWidth: contentItem.implicitWidth + 32
    implicitHeight: 43
    opacity: enabled ? 1 : 0.55
    background: Rectangle {
        radius: button.width === button.height ? width / 2 : 11
        color: button.primary ? (button.hovered ? "#cbbfff" : "#bbabff")
                              : (button.hovered ? "#323445" : "#242531")
        border.color: button.primary ? "transparent" : button.hovered ? "#69687a" : "#30313d"
        Behavior on color { ColorAnimation { duration: Look.speed } }
    }
    contentItem: Label {
        text: button.text
        font.weight: 550
        font.letterSpacing: -0.35
        color: button.primary ? "#1b1236" : "#f6f5fc"
        horizontalAlignment: Text.AlignHCenter
    }
}
