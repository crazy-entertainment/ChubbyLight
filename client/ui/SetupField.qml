import QtQuick
import QtQuick.Controls.Basic as C

C.TextField {
    id: field
    signal confirmed()
    Keys.onReturnPressed: confirmed()
    Keys.onEnterPressed: confirmed()
    height: 39; leftPadding: 13
    echoMode: TextInput.Password
    passwordMaskDelay: 0
    maximumLength: 1024
    color: "#f6f5fc"
    font.family: "Segoe UI Variable"; font.pixelSize: 14
    background: Rectangle {
        radius: 10; color: "#242531"
        border.color: field.activeFocus ? "#bbabff" : "#30313d"
    }
}
