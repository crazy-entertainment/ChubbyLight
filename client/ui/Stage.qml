pragma ComponentBehavior: Bound
import QtQuick

Portrait {
    id: stage
    required property var root
    required property Window curtain
    objectName: "stage"
    // Exclusive fullscreen can restore a different desktop size while the viewer closes.
    property string displayKey
    readonly property var display: displayKey ? root.displays.find(d => d.key === displayKey && d.area) || null : null
    property string peerId
    property string picture
    property rect origin
    property real progress: 0
    readonly property bool showing: progress > 0 && !root.panel && (!root.presented || root.leaving)
    readonly property bool expand: (root.playing && !root.presented) || root.leaving
    parent: display ? curtain.contentItem : root
    focus: !!display
    Keys.onEscapePressed: root.disconnectRequested()
    readonly property point start: {
        if (!display) return Qt.point(origin.x, origin.y)
        const p = root.mapToGlobal(origin.x, origin.y)
        return Qt.point(p.x - display.area.x, p.y - display.area.y)
    }
    function fill() {
        transition.stop()
        progress = 1
    }
    function rest() {
        transition.stop()
        progress = 0
    }
    function run(from, to) {
        transition.stop()
        progress = from
        transition.to = to
        transition.start()
    }
    // What the opening stream is waiting for, as the service reports it, and how far along that is.
    readonly property string step: root.connecting && root.streams.find(s => s.peer === peerId && !s.playing)?.step || ""
    readonly property var steps: ({ask:[0.15, 300], again:[0.1, 300], prepare:[0.3, 900], screens:[0.35, 1500], host:[0.4, 2500],
                                   connect:[0.75, 1700], picture:[1, 450]})
    clarity: root.connecting ? steps[step]?.[0] ?? 0 : 0
    Behavior on clarity {
        enabled: root.connecting && Look.animations
        NumberAnimation { duration: stage.steps[stage.step]?.[1] ?? 300; easing.type: Easing.OutCubic }
    }
    onExpandChanged: {
        transition.stop()
        if (!expand) {
            root.findTile()
            origin = root.tileRect
        }
        transition.to = expand ? 1 : 0
        if (Look.animations && !root.presented && root.launcherVisible && progress !== transition.to) transition.start()
        else progress = transition.to
    }
    NumberAnimation {
        id: transition
        target: stage; property: "progress"
        // Both start at once and end softly. Whoever closes a stream wants to see it go right away.
        duration: to ? 620 : 420
        easing.bezierCurve: [0.22, 0.8, 0.23, 1, 1, 1]
    }
    visible: showing
    enabled: root.playing && visible
    art: root.computers.some(p => p.id === peerId && p.online && p.canPreview) && root.snapshots[peerId]?.image || picture
    readonly property real fullWidth: parent?.width || 0
    readonly property real fullHeight: parent?.height || 0
    x: start.x * (1 - progress)
    y: start.y * (1 - progress)
    width: origin.width + (fullWidth - origin.width) * progress
    height: origin.height + (fullHeight - origin.height) * progress
    corners: 15 * (1 - progress)
    surround: display ? "transparent" : root.color
    shade: root.interrupted ? height * 0.42 : origin.height * 0.62 * (1 - progress)
    shadeColor: root.interrupted ? "#f505070f" : "#f5070915"
    // Opening, it blurs on the way up and becomes sharp as the stream gets closer. Closing, it ends up like its tile.
    soft: root.connecting ? (root.softness + Math.max(0, 0.35 - root.softness) * progress) * (1 - clarity) : root.softness * (1 - progress)
    grain: Qt.size(1920, 1080)
    // Use artwork for the return if the host keeps its screen private.
    opacity: root.playing || root.leaving || root.tileOf(peerId)?.background.art === art ? 1 : Math.min(1, progress * 4)
    readonly property real edge: Math.min(72, fullWidth * 0.035)
    // Nothing on the page behind it can be clicked meanwhile.
    MouseArea { anchors.fill: parent; acceptedButtons: Qt.AllButtons; hoverEnabled: true }
    Rectangle {
        id: outage
        objectName: "outage"
        visible: root.interrupted
        anchors.centerIn: parent; width: 410; height: 180
        color: "#ed191923"; radius: 19; border.color: "#4d4e57"
        readonly property bool sameMonitor: root.displays.some(d => d.key === root.lastMonitor) &&
            (!root.available || (root.validSource && root.primaryKey === root.lastSource))
        readonly property bool ready: root.available && sameMonitor
        property int seconds: 0
        onVisibleChanged: {
            seconds = 0
            if (visible) leave.forceActiveFocus()
        }
        Timer {
            interval: 1000; repeat: true
            running: outage.visible && !root.available && outage.seconds < 30
            onTriggered: ++outage.seconds
        }
        Label {
            x: 22; y: 22; width: parent.width - 44; font.pixelSize: 21; font.bold: true
            text: outage.ready ? qsTr("Reconnect to %1?").arg(root.peerName) : qsTr("Connection lost")
        }
        Label {
            x: 22; y: 64; width: parent.width - 44; color: "#c9c7df"
            objectName: "outageReason"
            text: !outage.sameMonitor ? qsTr("The selected screens are no longer available.")
                : outage.ready && root.desktopInactive ? qsTr("Sign in or unlock the other PC, then retry.")
                : outage.ready ? qsTr("Start a new stream on the same monitor.")
                : outage.seconds >= 30 ? qsTr("%1 is still offline.").arg(root.peerName)
                : qsTr("Looking for %1…  %2 s").arg(root.peerName).arg(outage.seconds)
        }
        Row {
            x: 22; y: 112; spacing: 12
            Action {
                id: leave
                objectName: "leaveOutage"
                width: 177; text: qsTr("Disconnect")
                onClicked: root.disconnectRequested()
            }
            Action {
                objectName: "retryStream"
                width: 177; primary: true
                text: !outage.sameMonitor ? qsTr("Choose monitor") : qsTr("Retry")
                enabled: outage.ready || !outage.sameMonitor || outage.seconds >= 30
                readonly property string retryAction: !outage.sameMonitor ? "choose" : outage.ready ? "connect" : "search"
                property string pressedAction
                onPressed: pressedAction = retryAction
                onClicked: {
                    if (pressedAction !== retryAction || !root.interrupted) return
                    if (!root.available && outage.sameMonitor) {
                        outage.seconds = 0
                        return
                    }
                    root.interrupted = false
                    if (!outage.sameMonitor) {
                        root.resetSource()
                        root.hostScreen = root.sources[0]?.id || ""
                        root.panel = "choose"
                    } else {
                        root.target = root.lastMonitor
                        root.launch(Qt.rect(0, 0, root.width, root.height))
                    }
                }
            }
        }
    }
}
