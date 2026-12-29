import QtQuick
import QtQuick.Controls.Basic as C

// One click selects a number for replacement. A click on empty space finishes
// the edit too, even though the background cannot take keyboard focus.
C.TextField {
    id: entry
    selectByMouse: true
    onActiveFocusChanged: {
        if (activeFocus) selectAll()
        else deselect()
    }

    MouseArea {
        id: outside
        parent: entry.Window.contentItem
        anchors.fill: parent
        visible: entry.activeFocus
        z: (C.Overlay.overlay?.z ?? 0) + 1
        acceptedButtons: Qt.AllButtons
        onPressed: event => {
            // Leave the press for the button, slider or picker underneath.
            event.accepted = false
            if (!entry.contains(entry.mapFromItem(outside, event.x, event.y)))
                entry.focus = false
        }
    }
}
