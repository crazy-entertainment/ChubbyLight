import QtQuick

// What is about to happen, as [title, text].
Column {
    id: rows
    property var model: []
    property string prefix
    spacing: 9
    Repeater {
        model: rows.model
        Item {
            id: summary
            required property var modelData
            width: rows.width
            height: Math.max(19, value.implicitHeight)
            SetupLabel { height: 19; color: "#a3a5b7"; text: summary.modelData[0] }
            SetupLabel {
                id: value
                objectName: rows.prefix + summary.modelData[0]
                x: parent.width * 0.32; width: parent.width - x
                wrapMode: Text.Wrap
                font.weight: 550; text: summary.modelData[1]
            }
        }
    }
}
