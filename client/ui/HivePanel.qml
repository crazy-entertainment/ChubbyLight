import QtQuick

Rectangle {
    default property alias rows: list.data
    id: panel
    property string heading
    property string buttonName
    property bool expanded: !heading
    property bool animateHeight: !!heading
    width: parent.width; height: list.y + (expanded ? list.height : 0) + 4
    Behavior on height { enabled: panel.animateHeight; NumberAnimation { duration: Look.speed; easing.type: Easing.OutCubic } }
    clip: animateHeight
    color: "#1b1c25"; radius: 16; border.color: "#30313d"
    Press {
        id: header
        objectName: panel.buttonName
        visible: !!panel.heading
        x: 12; y: 4; width: parent.width - 24; height: visible ? 54 : 0
        text: panel.heading
        Accessible.checkable: true; Accessible.checked: panel.expanded
        onClicked: panel.expanded = !panel.expanded
        background: Rectangle { radius: 10; color: header.hovered ? "#242531" : "transparent" }
        contentItem: Label {
            leftPadding: 9; text: panel.heading; font.weight: 650
            Label {
                x: parent.width - 30; height: parent.height
                font.family: "Segoe MDL2 Assets"; font.pixelSize: 13; text: "\ue70d"; color: "#bbabff"
                rotation: panel.expanded ? 180 : 0
                Behavior on rotation { NumberAnimation { duration: Look.speed } }
            }
        }
    }
    Column { id: list; x: 21; y: header.height + 4; width: parent.width - 42; visible: panel.expanded || panel.height > y + 4; enabled: panel.expanded }
}
