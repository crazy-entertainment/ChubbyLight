import QtQuick
import QtQuick.Controls.Basic as C

C.TextField {
    id: entry
    width: parent.width; height: 44; leftPadding: 14
    Accessible.name: placeholderText
    echoMode: TextInput.Password
    passwordMaskDelay: 0
    maximumLength: 1024
    color: "#f6f5fc"; placeholderTextColor: "#b9bbcc"
    font.family: "Segoe UI Variable"; font.pixelSize: 15
    background: Rectangle { radius: 10; color: "#12131a"; border.color: entry.activeFocus ? "#bbabff" : "#30313d" }
    onVisibleChanged: if (!visible) clear()
}
