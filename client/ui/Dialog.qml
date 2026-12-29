import QtQuick
import QtQuick.Controls.Basic as C

// A question in the middle of the window, over everything else.
C.Popup {
    modal: true; focus: true
    width: 500; padding: 27
    x: (parent.width - width) / 2; y: (parent.height - height) / 2
    C.Overlay.modal: Rectangle {
        color: "#9c080910"
        Behavior on opacity { NumberAnimation { duration: Look.speed } }
    }
    background: Rectangle { color: "#1b1c25"; radius: 20; border.color: "#4d4e57" }
    enter: Transition { NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Look.speed } }
    exit: Transition { NumberAnimation { property: "opacity"; to: 0; duration: Look.speed } }
}
