pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

C.Popup {
    id: editor
    objectName: "qualityBox"
    required property var root
    property var side: null
    readonly property string scope: side ? root.computerKey + "-" + side.id : root.primaryKey
    readonly property var local: side ? side.local : root.destination
    readonly property var inherited: root.localQualityFor(local)
    readonly property var values: root.qualityFor(local, scope)
    readonly property var own: root.presets[scope] || ({})
    width: Math.min(356, parent.width - 12)
    x: Math.round((parent.width - width) / 2)
    y: 12
    padding: 20
    onAboutToShow: Look.openPopup(editor)
    onClosed: if (Look.activePopup === editor) Look.activePopup = null
    modal: true
    focus: true
    C.Overlay.modal: Rectangle { color: "#66080a12" }
    closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnPressOutside
    Connections {
        target: editor.root
        function onPanelChanged() { editor.close() }
        function onLayoutKeyChanged() { editor.close() }
        function onDisplaysChanged() { editor.close() }
    }
    background: Rectangle { radius: 18; color: "#1b1c26"; border.color: "#41424e" }
    contentItem: Column {
        spacing: 14
        Item {
            width: parent.width; height: 36
            Label {
                width: parent.width - 42; height: parent.height
                text: editor.side?.name || editor.root.sourceName
                font.pixelSize: 21; font.weight: 600; font.letterSpacing: -0.6
            }
            Press {
                id: done
                objectName: "qualityDone"
                anchors.right: parent.right
                width: 32; height: 32
                text: qsTr("Close")
                onClicked: editor.close()
                background: Rectangle { radius: 16; color: done.hovered ? "#404150" : "#292a36" }
                contentItem: Label {
                    text: "×"; font.pixelSize: 22; color: "#d7d8e0"
                    horizontalAlignment: Text.AlignHCenter
                }
            }
        }
        Repeater {
            model: editor.root.qualityFields
            Column {
                id: field
                required property var modelData
                readonly property string key: modelData.key
                readonly property int current: editor.values[key]
                function format(q) {
                    return key === "resolution" && q.pixelWidth ? editor.root.resolutionLabel(q.pixelWidth, q.resolution)
                        : q[key] / (modelData.scale || 1) + modelData.unit
                }
                width: parent.width; spacing: 2
                Item {
                    width: parent.width; height: 26
                    Label {
                        height: parent.height
                        text: field.modelData.title
                        color: "#d0d1de"; font.pixelSize: 14
                    }
                    Press {
                        id: reset
                        objectName: "inherit-" + field.key
                        anchors.right: entry.left; anchors.rightMargin: 6
                        visible: !!editor.own[field.key]
                        width: 26; height: 26
                        text: qsTr("Reset %1 to %2").arg(field.modelData.title).arg(field.format(editor.inherited))
                        C.ToolTip.visible: hovered || visualFocus
                        C.ToolTip.text: text
                        onClicked: editor.root.changeQuality(editor.scope, field.key, null)
                        contentItem: Label {
                            text: "\ue7a7"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 12
                            color: reset.hovered ? "#ffffff" : "#a6a6bd"; horizontalAlignment: Text.AlignHCenter
                        }
                    }
                    QualityInput {
                        id: entry
                        objectName: "amount-" + field.key
                        anchors.right: parent.right; height: 30; width: dimensions ? 148 : 106
                        anchors.verticalCenter: parent.verticalCenter
                        compact: true
                        root: editor.root; option: field.modelData; scope: editor.scope
                        current: field.current
                        pixelWidth: editor.values.pixelWidth || 0
                        onDismissed: editor.contentItem.forceActiveFocus()
                    }
                }
                QualitySlider {
                    objectName: "quality-" + field.key
                    Accessible.name: field.modelData.title
                    Accessible.description: field.format(editor.values)
                    width: parent.width; height: 26
                    steps: field.modelData.values; current: field.current
                    onPicked: amount => editor.root.changeQuality(editor.scope, field.key, amount)
                }
            }
        }
    }
}
