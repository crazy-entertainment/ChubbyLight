import QtQuick

Item {
    id: rule
    required property var root
    property var pc
    readonly property string current: pc ? pc.rule || "default" : root.defaultRule
    readonly property var options: ["default", "instant", "ask", "pin", "password", "block"].slice(pc ? 0 : 1)
    readonly property string target: pc?.id || ""
    onTargetChanged: if (choice?.popup.visible) choice.popup.close()
    x: 21; width: parent.width - 42; height: 44
    enabled: root.serviceReady
    opacity: enabled ? 1 : 0.55
    Label {
        id: title
        y: rule.pc ? Math.round((parent.height - height) / 2) : 0
        font.weight: 650
        width: change.x - 12
        text: rule.pc ? rule.pc.name : qsTr("How devices connect by default")
    }
    Label {
        y: 25; width: change.x - 12
        color: "#b9bbcc"; font.pixelSize: 13
        visible: !rule.pc
        text: qsTr("Choose whether viewers need your approval, a PIN or a password.")
    }
    Action {
        id: change
        objectName: rule.objectName + "Password"
        visible: rule.current === "password"
        x: visible ? choice.x - width - 12 : choice.x
        text: qsTr("Change password")
        onClicked: root.askPassword(rule.pc)
    }
    Picker {
        id: choice
        anchors.right: parent.right
        objectName: rule.objectName + "Picker"
        anchors.verticalCenter: parent.verticalCenter
        Accessible.name: title.text
        model: [qsTr("Use default"), qsTr("Connect instantly"), qsTr("Ask each time"), qsTr("Require PIN"),
                qsTr("Require password"), qsTr("Block")].slice(rule.pc ? 0 : 1)
        currentIndex: rule.options.indexOf(rule.current)
        onActivated: i => {
            // Show the saved rule until the service confirms a change.
            currentIndex = Qt.binding(() => rule.options.indexOf(rule.current))
            const next = rule.options[i]
            if (next === "password") root.askPassword(rule.pc)
            else if (next !== rule.current) root.ruleRequested(rule.target, next, "")
        }
    }
}
