import QtQuick

Rectangle {
    id: message
    required property var root
    // Whether a stream has just ended.
    required property bool over
    anchors.horizontalCenter: parent.horizontalCenter
    anchors.bottom: parent.bottom; anchors.bottomMargin: 26
    visible: opacity > 0
    opacity: !root.interrupted && !root.leaving && (over || (root.notice && !root.busy)) ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: Look.speed } }
    radius: 12; color: root.notice ? "#382328" : "#ece9ff"
    readonly property int beside: !root.notice ? 40 : settings.visible ? 90 + settings.width : 76
    width: Math.min(status.implicitWidth + beside, root.width - 64)
    height: Math.max(status.height, settings.visible ? settings.height : 0) + 24
    Label {
        id: status
        x: 20; anchors.verticalCenter: parent.verticalCenter; width: parent.width - message.beside
        Accessible.role: Accessible.AlertMessage
        Accessible.name: text
        text: root.notice || qsTr("Stream disconnected")
        color: root.notice ? "#ffaaa6" : "#211a39"
        wrapMode: Text.Wrap
    }
    Action {
        id: settings
        objectName: "networkSettings"
        visible: root.publicNetwork && root.notice === root.errorText && !!root.notice
        x: parent.width - width - 48; anchors.verticalCenter: parent.verticalCenter
        height: 34
        text: qsTr("Settings")
        onClicked: root.networkRequested()
    }
    Press {
        objectName: "dismissNotice"
        visible: !!root.notice
        x: parent.width - width - 10; anchors.verticalCenter: parent.verticalCenter
        width: 28; height: 28
        text: qsTr("Dismiss message")
        contentItem: Label { text: "✕"; font.pixelSize: 13; horizontalAlignment: Text.AlignHCenter; color: parent.hovered ? "white" : "#ffaaa6" }
        onClicked: root.dismissNotice()
    }
}
