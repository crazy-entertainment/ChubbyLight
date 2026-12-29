import QtQuick

// The launcher's part of the feature "AI agents": who may work here, what they do, and how to stop them.
QtObject {
    id: agents
    property var home
    readonly property string name: "AI agents"
    readonly property var permission: home?.channels?.permissions?.[name] ?? ({peers:[], stopped:false})
    readonly property var working: (home?.channels?.working || []).filter(w => w.feature === name)
    readonly property var entries: (home?.channels?.entries || []).filter(e => e.feature === name).reverse()

    // In the tray menu, as long as there is something to stop.
    readonly property string stopTitle: permission.peers.length && !permission.stopped ? qsTr("Stop AI agents") : ""
    readonly property var active: working.find(w => w.tasks.length) || working.find(w => w.action)
    readonly property string state: active ? taskText(active) : working.length ? qsTr("AI agent connected") : ""
    function taskText(work) {
        // Never put a command, its arguments or the activity log in a desktop notification.
        const summary = typeof work.summary === "string" ? work.summary.trim() : ""
        if (summary.length <= 72 && /^[a-zA-ZÀ-ž][a-zA-ZÀ-ž0-9 ’'()+,.–-]*$/.test(summary)) return summary
        switch (work.action) {
        case "open": return qsTr("Opening an app or file")
        case "look": return qsTr("Viewing the screen")
        case "control": return qsTr("Using the mouse or keyboard")
        case "read": return qsTr("Reading a file")
        case "write": return qsTr("Writing a file")
        case "edit": return qsTr("Editing a file")
        case "send": return qsTr("Sending files")
        case "receive": return qsTr("Receiving files")
        case "task": return qsTr("Managing a running task")
        default: return qsTr("Running a command")
        }
    }
    function arrived(computer, work) {
        if (!work.action) return ""
        return qsTr("Agent on %1 · %2").arg(computer).arg(taskText(work))
    }

    property string connected
    property bool registering
    readonly property var savedChoices: ({agentSetupDone:!!home?.choice("agentSetupDone")})
    onHomeChanged: if (home && !home.choice("agentSetupDone")) {
        registering = true
        home.featureRequested(name, "--register")
    }
    function done(text) {
        registering = false
        connected = text
        if (text && !home.choice("agentSetupDone"))
            home.choices = Object.assign({}, home.choices, {agentSetupDone:true})
    }

    readonly property Component hostPanel: Component {
        Column {
            spacing: 16
            Label { text: agents.name; topPadding: 8; font.bold: true; font.pixelSize: 21 }
            HivePanel {
                HiveRow {
                    title: agents.permission.stopped ? qsTr("Remote agents stopped") : qsTr("Remote agents on this PC")
                    detail: agents.permission.stopped ? qsTr("All incoming agent sessions are blocked.")
                        : qsTr("Agents on allowed devices can run commands, control apps and edit files as you, even when you’re not streaming.")
                    Action {
                        objectName: "stopAgents"
                        primary: agents.working.length > 0 && !agents.permission.stopped
                        visible: agents.permission.stopped || agents.permission.peers.length > 0
                        text: agents.permission.stopped ? qsTr("Allow again") : qsTr("Stop agents")
                        // "Allow again" appears in the same place. A double-click must not undo the stop.
                        readonly property bool stopped: agents.permission.stopped
                        onStoppedChanged: settling.restart()
                        enabled: !settling.running
                        Timer { id: settling; interval: 1000 }
                        onClicked: agents.home.featureStopped(agents.name, !stopped)
                    }
                }
                PeerSwitches {
                    home: agents.home; prefix: "agents-"; purpose: qsTr("Let AI agents on %1 work here"); shown: !agents.permission.stopped
                    allowed: pc => agents.permission.peers.includes(pc)
                    detail: (allowed, pc) => {
                        const work = agents.working.find(w => w.peer === pc)
                        return allowed && work && (work.action || work.tasks.length) ? agents.taskText(work) : ""
                    }
                    onSwitched: (pc, on) => agents.home.featureAllowed(pc, agents.name, on)
                }
            }
            HivePanel {
                HiveRow {
                    title: qsTr("Use local agents on other PCs")
                    detail: agents.connected || qsTr("Claude Code and Codex are linked on first launch. Set up again if you installed them later.")
                    Action { objectName: "connectAgents"; text: qsTr("Set up"); enabled: !agents.registering; onClicked: { agents.registering = true; agents.home.featureRequested(agents.name, "--connect") } }
                }
            }
            HivePanel {
                id: history
                property int limit: 5
                visible: agents.entries.length > 0
                Label { topPadding: 14; bottomPadding: 8; font.weight: 650; text: qsTr("Agent activity on this PC") }
                Repeater {
                    model: agents.entries.slice(0, history.limit)
                    Press {
                        id: entry
                        required property var modelData
                        checkable: true
                        readonly property string title: modelData.action ? agents.taskText(modelData) : ""
                        text: modelData.name + ": " + (title ? title + ". " : "") + modelData.text
                        width: parent.width; height: contentItem.implicitHeight + 18
                        topPadding: 9; bottomPadding: 9
                        background: Rectangle { color: entry.hovered || entry.checked ? "#242531" : "transparent"; radius: 8 }
                        contentItem: Column {
                            spacing: 4
                            Item {
                                width: parent.width; height: Math.max(titleLabel.implicitHeight, stamp.implicitHeight)
                                Label {
                                    id: titleLabel
                                    objectName: "activityTitle"
                                    width: entry.title ? stamp.x - 12 : 0; visible: !!entry.title
                                    font.weight: 650; font.pixelSize: 14
                                    text: entry.title
                                    wrapMode: Text.Wrap
                                }
                                Label {
                                    id: stamp
                                    width: entry.title ? Math.min(implicitWidth, parent.width * 0.45) : parent.width
                                    x: parent.width - width
                                    color: "#bbabff"; font.pixelSize: 12
                                    text: Qt.formatDateTime(new Date(entry.modelData.time), "dd MMM · hh:mm:ss") + "    " + entry.modelData.name
                                }
                            }
                            Label {
                                width: parent.width; font.pixelSize: 14
                                text: entry.checked ? entry.modelData.text : entry.modelData.text.replace(/\s+/g, " ")
                                color: entry.checked || !entry.title ? "#f6f5fc" : "#b9bbcc"
                                font.family: entry.checked ? "Consolas" : "Segoe UI Variable"
                                wrapMode: entry.checked ? Text.Wrap : Text.NoWrap
                            }
                        }
                    }
                }
                Action {
                    objectName: "moreActivity"
                    visible: agents.entries.length > 5
                    text: history.limit >= agents.entries.length ? qsTr("Show less") : qsTr("Show more")
                    onClicked: history.limit = history.limit >= agents.entries.length ? 5 : history.limit + 10
                }
            }
        }
    }
}
