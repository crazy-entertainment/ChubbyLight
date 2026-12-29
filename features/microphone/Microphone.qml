import QtQuick

// The launcher's part of the feature "Microphone": where voices arrive on this PC, and which PCs take part.
QtObject {
    id: microphone
    property var home
    readonly property string name: "Microphone"
    readonly property var refused: home?.channels?.permissions?.[name]?.refused || []
    readonly property bool stopped: !!home?.channels?.permissions?.[name]?.stopped

    // What the feature's program found on this PC, see state() in Microphone.cpp.
    property var found
    property bool saving
    property bool refreshing
    function refresh() {
        if (saving || refreshing) return
        refreshing = true
        home.featureRequested(name, "--check")
    }
    function select(field, key) {
        if (saving || refreshing || key === undefined) return
        saving = true
        home.featureRequested(name, "--" + field + "=" + key)
    }
    function done(text) {
        refreshing = saving = false
        try { found = JSON.parse(text) } catch (error) { found = {} }
    }

    // A voice that was just switched off may still be chosen in Windows. The program looks after that.
    property Timer afterwards: Timer { interval: 1500; onTriggered: microphone.refresh() }
    function allow(pc, on) { home.featureAllowed(pc, name, on); afterwards.restart() }
    function stop(now) { home.featureStopped(name, now); afterwards.restart() }

    readonly property Component hostPanel: Component {
        Column {
            spacing: 16
            Component.onCompleted: microphone.refresh()
            Label { text: microphone.name; topPadding: 8; font.bold: true; font.pixelSize: 21 }
            HivePanel {
                HiveRow {
                    title: qsTr("Share microphones during streams")
                    detail: qsTr("The viewer’s microphone turns on when an app on the host needs it.")
                    Toggle {
                        objectName: "microphone"; Accessible.name: microphone.name
                        on: !microphone.stopped; onClicked: microphone.stop(on)
                    }
                }
                HiveRow {
                    visible: !microphone.stopped && !!microphone.found
                    title: qsTr("Virtual microphone on this host")
                    detail: microphone.found?.mismatch ? qsTr("Steam’s microphone formats don’t match. Close apps using the microphone before fixing it.")
                        : microphone.found?.destination && !microphone.found?.microphone ? qsTr("Selected microphone unavailable. Choose another virtual device.")
                        : microphone.found?.microphone ? qsTr("Windows uses “%1” for the viewer’s voice. An active local microphone takes priority.").arg(microphone.found.microphone)
                        : microphone.found?.steam ? qsTr("Need Steam’s microphone driver. It is on this PC, but not set up yet.")
                        : qsTr("Need a virtual microphone. Steam and VB-CABLE bring one.")
                    Action {
                        objectName: "setUpMicrophone"
                        visible: !!microphone.found?.mismatch || (!microphone.found?.microphone && !!microphone.found?.steam)
                        text: microphone.found?.mismatch ? qsTr("Match formats") : qsTr("Set up")
                        onClicked: microphone.home.featureRequested(microphone.name, "--install")
                    }
                }
                HiveRow {
                    visible: !microphone.stopped && (!!microphone.found?.destinations?.length || !!microphone.found?.destination)
                    title: qsTr("Receive the viewer’s voice through")
                    detail: qsTr("Automatic uses Steam or VB-CABLE. Changes apply after all viewers disconnect.")
                    Picker {
                        objectName: "voiceDestination"
                        Accessible.name: qsTr("Virtual microphone for incoming voices")
                        readonly property var devices: microphone.found?.destinations || []
                        enabled: !microphone.saving && !microphone.refreshing
                        model: [qsTr("Automatic"), ...devices.map(d => d.name)]
                        menuWidth: 350
                        currentIndex: ["", ...devices.map(d => d.key)].indexOf(microphone.found?.destination || "")
                        displayText: currentIndex < 0 ? qsTr("Unavailable") : currentText
                        onActivated: i => microphone.select("destination", i ? devices[i - 1].key : "")
                    }
                }
                PeerSwitches {
                    home: microphone.home; prefix: "microphone-"; shown: !microphone.stopped; purpose: qsTr("Exchange voices with %1")
                    allowed: pc => !microphone.refused.includes(pc)
                    onSwitched: (pc, on) => microphone.allow(pc, on)
                }
            }
        }
    }
}
