import QtQuick

// The launcher's part of the feature "Shared control": whether this PC shows who is at its controls.
QtObject {
    id: control
    property var home
    readonly property string name: "Shared control"
    readonly property bool stopped: !!home?.channels?.permissions?.[name]?.stopped

    readonly property bool general: true
    readonly property Component hostPanel: Component {
        Column {
            spacing: 16
            Label { text: control.name; topPadding: 8; font.bold: true; font.pixelSize: 21 }
            HivePanel {
                HiveRow {
                    title: qsTr("Show who is in control")
                    detail: qsTr("Show who moves the mouse or types during a stream. Outline shared screens here.")
                    Toggle {
                        objectName: "control"; Accessible.name: qsTr("Show who is in control")
                        on: !control.stopped; onClicked: control.home.featureStopped(control.name, on)
                    }
                }
            }
        }
    }
}
