import QtQuick
import QtQuick.Templates as T

T.Button {
    id: press
    hoverEnabled: true
    Accessible.name: text
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    Keys.onReturnPressed: click()
    Keys.onEnterPressed: click()
    scale: down ? 0.97 : 1
    Behavior on scale { NumberAnimation { duration: Look.speed } }
    Rectangle {
        anchors.fill: parent
        anchors.margins: -4
        color: "transparent"
        radius: 12
        border.width: 2
        border.color: "#d4c9ff"
        visible: press.visualFocus
    }
}
