import QtQuick
import QtQuick.Controls.Basic as C

// The launcher's part of the feature "Hive updates". On "My Hive" someone asks all PCs for the version of this one, or for the one before. A
// PC that shall follow does so here, as soon as that disturbs nobody. The feature's own program fetches it, see Updates.cpp.
QtObject {
    id: updates
    property var home
    readonly property string name: "Hive updates"
    readonly property bool stopped: !!home?.channels?.permissions?.[name]?.stopped

    property var previous      // The version before this one, if it is still there.
    property string working    // The wish that is being fulfilled right now.
    property string refused    // The wish whose version can't be installed here. Fetching it again wouldn't help.
    readonly property var version: home?.version || null
    readonly property var wanted: home?.hive?.update || null
    readonly property bool due: !!wanted?.due && !stopped
    readonly property bool hopeless: due && refused === wanted.id
    // Each PC has its own features, so only the list says whether two have the same version.
    function same(a, b) { return !!a && !!b && a.list === b.list }
    function when(version) {
        const time = new Date(version.built * 1000)
        return version.built && !isNaN(time.getTime()) ? time.toLocaleString(Qt.locale(), qsTr("d MMM yyyy, hh:mm")) : qsTr("Date unknown")
    }
    function memberDetail(pc) {
        if (pc.phone || !version) return ""
        const installed = pc.id === home.hive.self ? version : pc.version
        return installed ? qsTr("Build %1").arg(shortId(installed)) : qsTr("Version unknown")
    }
    readonly property var others: (home?.pcs || []).filter(pc => pc.version && !same(pc.version, version))
    // One that wasn't on since this PC started, or one from before this feature.
    readonly property var unknown: (home?.pcs || []).filter(pc => !pc.version)
    // Whether this version is what everyone was asked for, so the others are on their way.
    readonly property bool asked: same(wanted, version)

    // Not every PC has everything that this one needs. What none of them has comes from our releases, or from a file that someone picks.
    readonly property var brought: due && home.components?.list === wanted.list ? home.components : null
    readonly property bool stuck: !!brought && !brought.file && !working
    property real alone     // Since when nobody has it, or 0. Right after a start the others just aren't there yet.
    property real searched  // When it was looked for the last time.
    property int withheld   // What the others say they have, but couldn't give.
    onBroughtChanged: if (brought?.file) Qt.callLater(follow); else if (brought) withheld = 0
    function sources() { return home.pcs.filter(pc => pc.online && same(pc.version, wanted)).map(pc => ({id:pc.id, features:pc.version.features})) }
    function lacking(from) { return from.reduce((left, pc) => left & ~pc.features, wanted.features) | (withheld & wanted.features) }
    function search(choose) { home.componentsRequested(wanted.list, choose ? brought.features : lacking(sources()), choose) }

    // It ends the launcher and everything that runs through it, so it waits for a moment when nothing does.
    function follow() {
        if (!due || working || hopeless || home.streams.length || home.viewers || home.channels?.working?.some(program => program.tasks.length)) return
        const from = sources(), now = Date.now(), here = same(previous, wanted) ? previous.features & ~withheld : 0
        if ((wanted.features & ~here) && (lacking(from) & ~here & ~(brought?.file ? brought.features : 0))) {
            if (!alone) alone = now
            if (now - alone >= 60000 && now - searched >= 600000) { searched = now; search(false) }
            return
        }
        alone = 0
        working = wanted.id
        home.featureRequested(name, JSON.stringify({fetch:{list:wanted.list, features:wanted.features, built:wanted.built}, from, files:brought?.file ? [brought.file] : [],
                                                    launcher:home.launcherVisible ? "window" : "tray"}))
    }
    function done(text) {
        let answer = {}
        try { answer = JSON.parse(text) } catch (error) { /* As without an answer. */ }
        if (answer.previous !== undefined) return previous = answer.previous
        if (answer.failed === "invalid") refused = working
        if (answer.failed === "unreachable") {
            withheld = answer.missing || 0
            if (brought?.file) home.components = {}
        }
        // Whoever has it may just not be able to give it, so it is not asked all the time.
        soon.interval = answer.failed === "busy" ? 5000 : 60000
        working = ""
    }
    property Timer soon: Timer { interval: 5000; repeat: true; running: updates.due && !updates.working; onTriggered: updates.follow() }
    onHomeChanged: if (home) home.featureRequested(name, "--show")

    function ask(version, password) {
        home.hiveRequested({op:"update", revision:home.hive.revision, password, version:{list:version.list, features:version.offered || version.features, built:version.built}})
    }
    function names(list) {
        if (list.length > 2) return qsTr("%1 PCs").arg(list.length)
        const all = list.map(pc => pc.name)
        return all.length < 2 ? all.join() : qsTr("%1 and %2").arg(all.slice(0, -1).join(", ")).arg(all[all.length - 1])
    }
    function shortId(build) { return build ? build.list.slice(0, 8).toUpperCase() : "—" }
    function comparison(build) {
        if (!build) return qsTr("Unknown")
        if (!version) return qsTr("Reported")
        if (same(build, version)) return qsTr("Matches")
        if (build.built && version.built && build.built !== version.built)
            return build.built > version.built ? qsTr("Newer") : qsTr("Older")
        return qsTr("Different build")
    }
    function hasNewerPeer(build) {
        return !!build?.built && home.pcs.some(pc =>
            pc.version?.built > build.built && pc.version.list !== build.list)
    }
    property bool announced: false
    property Timer reminder: Timer {
        interval: 2500
        running: !!updates.home?.hive?.self && !updates.announced && !updates.stopped && !updates.due &&
                 !updates.asked && updates.hasNewerPeer(updates.version) && !updates.home.streams.length && !updates.home.dialog
        onTriggered: {
            updates.announced = true
            if (!updates.home.hivePage)
                updates.home.notifyActivity(qsTr("Hive updates"), qsTr("A Hive PC has a newer build. Open My Hive → View versions to compare."), "", "")
        }
    }
    readonly property bool canRestore: !!previous && !same(previous, version) && !due && !stopped
    readonly property bool canShare: !!version && !due && !stopped && (others.length > 0 || (unknown.length > 0 && !asked))
    readonly property string detail: {
        if (stopped) return qsTr("Updates are off on this PC. Change this in Settings → General.")
        if (!version) return qsTr("This PC has no build information.")
        if (wanted?.unfit) return qsTr("Build %1 always hosts and watches, so this PC stays on its own version.").arg(shortId(wanted))
        if (hopeless) return qsTr("Build %1 can’t be installed here. Check the available disk space.").arg(shortId(wanted))
        if (stuck) {
            const what = home.catalog.filter(f => f.bit & brought.missing).map(f => f.name).join(", ")
            return (brought.chosen ? qsTr("That file doesn’t have what is missing of build %1: %2.")
                  : brought.offline ? qsTr("No PC that is on has everything of build %1, and there is no internet. Missing: %2.")
                                    : qsTr("No PC that is on has everything of build %1, and it can’t be downloaded. Missing: %2.")).arg(shortId(wanted)).arg(what)
        }
        if (due) return (working ? qsTr("Downloading build %1…") : qsTr("Waiting for an idle moment and a source for build %1.")).arg(shortId(wanted))
        const parts = [qsTr("This PC · %1").arg(shortId(version))]
        if (others.length) parts.push((asked ? qsTr("Waiting for %1") : qsTr("Different version on %1")).arg(names(others)))
        if (unknown.length) parts.push(qsTr("Version unknown: %1").arg(names(unknown)))
        if (!others.length && !unknown.length && home.pcs.length) parts.push(qsTr("All PCs match"))
        return parts.join("   ·   ")
    }

    readonly property Component hivePanel: Component {
        Column {
            id: panel
            objectName: "versionPanel"
            readonly property bool editable: !!updates.home.hive?.canManage && !updates.home.hive?.conflict
                && updates.home.serviceReady && !updates.home.exporting && !updates.home.busy
            HivePanel {
                HiveRow {
                    title: qsTr("Hive updates")
                    detail: updates.detail
                    Action {
                        objectName: "updateFile"
                        visible: updates.stuck
                        text: qsTr("Choose a file…")
                        onClicked: updates.search(true)
                    }
                    Action {
                        objectName: "viewVersions"
                        text: qsTr("View versions")
                        onClicked: confirm.open()
                    }
                }
            }
            Dialog {
                id: confirm
                objectName: "updateDialog"
                parent: updates.home
                property var version: null
                property bool back
                property string revision
                readonly property bool protectedHive: !!updates.home.hive?.password
                readonly property bool confirming: !!version
                readonly property bool lower: updates.hasNewerPeer(version)
                readonly property bool valid: panel.editable && revision === updates.home.hive?.revision
                    && (back ? updates.canRestore && updates.same(version, updates.previous)
                             : updates.canShare && updates.same(version, updates.version))
                width: confirming ? 520 : Math.min(700, parent.width - 40)
                function begin(chosen, returning) {
                    revision = updates.home.hive.revision
                    back = returning
                    version = chosen
                    cancel.forceActiveFocus()
                }
                function overview() {
                    password.clear()
                    version = null
                    closeButton.forceActiveFocus()
                }
                onOpened: closeButton.forceActiveFocus()
                onClosed: { password.clear(); version = null }
                closePolicy: C.Popup.CloseOnEscape
                Connections {
                    target: updates.home
                    function onPanelChanged() { if (!updates.home.hivePage) confirm.close() }
                }
                contentItem: Column {
                    Column {
                        visible: !confirm.confirming
                        width: parent.width; spacing: 16
                        Item {
                            width: parent.width; height: 54
                            Label { text: qsTr("Hive updates"); font.pixelSize: 23; font.bold: true }
                            Label {
                                y: 34; width: parent.width - 44; font.pixelSize: 14; color: "#b9bbcc"
                                text: qsTr("Compared with %1. Offline PCs show their last known build.").arg(updates.home.localName)
                            }
                            Action {
                                id: closeButton
                                objectName: "closeVersions"
                                x: parent.width - width; width: 36; height: 36
                                text: "✕"; Accessible.name: qsTr("Close")
                                onClicked: confirm.close()
                            }
                        }
                        Rectangle {
                            width: parent.width; height: table.height + 40
                            radius: 12; color: "#16171f"; border.color: "#343541"
                            component Heading: Label {
                                height: 38; font.weight: 600; font.pixelSize: 13; color: "#b9bbcc"
                            }
                            Heading { x: 18; text: qsTr("Computer") }
                            Heading { x: table.buildX; text: qsTr("Build ID and date") }
                            Heading { x: parent.width - width - 24; text: qsTr("Comparison") }
                            ListView {
                                id: table
                                objectName: "versionList"
                                readonly property int buildX: Math.round(width * 0.39)
                                x: 1; y: 38; width: parent.width - 2
                                height: Math.min(count * 66, Math.max(132, Math.min(396, updates.home.height - 320)))
                                clip: true; boundsBehavior: Flickable.StopAtBounds
                                model: confirm.visible ? updates.home.pcs.length + 1 : 0
                                C.ScrollBar.vertical: C.ScrollBar {}
                                delegate: Item {
                                    id: computer
                                    required property int index
                                    readonly property bool local: index === 0
                                    readonly property var pc: local ? null : updates.home.pcs[index - 1]
                                    readonly property var build: local ? updates.version : pc?.version
                                    readonly property bool matches: updates.same(build, updates.version)
                                    width: table.width; height: 66
                                    Rectangle { width: parent.width; height: 1; color: "#30313d" }
                                    Label {
                                        x: 17; y: 11; width: table.buildX - x - 16; font.weight: 600
                                        text: computer.local ? updates.home.localName : computer.pc?.name || ""
                                        C.ToolTip.visible: truncated && hover.hovered
                                        C.ToolTip.text: text
                                        HoverHandler { id: hover }
                                    }
                                    Rectangle {
                                        x: 18; y: 44; width: 7; height: 7; radius: 4
                                        color: computer.local ? "#bbaaff" : computer.pc?.online ? "#73d8ae" : "#898a9d"
                                    }
                                    Label {
                                        x: 32; y: 38; font.pixelSize: 13; color: "#b9bbcc"
                                        text: computer.local ? qsTr("This PC") : computer.pc?.online ? qsTr("Online") : qsTr("Offline")
                                    }
                                    Label {
                                        x: table.buildX; y: 12; font.family: "Consolas"; font.pixelSize: 15
                                        text: updates.shortId(computer.build)
                                    }
                                    Label {
                                        x: table.buildX; y: 37; width: table.width - x - 176
                                        font.pixelSize: 13; color: "#b9bbcc"
                                        text: computer.build ? updates.when(computer.build) : qsTr("No build reported")
                                    }
                                    Rectangle {
                                        x: parent.width - width - 23; y: 20
                                        width: status.implicitWidth + 22; height: 26; radius: 13
                                        readonly property color ink: computer.local ? "#cebdff" : !computer.build || !updates.version
                                            ? "#b9bbcc" : computer.matches ? "#88e2bd" : "#f5cc87"
                                        color: Qt.alpha(ink, 0.11)
                                        Label {
                                            id: status
                                            objectName: "versionStatus-" + (computer.local ? "self" : computer.pc?.id)
                                            anchors.centerIn: parent; font.pixelSize: 13; font.weight: 600
                                            color: parent.ink
                                            text: computer.local && computer.build ? qsTr("This build") : updates.comparison(computer.build)
                                        }
                                    }
                                }
                            }
                        }
                        Label {
                            width: parent.width; wrapMode: Text.Wrap; color: "#b9bbcc"; font.pixelSize: 14
                            text: updates.stopped || updates.due || !updates.version ? updates.detail
                                : !updates.home.hive?.canManage ? qsTr("Only a Hive administrator can change versions.")
                                : updates.home.hive?.conflict ? qsTr("Resolve the Hive conflict before changing versions.")
                                : updates.asked && updates.others.length ? qsTr("Build %1 was requested. PCs update when online and idle.").arg(updates.shortId(updates.version))
                                : updates.hasNewerPeer(updates.version) ? qsTr("A PC reports a newer build. Open Hive updates there to share it.")
                                : updates.canShare ? qsTr("Updates use this PC’s build. Each PC keeps its own features and restarts ChubbyLight when idle.")
                                : updates.unknown.length ? qsTr("Waiting for PCs to report their versions.") : qsTr("All reported versions match.")
                        }
                        Item {
                            width: parent.width; height: 43
                            visible: updates.canRestore || updates.canShare
                            Action {
                                objectName: "updateBack"
                                visible: updates.canRestore; enabled: panel.editable
                                text: qsTr("Restore previous build…")
                                Accessible.name: qsTr("Restore the previous build across the Hive")
                                onClicked: confirm.begin(updates.previous, true)
                            }
                            Action {
                                objectName: "updateOthers"
                                x: parent.width - width
                                visible: updates.canShare; enabled: panel.editable
                                primary: !updates.hasNewerPeer(updates.version)
                                text: !primary ? qsTr("Use this PC’s build…") : updates.asked ? qsTr("Retry update…") : qsTr("Update other PCs…")
                                onClicked: confirm.begin(updates.version, false)
                            }
                        }
                    }
                    Column {
                        visible: confirm.confirming
                        width: parent.width; spacing: 14
                        Label {
                            width: parent.width; font.pixelSize: 21; font.bold: true; wrapMode: Text.Wrap
                            text: confirm.back ? qsTr("Restore across the Hive?") : qsTr("Use this build on the other PCs?")
                        }
                        Label {
                            width: parent.width; color: "#cebdff"; font.weight: 600
                            text: confirm.version ? qsTr("Build %1  ·  %2").arg(updates.shortId(confirm.version)).arg(updates.when(confirm.version)) : ""
                        }
                        Label {
                            width: parent.width; color: "#b9bbcc"; wrapMode: Text.Wrap
                            text: (confirm.back ? qsTr("This is the previous build from %1. ").arg(updates.home.localName) : "")
                                + qsTr("PCs with Hive updates enabled will switch to this build when online and idle. ChubbyLight restarts there. Each PC keeps its features and settings.")
                        }
                        Label {
                            width: parent.width; color: "#f5cc87"; wrapMode: Text.Wrap
                            objectName: "versionWarning"
                            visible: !confirm.valid || confirm.lower
                            text: !confirm.valid ? qsTr("The Hive has changed. Go back and check the versions again.")
                                : qsTr("At least one PC reports a newer build. Applying this build would downgrade it.")
                        }
                        HivePassword {
                            id: password
                            objectName: "updatePassword"
                            visible: confirm.protectedHive
                            placeholderText: qsTr("Current Hive password")
                        }
                        Row {
                            spacing: 12
                            Action { id: cancel; objectName: "backToVersions"; width: 108; text: qsTr("Back"); onClicked: confirm.overview() }
                            Action {
                                objectName: "confirmUpdate"
                                width: confirm.availableWidth - cancel.width - 12; primary: true
                                enabled: confirm.valid && (!confirm.protectedHive || password.length > 0)
                                text: confirm.back ? qsTr("Restore across the Hive") : qsTr("Apply to other PCs")
                                onClicked: {
                                    if (!enabled) return
                                    updates.ask(confirm.version, confirm.protectedHive ? password.text : "")
                                    confirm.close()
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    readonly property bool general: true
    readonly property Component hostPanel: Component {
        Column {
            spacing: 16
            Label { text: updates.name; topPadding: 8; font.bold: true; font.pixelSize: 21 }
            HivePanel {
                HiveRow {
                    title: qsTr("Allow Hive updates on this PC")
                    detail: qsTr("Share and install versions chosen in My Hive.")
                    Toggle {
                        objectName: "followHive"; Accessible.name: title
                        readonly property string title: qsTr("Follow the Hive")
                        on: !updates.stopped; onClicked: updates.home.featureStopped(updates.name, on)
                    }
                }
            }
        }
    }
}
