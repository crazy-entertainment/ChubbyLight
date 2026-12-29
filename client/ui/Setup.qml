pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Templates as T
import QtQuick.Window

SetupFrame {
    id: root
    // From features.json, and what this file or something beside it can bring without a download.
    property alias features: catalog.entries
    property alias selection: catalog.selection
    property int available
    // What an installed PC has now.
    property int before
    property bool present
    // It was in the Hive before, and only the program is gone.
    property bool returning
    // Where the rest comes from. Nothing stands for the internet.
    property string origin
    // Someone chose the features already, in Settings.
    property bool decided
    property bool customizing
    // Who may stream from this PC, for Setup.cpp. The password only while it is needed.
    readonly property string rule: asksForAccess ? access.value : "ask"
    readonly property string rulePassword: password.password
    readonly property string previews: rule === "instant" ? pictures.value : "normal"
    readonly property bool asksForAccess: hostIsNew && (customizing || changing)
    readonly property bool hostIsNew: catalog.has("Host") && !catalog.has("Host", before)

    property bool collecting
    property real progress  // Below 0 while nobody knows how much there is.
    // Why the features aren't complete: "missing" with their bits, "offline", or "broken".
    property var problem: null

    property bool enrolling
    property bool offline
    property bool showNetworkHelp
    property bool pending
    property string joinChallenge
    property string sponsorName
    property string deviceCode
    // The PC this file was downloaded from. Someone there has to say yes first.
    property string host
    property bool knocking
    // When both versions were built, if they say so.
    property string installedVersion
    property string newVersion
    signal submitCredential(string value)
    signal cancelEnrollment()
    signal joinLater()
    signal fileRequested()
    mode: "join"
    readonly property bool changing: mode === "change"
    // A new PC, or one that gets other features. Everything else only needs a yes.
    readonly property var route: mode === "rejoin" || mode === "update" || mode === "newer" || (present && !changing) ? []
        : [...(changing ? [] : ["start"]), ...(customizing ? ["features"] : []), ...(asksForAccess ? ["access"] : []),
           ...(asksForAccess && rule === "password" ? ["password"] : []), "summary"]
    step: installed ? "installed" : problem ? "missing" : collecting ? "collect" : enrolling ? "enroll" : knocking ? "knock" : route[page] || mode
    onRouteChanged: if (page >= route.length) page = Math.max(0, route.length - 1)
    needsCredential: !busy && step === "enroll" && (pin || joinChallenge === "password")
    pin: joinChallenge === "pin"
    prompt: pin ? qsTr("8-digit PIN") : qsTr("Joining password")
    captionText: installed || changing || mode === "update" || mode === "newer" ? "" : device
    canGoBack: !!route[page] && page > 0
    previousText: step === "enroll" || step === "knock" ? qsTr("Cancel request") : canGoBack || step === "missing" ? qsTr("Back") : qsTr("Cancel")
    progressText: mode === "update" ? qsTr("Updating…") : qsTr("Installing…")
    nextEnabled: step === "password" ? password.valid : step === "summary" ? !changing || selection !== before || installedVersion !== newVersion || !decided : true
    extraText: step === "missing" ? qsTr("Choose a file…") : mode === "rejoin" ? "" : step === "enroll" && !joinChallenge && showNetworkHelp && !offline || (step === "enroll" && offline) ? qsTr("Join later") : ""
    readonly property string sponsor: sponsorName || qsTr("a member PC")
    onJoinChallengeChanged: credential.clear()
    onSponsorNameChanged: credential.clear()
    readonly property int adds: selection & ~before
    readonly property int removes: before & ~selection
    readonly property int download: catalog.size(selection & ~available)
    readonly property var rules: ({
        ask: [qsTr("Ask each time"), qsTr("Someone at this PC says yes each time. Until then nobody sees anything of it.")],
        instant: [qsTr("Connect instantly"), qsTr("Every device in your Hive can see and control this PC at any time, and sees small pictures of its screens before.")],
        pin: [qsTr("One-time PIN"), qsTr("This PC shows a new PIN for each connection. Until then nobody sees anything of it.")],
        password: [qsTr("Password"), qsTr("Whoever connects needs a password that you choose. Until then nobody sees anything of this PC.")],
        block: [qsTr("Block"), qsTr("Nobody can connect until you change this in Settings.")]
    })
    Catalog { id: catalog; selection: recommended }

    copy: {
        switch (step) {
        case "start": return [mode === "founder" ? qsTr("Set up %1").arg(device) : qsTr("Add %1").arg(device),
                              returning ? qsTr("This PC still has its place in your Hive. What should it be able to do?")
                              : mode === "founder" ? qsTr("This PC starts your Hive. What should it be able to do?") : qsTr("This PC joins your Hive. What should it be able to do?"), ""]
        case "features": return [qsTr("Choose features"), qsTr("Only for this PC. You can add or remove them later in Settings."), qsTr("Next")]
        case "access": return [qsTr("Who can connect to %1?").arg(device), qsTr("Only you decide this, on this PC. Being in the same Hive isn’t enough."), qsTr("Next")]
        case "password": return [qsTr("Choose a password"), qsTr("Other devices need it to connect to this PC."), qsTr("Next")]
        case "summary": return [changing ? qsTr("Change %1?").arg(device) : qsTr("Ready to install"), "",
                                changing ? qsTr("Apply") : mode === "founder" ? qsTr("Install ChubbyLight") : qsTr("Install and join")]
        case "collect": return [qsTr("Getting the features"), progress < 0 ? qsTr("Checking what is already here.") : origin ? qsTr("From %1.").arg(origin) : qsTr("From the internet."), ""]
        case "missing": return [qsTr("Something is missing"), problem.broken ? qsTr("The files can’t be put together. Check the free space on this PC.") : problem.offline
                                ? qsTr("Can’t get %1. Check the connection, or choose a file that has it, such as ChubbyLightSetup.exe.").arg(catalog.names(problem.missing).join(", "))
                                : qsTr("Can’t find %1 for this version. Choose a file that has it, or go back and leave it out.").arg(catalog.names(problem.missing).join(", ")), qsTr("Try again")]
        case "knock": return [qsTr("Say yes on %1").arg(host), qsTr("%1 now asks whether %2 may join your Hive.").arg(host).arg(device), ""]
        case "rejoin": return [qsTr("Rejoin the Hive?"), qsTr("If the Hive accepts this PC, it will get a new device key. Your local access rules will stay in place."), qsTr("Rejoin Hive")]
        case "welcome": return [qsTr("Add %1?").arg(device), qsTr("ChubbyLight is on this PC. It asks %1 whether it may join that Hive.").arg(host), qsTr("Join Hive")]
        case "newer": return [qsTr("%1 is ahead").arg(device), qsTr("The version on this PC (%1) is newer than this file (%2). Nothing needs to change.").arg(installedVersion).arg(newVersion), qsTr("Open ChubbyLight")]
        case "update": return [installedVersion && installedVersion === newVersion ? qsTr("Install this version again?") : qsTr("Update ChubbyLight?"),
                               newVersion ? qsTr("This file brings the version of %1. Installed: %2.").arg(newVersion).arg(installedVersion || qsTr("an older one"))
                                          : qsTr("ChubbyLight is installed on this PC. This file brings another version."),
                               newVersion && installedVersion === newVersion ? qsTr("Install again") : qsTr("Update")]
        case "enroll":
            if (busy) return [qsTr("Finishing setup"), qsTr("Installing ChubbyLight on this PC."), ""]
            if (offline) return [qsTr("Waiting for your network"), qsTr("Connect to your home network. Setup will continue automatically. The internet isn’t needed."), ""]
            if (joinChallenge === "ask") return [qsTr("Waiting for approval"), qsTr("Ask someone on %1 to approve this PC.").arg(sponsor), ""]
            if (joinChallenge === "pin") return [qsTr("One-time PIN"), qsTr("Enter the 8-digit PIN shown on %1.").arg(sponsor), qsTr("Join Hive")]
            if (joinChallenge === "password") return [qsTr("Joining password"), qsTr("Enter the joining password requested by %1.").arg(sponsor), qsTr("Join Hive")]
            return [qsTr("Looking for a member PC"), showNetworkHelp && mode === "rejoin"
                    ? qsTr("None of your PCs answers. One that can add devices has to be on, in the same network.") : showNetworkHelp
                    ? qsTr("None of your PCs answers. One that can add devices has to be on, in the same network. You can also install now, and this PC joins as soon as one is there.")
                    : qsTr("Open ChubbyLight on a PC listed in this invitation and keep it online."), ""]
        default: return changing ? [qsTr("%1 is ready").arg(device), qsTr("Your Hive and settings stayed as they were."), qsTr("Done")]
                      : mode === "update" ? [qsTr("%1 is up to date").arg(device), qsTr("Your other PCs can follow. Ask them on “My Hive”."), qsTr("Done")]
                      : [qsTr("%1 is ready").arg(device),
                         pending ? qsTr("It joins your Hive as soon as one of your PCs that can add devices is on. Until then it works alone.")
                         : returning ? qsTr("It is back in your Hive.") : mode === "founder" ? qsTr("Choose “Add device” in ChubbyLight to bring in your other PCs and your phone.") : qsTr("This PC has joined your Hive."), qsTr("Done")]
        }
    }
    Timer {
        running: root.step === "enroll" && !root.offline && !root.busy && !root.joinChallenge && !root.showNetworkHelp
        interval: 15000
        onTriggered: root.showNetworkHelp = true
    }
    onEnrollingChanged: showNetworkHelp = false
    onOfflineChanged: showNetworkHelp = false

    function choose(custom) {
        customizing = custom
        if (!custom) selection = catalog.recommended
        page = 1
    }
    onBack: {
        if (busy) return
        if (step === "enroll" || step === "knock" || step === "collect") {
            credential.clear()
            cancelEnrollment()
        } else if (step === "missing") {
            problem = null
            if (route.includes("features")) page = route.indexOf("features")
        } else if (canGoBack) page--
        else closeRequested()
    }
    onAdvance: {
        if (busy) return
        if (installed || step === "newer") closeRequested()
        else if (step === "enroll" || step === "knock" || step === "collect") {
            if (!canSubmit) return
            submitCredential(credential.text)
            credential.clear()
            if (needsCredential) credential.forceActiveFocus()
        } else if (step === "start") choose(custom.activeFocus)
        else if (!nextEnabled) return
        else if (step === "missing") {
            problem = null
            install()
        } else if (page < route.length - 1) page++
        else install()
    }
    onExtra: step === "missing" ? fileRequested() : joinLater()

    component Way: T.Button {
        id: way
        property string about
        width: root.contentWidth; height: 86
        hoverEnabled: true
        enabled: !root.busy
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        Accessible.description: about
        background: Rectangle {
            radius: 11
            color: way.hovered ? "#2a2745" : "#20212b"
            border.color: way.visualFocus ? "#f6f5fc" : way.hovered ? "#8171ba" : "#343541"
            border.width: way.visualFocus ? 2 : 1
        }
        contentItem: Item {
            SetupLabel { x: 18; y: 13; height: 22; font.pixelSize: 16; font.weight: Font.DemiBold; text: way.text }
            SetupParagraph { x: 18; y: 37; width: parent.width - 36; font.pixelSize: 13; lineHeight: 18; maximumLineCount: 2; elide: Text.ElideRight; text: way.about }
        }
    }
    Column {
        y: root.messageBottom + 20
        spacing: 12
        visible: root.step === "start"
        onVisibleChanged: if (visible) Qt.callLater(() => recommended.forceActiveFocus())
        Way {
            id: recommended
            objectName: "recommended"
            text: qsTr("Use recommended settings")
            about: qsTr("Stream in both directions, send messages and files. This PC asks you before anyone connects, and AI agents stay out.")
            onClicked: root.choose(false)
        }
        Way {
            id: custom
            objectName: "customize"
            text: qsTr("Customize")
            about: qsTr("Choose the features of this PC and who can connect to it. Messages alone work, too.")
            onClicked: root.choose(true)
        }
    }

    Item {
        y: 80
        width: parent.width
        visible: root.step === "features"
        Repeater {
            id: choices
            model: catalog.sorted
            SetupChoice {
                required property int index
                required property var modelData
                objectName: "feature-" + modelData.name
                x: index % 2 * (width + 12); y: Math.floor(index / 2) * 34
                width: (root.contentWidth - 12) / 2
                enabled: !root.busy && catalog.usable(modelData)
                checked: !!(root.selection & modelData.bit)
                function tell() { about.text = qsTr("%1 Size: %2.").arg(catalog.about(modelData)).arg(catalog.sizeText(modelData.size || 0)) }
                onToggled: {
                    catalog.toggle(modelData)
                    checked = Qt.binding(() => !!(root.selection & modelData.bit))
                    tell()
                }
                onHoveredChanged: if (hovered) tell()
                onVisualFocusChanged: if (visualFocus) tell()
                text: modelData.name
            }
        }
        SetupParagraph {
            id: about
            objectName: "about"
            y: Math.ceil(choices.count / 2) * 34 + 8
            width: parent.width
            text: root.selection ? "" : qsTr("With none of them this PC only belongs to the Hive.")
        }
    }

    Row {
        id: rulesRow
        y: root.messageBottom + 18; width: parent.width; spacing: 12
        visible: root.step === "access"
        SetupRule {
            id: access
            objectName: "access"
            width: (rulesRow.width - 12) / 2
            busy: root.busy
            label: qsTr("Your other devices")
            options: Object.entries(root.rules).map(entry => [entry[0], entry[1][0]])
        }
        SetupRule {
            id: pictures
            objectName: "pictures"
            width: (rulesRow.width - 12) / 2
            busy: root.busy
            visible: access.value === "instant"
            label: qsTr("Pictures of this screen before")
            options: [["normal",qsTr("Show")], ["blur",qsTr("Blur")], ["hide",qsTr("Hide")]]
        }
    }
    SetupParagraph {
        objectName: "accessHelp"
        y: rulesRow.y + 82; width: parent.width; visible: rulesRow.visible
        text: root.rules[access.value][1] + "\n\n" + qsTr("You can choose differently for each device later, under Settings → Host.")
    }
    SetupPassword {
        id: password
        objectName: "access"
        y: root.messageBottom + 22; width: parent.width
        needed: root.asksForAccess && access.value === "password"
        visible: root.step === "password"
        used: root.step !== "password"; forgotten: root.installed
        label: qsTr("Session password")
        onConfirmed: valid ? root.advance() : root.Window.activeFocusItem?.nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason)
    }

    SetupRows {
        y: 56; width: parent.width
        visible: root.step === "summary"
        prefix: "summary-"
        model: {
            const rows = []
            const added = catalog.names(root.adds), gone = catalog.names(root.removes)
            if (!root.changing) rows.push([qsTr("This PC gets"), added.length ? added.join(", ") : qsTr("Only its place in the Hive")])
            else {
                if (added.length) rows.push([qsTr("Adds"), added.join(", ")])
                if (gone.length) rows.push([qsTr("Removes"), gone.join(", ")])
                if (root.newVersion !== root.installedVersion) rows.push([qsTr("Version"), qsTr("%1 instead of %2").arg(root.newVersion).arg(root.installedVersion || qsTr("an older one"))])
                if (!rows.length) rows.push([qsTr("Features"), qsTr("They stay as they are. Everything gets installed again.")])
            }
            if (root.hostIsNew) rows.push([qsTr("Who can connect"), root.rules[root.rule][0] + (root.rule === "ask" ? qsTr(". You say yes at this PC first.") : "")])
            else if (!root.changing) rows.push([qsTr("Who can connect"), qsTr("Nobody. This PC doesn’t share its screen.")])
            if (added.includes("Messenger")) rows.push([qsTr("Messages"), qsTr("Your devices can send messages and files to this PC.")])
            if (added.includes("AI agents")) rows.push([qsTr("AI agents"), qsTr("They can use your other PCs. Nobody’s agents can use this one until you allow it in Settings.")])
            else if (!root.changing) rows.push([qsTr("AI agents"), qsTr("Not installed")])
            if (root.changing && root.removes) rows.push([qsTr("Permissions"), qsTr("What others were allowed to do with removed features ends.")])
            rows.push([qsTr("Download"), !root.download ? qsTr("Nothing. Everything is here.") : root.origin ? qsTr("%1 from %2").arg(catalog.sizeText(root.download)).arg(root.origin)
                                                    : qsTr("%1 from the internet").arg(catalog.sizeText(root.download))])
            return rows
        }
    }

    Item {
        y: root.messageBottom + 30; width: parent.width; height: 8
        visible: root.step === "collect"
        Rectangle { anchors.fill: parent; radius: 4; color: "#2b2c38" }
        Rectangle {
            objectName: "collected"
            height: parent.height; radius: 4; color: "#bbabff"
            width: parent.width * Math.max(0, Math.min(1, root.progress))
        }
    }

    Column {
        id: approvalCode
        y: root.messageBottom + 22; width: parent.width; spacing: 6
        visible: (root.step === "knock" || (root.step === "enroll" && !root.busy && root.joinChallenge === "ask")) && /^[0-9a-f]{8}$/i.test(root.deviceCode)
        SetupLabel { text: qsTr("Device code"); color: "#a3a5b7"; font.pixelSize: 13 }
        SetupLabel {
            objectName: "approvalCode"
            text: approvalCode.visible ? root.deviceCode : ""
            font.pixelSize: 25; font.letterSpacing: 3; font.weight: 600; color: "#bbabff"
            Accessible.name: qsTr("Device code %1").arg(text)
        }
        SetupParagraph { width: parent.width; text: qsTr("Check that both PCs show the same code before approving.") }
    }
    C.BusyIndicator {
        y: root.messageBottom + 22
        width: 32; height: 32
        visible: (root.step === "knock" || (root.step === "enroll" && !root.needsCredential)) && !approvalCode.visible && root.animationsEnabled
        running: visible
        palette.dark: "#bbabff"
    }
    Row {
        y: 99
        spacing: 12
        visible: root.installed
        Image { y: 1; width: 24; height: 24; source: "art/home.png"; mipmap: true }
        SetupLabel { width: root.contentWidth - 36; elide: Text.ElideRight; height: 27; font.pixelSize: 18; font.weight: Font.DemiBold; text: root.device }
    }
    SetupParagraph {
        y: root.installed ? 166 : root.messageBottom + 16
        width: parent.width
        visible: root.installed || root.step === "update"
        text: root.installed && root.missingShortcut ? qsTr("Couldn’t add a Start shortcut. Open the app folder to pin ChubbyLight yourself.")
              : root.mode === "update" && !root.installed ? qsTr("Streams on this PC end, and ChubbyLight closes for a moment. Your Hive, features and settings stay. If the new version doesn’t start, this one comes back.")
              : root.installed && root.hostIsNew ? qsTr("Your other PCs can reach it on private networks. Turn on “Start with Windows” in Settings to reach it before anyone signs in.")
              : ""
    }
}
