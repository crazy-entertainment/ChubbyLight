import QtQuick

Picker {
    id: picker
    anchors.right: parent.right
    width: Math.min(parent.width * 0.65, Math.max(90, Math.ceil(contentItem.implicitWidth) + leftPadding + rightPadding + 2))
    height: Math.max(26, contentItem.implicitHeight + 6)
    textRole: "label"; valueRole: "key"
    required property string sourceName
    displayText: {
        const screen = model?.[currentIndex]
        if (!screen) return qsTr("Choose a monitor")
        const duplicate = model.some(other => other.key !== screen.key && other.title === screen.title)
        const name = duplicate ? screen.label : screen.title
        return screen.title === sourceName ? qsTr("%1 (here!)").arg(name) : name
    }
    onModelChanged: if (popup?.visible) popup.close()
    palette.buttonText: "#dacbff"
    font.pixelSize: 13
    leftPadding: 8; rightPadding: 33
    menuWidth: Math.max(width, 190, implicitContentWidth + 60)
    implicitContentWidthPolicy: Picker.WidestText
    contentItem: Label {
        text: picker.displayText
        color: picker.palette.buttonText
        font: picker.font
        elide: Text.ElideNone
        wrapMode: Text.Wrap
    }

    Instantiator {
        objectName: "monitorBadges"
        active: picker.visible && picker.popup.visible
        model: picker.model
        delegate: Window {
            required property var modelData
            readonly property var area: modelData.area
            flags: Qt.ToolTip | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.NoDropShadowWindowHint
                   | Qt.WindowTransparentForInput | Qt.WindowDoesNotAcceptFocus
            color: "transparent"
            width: 92; height: 76
            x: area ? area.x + area.width - width - 24 : 0
            y: area ? area.y + area.height - height - 64 : 0
            visible: !!area
            Rectangle {
                anchors.fill: parent
                radius: 14; color: "#f21b1c25"; border.color: "#bbabff"
                Label {
                    anchors.centerIn: parent
                    objectName: "monitorNumber"
                    text: modelData.number
                    font.pixelSize: 44; font.weight: 600
                }
            }
        }
    }
}
