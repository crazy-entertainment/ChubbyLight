import QtQuick

// Qt blocks clicks in the popup's own window. The rest of the chooser can be in other windows.
MouseArea {
    anchors.fill: parent
    z: 100
    visible: !!Look.activePopup && Look.activePopup.parent?.Window.window !== Window.window
    acceptedButtons: Qt.AllButtons
    onPressed: Look.activePopup?.close()
    onWheel: event => event.accepted = true
}
