import QtQuick
import QtQuick.Controls.Basic as C

// The summary and the switches both reflect confirmed permissions, never a pending click.
Column {
    id: switches
    required property var home
    required property string prefix
    required property var allowed
    required property string purpose
    property var detail: () => ""
    property bool shown: true
    property Component selector
    readonly property int permitted: home.computers.filter(pc => allowed(pc.id)).length
    visible: shown && home.computers.length > 0
    width: parent.width
    bottomPadding: 6
    signal switched(string pc, bool on)

    Rectangle { width: parent.width; height: 1; color: "#30313d" }
    Press {
        id: devices
        objectName: switches.prefix + "devices"
        width: parent.width; height: 48
        checkable: true
        readonly property string summary: qsTr("%1 of %2 allowed").arg(switches.permitted).arg(switches.home.computers.length)
        text: qsTr("Device access")
        Accessible.name: text + ", " + summary
        Accessible.expandable: true
        Accessible.expanded: checked
        scale: 1
        background: Rectangle {
            x: -9; y: 5; width: devices.width + 18; height: devices.height - 10
            radius: 8
            color: devices.down ? "#303041" : devices.hovered ? "#252632" : "transparent"
        }
        contentItem: Item {
            Label {
                width: 21; height: parent.height
                text: "\uea18"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 17; color: "#c4b7f6"
                Accessible.ignored: true
            }
            Label {
                x: 30; width: count.x - x - 8; height: parent.height
                text: devices.text; font.pixelSize: 14; font.weight: 600
            }
            Label {
                id: count
                x: parent.width - width - 30; height: parent.height
                text: devices.summary; font.pixelSize: 13; color: "#c1c2d1"
            }
            Label {
                x: parent.width - width - 3; height: parent.height
                font.family: "Segoe MDL2 Assets"; font.pixelSize: 12; text: "\ue70d"; color: "#c4b7f6"
                rotation: devices.checked ? 180 : 0
                Behavior on rotation { NumberAnimation { duration: Look.speed } }
                Accessible.ignored: true
            }
        }
    }
    Repeater {
        // Count only, so a status refresh cannot replace the control under a held key.
        model: switches.home.computers.length
        Item {
            id: row
            visible: devices.checked
            required property int index
            readonly property var pc: switches.home.computers[index] || ({id:"", name:""})
            readonly property bool permitted: switches.allowed(pc.id)
            readonly property string detail: switches.detail(permitted, pc.id)
            width: parent.width; height: detail ? Math.max(58, description.implicitHeight + 42) : 48
            Rectangle {
                x: -9; width: parent.width + 18; height: parent.height
                topLeftRadius: row.index === 0 ? 10 : 0
                topRightRadius: topLeftRadius
                bottomLeftRadius: row.index === switches.home.computers.length - 1 ? 10 : 0
                bottomRightRadius: bottomLeftRadius
                color: hover.hovered ? "#292a38" : "#20212c"
                Rectangle {
                    visible: row.index > 0
                    x: 39; width: parent.width - x - 10; height: 1; color: "#30313d"
                }
            }
            HoverHandler { id: hover; blocking: false }
            Label {
                width: 22; height: parent.height
                horizontalAlignment: Text.AlignHCenter
                font.family: "Segoe MDL2 Assets"; font.pixelSize: 16
                text: row.pc.phone ? "\ue8ea" : "\ue7f4"
                color: "#abaec4"; Accessible.ignored: true
            }
            Label {
                id: name
                x: 30; width: controls.x - x - 14; y: row.detail ? 8 : Math.round((parent.height - height) / 2)
                text: row.pc.name; font.weight: 600; font.pixelSize: 14
                C.ToolTip.visible: truncated && hover.hovered
                C.ToolTip.delay: 400; C.ToolTip.text: text
            }
            Label {
                id: description
                visible: !!row.detail
                x: name.x; y: 29; width: name.width
                text: row.detail; wrapMode: Text.Wrap; font.pixelSize: 13; color: "#b9bbcc"
            }
            Row {
                id: controls
                enabled: switches.home.serviceReady
                opacity: enabled ? 1 : 0.55
                x: parent.width - width; y: Math.round((parent.height - height) / 2)
                Toggle {
                    id: allow
                    visible: !switches.selector
                    objectName: switches.prefix + row.pc.id
                    text: on ? qsTr("Allowed") : qsTr("Blocked")
                    Accessible.name: switches.purpose.arg(row.pc.name)
                    on: row.permitted
                    leftPadding: 0; rightPadding: 50; height: 36
                    implicitWidth: contentItem.implicitWidth + rightPadding
                    contentItem: Label {
                        text: allow.text; font.pixelSize: 13
                        color: allow.on ? "#d3c8ff" : "#b9bbcc"
                    }
                    background: Item {
                        Rectangle {
                            x: parent.width - width; y: 7; width: 38; height: 22; radius: 11
                            color: allow.on ? (allow.hovered ? "#cdbfff" : "#bbabff") : allow.hovered ? "#404152" : "#2b2c3a"
                            border.color: allow.on ? color : "#77798e"
                            Rectangle {
                                x: allow.on ? 20 : 4; y: 4; width: 14; height: 14; radius: 7
                                color: allow.on ? "#271f3b" : "#c5c6d3"
                                Behavior on x { NumberAnimation { duration: Look.speed; easing.type: Easing.OutCubic } }
                            }
                        }
                    }
                    // Membership and permissions can change between press and release.
                    property string target
                    property bool requested
                    onPressed: { target = row.pc.id; requested = !on }
                    onClicked: if (target && target === row.pc.id && requested !== on) switches.switched(target, requested)
                }
                Loader {
                    active: !!switches.selector && row.visible
                    visible: active
                    readonly property string peerId: row.pc.id
                    readonly property string peerName: row.pc.name
                    sourceComponent: switches.selector
                }
            }
        }
    }
}
