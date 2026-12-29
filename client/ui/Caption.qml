import QtQuick

Press {
    id: caption
    required property string glyph
    property color hover: "#33ffffff"
    width: 40; height: 30
    focusPolicy: Qt.NoFocus
    background: Rectangle {
        radius: 8; color: caption.hovered ? caption.hover : "transparent"
        Behavior on color { ColorAnimation { duration: Look.speed } }
    }
    contentItem: Label { text: caption.glyph; font.family: "Segoe MDL2 Assets"; font.pixelSize: 10; horizontalAlignment: Text.AlignHCenter }
}
