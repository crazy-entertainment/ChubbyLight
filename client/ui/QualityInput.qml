import QtQuick
import QtQuick.Controls.Basic as C

// Shared by Custom… in monitor settings and the editable value in stream options.
NumberInput {
    id: entry
    required property var root
    required property var option
    required property string scope
    required property int current
    property int pixelWidth: 0
    property bool compact: false
    signal dismissed()
    readonly property bool size: option.key === "resolution"
    readonly property bool dimensions: size && (!compact || pixelWidth > 0)
    readonly property int scaleBy: option.scale || 1
    readonly property string saved: dimensions
        ? root.resolutionLabel(pixelWidth || root.streamWidth(current), current) : String(current / scaleBy)
    readonly property var pair: dimensions ? text.trim().split(/\s*[xX×]\s*/) : []
    readonly property int number: dimensions ? Number(pair[1]) : Math.round(Number(text.replace(",", ".")) * scaleBy)
    readonly property bool valid: acceptableInput && (dimensions
        ? pair.length === 2 && root.validSize(Number(pair[0]), number) : root.validQuality(option, number))
    property string editingScope
    Accessible.name: dimensions ? qsTr("Width x height in pixels") : option.title + option.unit
    Component.onCompleted: text = saved
    onSavedChanged: if (!activeFocus) text = saved
    inputMethodHints: dimensions ? Qt.ImhNoPredictiveText : Qt.ImhFormattedNumbersOnly
    validator: RegularExpressionValidator {
        regularExpression: entry.dimensions ? /[0-9]{0,4}\s*([xX×]\s*[0-9]{0,4})?/
            : entry.scaleBy === 1 ? /[0-9]{0,4}/ : /[0-9]{0,3}([.,][0-9]{0,3})?/
    }
    horizontalAlignment: compact ? TextInput.AlignRight : TextInput.AlignLeft
    leftPadding: compact ? 6 : 12
    rightPadding: unit.width + 9
    color: activeFocus && !valid ? "#ffa19b" : "#d0bfff"
    font.family: "Segoe UI Variable"; font.pixelSize: compact ? 16 : 14; font.weight: 600
    onActiveFocusChanged: {
        if (activeFocus) {
            editingScope = scope
        } else {
            if (valid && text !== saved && editingScope === scope)
                root.changeQuality(scope, option.key, number, dimensions ? Number(pair[0]) : undefined)
            text = saved
        }
    }
    Keys.priority: Keys.BeforeItem
    Keys.onEscapePressed: { text = saved; dismissed() }
    onAccepted: if (valid) dismissed()
    C.ToolTip.visible: activeFocus && !valid
    C.ToolTip.text: dimensions ? qsTr("Use even dimensions, e.g. 1920 x 1080. Width 64–8192, height 360–4320.") : option.hint
    background: Rectangle {
        radius: 7; color: entry.activeFocus || entry.hovered ? "#363348" : "#272836"
        border.color: entry.activeFocus ? "#b59aff" : "transparent"
    }
    Label {
        id: unit
        anchors.right: parent.right; anchors.rightMargin: 8; height: parent.height
        text: entry.dimensions ? "" : entry.option.unit; font.pixelSize: 14; color: "#c6b8eb"
    }
}
