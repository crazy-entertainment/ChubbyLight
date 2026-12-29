import QtQuick

// One rule with its choices, as [value, text].
Item {
    id: rule
    required property string label
    required property var options
    readonly property string value: options[picker.currentIndex]?.[0] || ""
    readonly property string description: picker.currentText
    property bool busy
    height: 65
    SetupLabel { height: 20; color: "#a3a5b7"; font.pixelSize: 13; text: rule.label }
    Picker {
        id: picker
        objectName: rule.objectName + "Picker"
        y: 26; width: parent.width
        Accessible.name: rule.label
        enabled: !rule.busy && count > 1
        model: rule.options.map(option => option[1])
        indicator.visible: count > 1
        palette.buttonText: "#babac8"
    }
}
