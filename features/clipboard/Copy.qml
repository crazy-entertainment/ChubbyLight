import QtQuick

// The launcher's part of the feature "Copy and paste": which PCs may do it while they watch this one.
QtObject {
    id: copies
    property var home
    readonly property string name: "Copy and paste"
    readonly property var refused: home?.channels?.permissions?.[name]?.refused || []
    readonly property bool stopped: !!home?.channels?.permissions?.[name]?.stopped
    property int mode: -1
    property bool saving: false
    property bool failed: false
    onHomeChanged: if (home) home.featureRequested(name, "--mode")
    function done(text) {
        saving = false
        failed = true
        if (!text) return
        let answer
        try { answer = JSON.parse(text) } catch (error) { return }
        if (![0, 1, 2].includes(answer?.mode)) return
        mode = answer.mode
        failed = !answer.ok
    }

    readonly property Component hostPanel: Component {
        Column {
            spacing: 16
            Label { text: copies.name; topPadding: 8; font.bold: true; font.pixelSize: 21 }
            HivePanel {
                HiveRow {
                    title: qsTr("Share the clipboard during streams")
                    detail: qsTr("Copy on one PC and paste on the other. Messenger has separate permissions.")
                    Toggle {
                        objectName: "copies"; Accessible.name: copies.name
                        on: !copies.stopped; onClicked: copies.home.featureStopped(copies.name, on)
                    }
                }
                HiveRow {
                    visible: !copies.stopped
                    title: qsTr("What to share")
                    detail: copies.failed ? qsTr("Couldn’t save this setting.") : formats.model[formats.savedIndex]?.detail || ""
                    Picker {
                        id: formats
                        objectName: "copyFormats"
                        Accessible.name: qsTr("What to share")
                        enabled: copies.mode >= 0 && !copies.saving
                        // Stored Windows modes are independent of the order shown here.
                        textRole: "label"; valueRole: "mode"
                        model: [
                            {mode:2, label:qsTr("Text only"), detail:qsTr("Plain text without formatting.")},
                            {mode:1, label:qsTr("Text and media"), detail:qsTr("Plain text, formatted text and images.")},
                            {mode:0, label:qsTr("Everything"), detail:qsTr("Plain text, formatted text, images and files.")}
                        ]
                        readonly property int savedIndex: model.findIndex(option => option.mode === copies.mode)
                        currentIndex: savedIndex
                        onActivated: index => {
                            currentIndex = Qt.binding(() => formats.savedIndex)
                            copies.saving = true
                            copies.home.featureRequested(copies.name, "--mode" + valueAt(index))
                        }
                    }
                }
                PeerSwitches {
                    home: copies.home; prefix: "copies-"; shown: !copies.stopped; purpose: qsTr("Let %1 copy and paste")
                    allowed: pc => !copies.refused.includes(pc)
                    onSwitched: (pc, on) => copies.home.featureAllowed(pc, copies.name, on)
                }
            }
        }
    }
}
