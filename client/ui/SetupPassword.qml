import QtQuick

// A new password, entered twice. It is only handed on when it is needed, and forgotten as soon as Setup is done with it.
Item {
    id: entry
    required property bool needed
    required property string label
    // Setup is about to use it.
    property bool used
    property bool forgotten
    signal confirmed()
    readonly property bool mismatch: confirmation.length > 0 && secret.text !== confirmation.text
    readonly property bool valid: !needed || (secret.length > 0 && secret.text === confirmation.text)
    readonly property string password: needed && used ? secret.text : ""
    height: 65
    visible: needed
    function clear() {
        secret.clear()
        confirmation.clear()
    }
    onNeededChanged: if (!needed) clear()
    onForgottenChanged: if (forgotten) clear()
    component Secret: SetupField { y: 26; width: (entry.width - 12) / 2; onConfirmed: entry.confirmed() }
    SetupLabel { height: 20; color: "#a3a5b7"; font.pixelSize: 13; text: entry.label }
    Secret { id: secret; objectName: entry.objectName + "Password"; Accessible.name: entry.label }
    SetupLabel {
        x: confirmation.x; height: 20; font.pixelSize: 13
        color: entry.mismatch ? "#ffaaa6" : "#a3a5b7"
        text: entry.mismatch ? qsTr("Passwords don’t match") : qsTr("Confirm password")
    }
    Secret {
        id: confirmation
        objectName: entry.objectName + "PasswordConfirm"
        x: secret.width + 12
        Accessible.name: qsTr("Confirm %1").arg(entry.label)
        Accessible.description: entry.mismatch ? qsTr("Passwords don’t match") : ""
    }
}
