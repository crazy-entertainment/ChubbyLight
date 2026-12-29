import QtQuick

// A whole number from 1 on, with its unit and what is usual beside it. It counts as soon as one leaves the field or presses Enter.
Item {
    id: field
    property string saved
    property int usual
    property int most
    property string unit
    property alias text: entry.text
    signal chosen(string number)
    width: parent.width; height: 39
    onSavedChanged: entry.text = saved
    NumberInput {
        id: entry
        width: 74; height: 39
        text: field.saved
        Accessible.name: field.Accessible.name
        horizontalAlignment: TextInput.AlignRight; rightPadding: 12
        inputMethodHints: Qt.ImhDigitsOnly
        validator: RegularExpressionValidator { regularExpression: /[0-9]{0,3}/ }
        color: "#f6f5fc"
        font.family: "Segoe UI Variable"; font.pixelSize: 14
        background: Rectangle { radius: 9; color: entry.hovered || entry.activeFocus ? "#323445" : "#242531"; border.color: entry.activeFocus ? "#bbabff" : "#30313d" }
        onAccepted: focus = false
        onActiveFocusChanged: {
            if (activeFocus) return
            // Empty means the usual one again.
            const number = String(text === "" ? field.usual : Math.max(1, Math.min(field.most, Number(text))))
            text = number
            if (number !== field.saved) field.chosen(number)
        }
    }
    Label { x: 86; height: parent.height; verticalAlignment: Text.AlignVCenter; text: field.unit }
    Label {
        anchors.right: parent.right
        height: parent.height; verticalAlignment: Text.AlignVCenter
        color: "#b9bbcc"; font.pixelSize: 13; text: qsTr("usual %1").arg(field.usual)
    }
}
