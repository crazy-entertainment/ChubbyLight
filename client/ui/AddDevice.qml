pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window

// Brings a PC or a phone into the Hive. A phone scans a code. A new PC downloads ChubbyLight.exe, then it knocks here and someone lets it in.
Column {
    id: page
    required property var root
    property string guest
    property bool asked
    // Who was here when the page opened. Once someone was let in, whoever wasn't is the new one.
    property var before: null
    property string expected
    readonly property var info: root.hive
    readonly property bool possible: !!info?.canManage && info.join !== "block" && !root.exporting
    readonly property bool phone: guest === "phone"
    readonly property string progress: root.welcomed
    readonly property bool shown: !!root.welcome.picture || !!root.welcome.address
    readonly property var arrived: before && progress === "used" ? root.computers.find(m => !before.includes(m.id)) || null : null
    readonly property bool failed: !!guest && !!root.welcome.failed && !password.visible
    readonly property bool expired: !!guest && shown && !arrived && (progress === "over" || progress === "blocked")
    readonly property bool open: !!guest && shown && !arrived && !expired && progress !== "used"
    // Someone may still be on their way with it. Only a deliberate click closes the page then.
    readonly property bool busy: visible && !!guest && !arrived
    readonly property string title: phone ? qsTr("Add a phone") : guest ? qsTr("Add a PC") : qsTr("Add a device")
    spacing: 22
    onVisibleChanged: if (!visible) choose("")
    // The offer ends with the window, also when that only goes into the tray.
    readonly property bool hidden: root.Window.visibility === Window.Hidden
    onHiddenChanged: if (hidden && guest) root.panel = ""

    function choose(kind) {
        if (guest || kind) root.welcomeRequested({})
        guest = kind
        asked = false
        expected = ""
        before = kind ? root.computers.map(m => m.id) : null
        password.clear()
        if (kind && !info?.password) begin()
    }
    function begin() {
        root.refusal = ""
        root.welcomeRequested({guest, revision: info?.revision || "", password: password.text})
        asked = true  // Hides the field.
        password.clear()
    }

    // The device itself, with one of our landscapes on its screen.
    component Kind: Press {
        id: kind
        default property alias device: stand.data
        width: (page.width - 16) / 2; height: 206
        background: Rectangle {
            radius: 18
            color: kind.hovered || kind.visualFocus ? "#2a2745" : "#20212b"
            Behavior on color { ColorAnimation { duration: Look.speed } }
        }
        contentItem: Item {
            Item {
                id: stand
                x: (parent.width - width) / 2; y: 24 - (kind.hovered ? 4 : 0); width: 150; height: 112
                Behavior on y { NumberAnimation { duration: Look.speed; easing.type: Easing.OutCubic } }
            }
            Label { y: 156; width: parent.width; horizontalAlignment: Text.AlignHCenter; font.pixelSize: 18; font.weight: 650; text: kind.text }
        }
    }
    component Sentence: Label { width: page.width; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; font.pixelSize: 16; color: "#c9cad8" }

    Row {
        visible: !page.guest && page.possible
        spacing: 16
        Kind {
            objectName: "addPc"; text: qsTr("PC")
            onClicked: page.choose("pc")
            Rectangle { x: 65; y: 90; width: 20; height: 16; color: "#4b4966" }
            Rectangle { x: 45; y: 104; width: 60; height: 6; radius: 3; color: "#4b4966" }
            Rectangle { width: 150; height: 92; radius: 10; color: "#4b4966" }
            Portrait { x: 4; y: 4; width: 142; height: 84; art: "art/night.png"; corners: 7; surround: "#4b4966" }
        }
        Kind {
            objectName: "addPhone"; text: qsTr("Phone")
            onClicked: page.choose("phone")
            Rectangle { x: 45; width: 60; height: 112; radius: 13; color: "#4b4966" }
            Portrait { x: 49; y: 4; width: 52; height: 104; art: "art/sunset.png"; corners: 10; surround: "#4b4966" }
        }
    }
    Label {
        visible: !page.possible && !page.guest
        width: parent.width; wrapMode: Text.Wrap; color: "#b9bbcc"
        readonly property var admins: page.root.computers.filter(pc => page.info?.admins?.includes(pc.id)).map(pc => pc.name)
        text: page.info?.join === "block" ? qsTr("Nobody new can join your Hive at the moment. Devices that are in it keep their access. Change the joining method under “My Hive” first.")
            : admins.length ? qsTr("Only administrators can add devices to your Hive. Do it on %1.").arg(admins.join(qsTr(" or ")))
                            : qsTr("This PC can’t change your Hive. Add the device from a PC that can.")
    }

    HivePassword {
        id: password
        objectName: "addPassword"
        visible: !!page.guest && !!page.info?.password && (!page.asked || page.root.welcome.failed === "password")
        placeholderText: qsTr("Hive password")
        onAccepted: if (length) page.begin()
        onVisibleChanged: if (visible) Qt.callLater(() => { if (visible) forceActiveFocus() })
    }
    Label {
        objectName: "addRefused"
        visible: password.visible && page.asked
        width: parent.width; wrapMode: Text.Wrap; color: "#ffaaa6"
        Accessible.role: Accessible.AlertMessage; Accessible.name: text
        text: page.root.refusal === "changed" ? qsTr("Your Hive has just changed. Enter the password once more.") : qsTr("That isn’t the password of your Hive. Try again.")
    }
    Action {
        objectName: "addContinue"
        visible: password.visible; enabled: password.length > 0
        width: parent.width; primary: true; text: qsTr("Continue")
        onClicked: page.begin()
    }

    // What the new PC will show: its browser with this address, and the file.
    Rectangle {
        visible: !!page.guest && !page.phone && !page.arrived && !page.expired && !page.failed && !password.visible && page.progress !== "used"
        width: parent.width; height: 172; radius: 16; color: "#12131a"; border.color: "#3a3850"
        Row { x: 18; y: 27; spacing: 7; Repeater { model: ["#ff8f8a", "#ffd08a", "#a7e8b5"]; Rectangle { required property string modelData; width: 10; height: 10; radius: 5; color: modelData } } }
        Rectangle {
            x: 82; y: 11; width: parent.width - 96; height: 44; radius: 22; color: "#262738"
            Label {
                objectName: "addAddress"
                anchors.fill: parent; leftPadding: 20; rightPadding: 20
                font.pixelSize: 24; font.weight: 650; color: "#d9d0ff"; fontSizeMode: Text.HorizontalFit; minimumPixelSize: 14
                text: page.root.welcome.address || ""
            }
        }
        Rectangle { y: 66; width: parent.width; height: 1; color: "#2a2b3a" }
        Row {
            x: 24; y: 84; spacing: 16
            Item {
                width: 50; height: 66
                Image { anchors.fill: parent; source: "art/ChubbyLight.svg"; sourceSize: Qt.size(230, 320); fillMode: Image.PreserveAspectFit; smooth: false; opacity: preparing.visible ? 0.35 : 1 }
                Spinner { id: preparing; anchors.centerIn: parent; width: 30; height: 30; visible: !page.shown }
            }
            Column {
                y: 11; spacing: 2
                Label { font.pixelSize: 17; font.weight: 600; text: "ChubbyLight.exe" }
                Label { objectName: "addFile"; font.pixelSize: 14; color: "#9a9bb0"; text: page.shown ? qsTr("Ready to download") : qsTr("Getting ready…") }
            }
        }
    }
    Sentence {
        visible: page.open && !page.phone && !page.root.knocking.length
        text: qsTr("Open this address on the new PC and run the file. Keep this open meanwhile.")
    }
    Repeater {
        model: page.open && !page.phone ? page.root.knocking : []
        Rectangle {
            id: visitor
            required property var modelData
            width: page.width; height: 76; radius: 16; color: "#2a2745"; border.color: "#bbabff"
            Label {
                x: 20; y: 12; width: letIn.x - 32
                font.pixelSize: 17; font.weight: 600; text: qsTr("%1 wants to join").arg(visitor.modelData.name)
            }
            Label {
                objectName: "guestCode-" + visitor.modelData.id
                x: 20; y: 41; width: letIn.x - 32
                font.pixelSize: 14; color: "#cfc5f5"; text: qsTr("Code %1, the same as there").arg(visitor.modelData.id.slice(0, 8))
            }
            Action {
                id: letIn
                objectName: "letIn-" + visitor.modelData.id
                x: turnAway.x - width - 10; y: 16; height: 44; primary: true; text: qsTr("Let it in")
                onClicked: {
                    page.expected = visitor.modelData.name
                    page.root.guestAnswered(visitor.modelData.id, true)
                }
            }
            Action {
                id: turnAway
                objectName: "turnAway-" + visitor.modelData.id
                x: parent.width - width - 16; y: 16; width: 44; height: 44; text: "✕"
                Accessible.name: qsTr("Don’t let %1 in").arg(visitor.modelData.name)
                onClicked: page.root.guestAnswered(visitor.modelData.id, false)
            }
        }
    }

    Rectangle {
        visible: page.open && page.phone
        x: (parent.width - width) / 2; width: picture.width + 16; height: width; radius: 20; color: "#c8c5de"
        Image {
            id: picture
            objectName: "addPicture"
            anchors.centerIn: parent
            // Every square of the code gets the same number of pixels, as many as fit.
            width: sourceSize.width * Math.max(3, Math.min(8, Math.floor((page.root.height - 260) / Math.max(1, sourceSize.width)))); height: width
            smooth: false; source: page.root.welcome.picture || ""
            Accessible.name: qsTr("Code for the phone")
        }
    }
    Sentence { visible: page.open && page.phone; text: qsTr("Scan this with ChubbyLight on your phone.") }

    Column {
        visible: page.progress === "used" && !!page.guest
        width: parent.width; spacing: 18; topPadding: 6
        Spinner { x: (parent.width - width) / 2; width: 34; height: 34; visible: !page.arrived }
        Label {
            visible: !!page.arrived
            width: parent.width; height: 48; horizontalAlignment: Text.AlignHCenter; font.pixelSize: 44; color: "#a7e8b5"; text: "✓"
        }
        Label {
            objectName: "addState"
            width: parent.width; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter; font.pixelSize: 19; font.weight: 600
            text: page.arrived ? qsTr("%1 is in your Hive").arg(page.expected || page.arrived.name || qsTr("The new device"))
                : page.phone ? qsTr("Your phone is joining…") : qsTr("%1 is joining…").arg(page.expected || qsTr("The new PC"))
        }
        Sentence {
            objectName: "addWhere"
            text: !page.arrived ? (page.phone ? "" : qsTr("It gets its features from this PC. Keep this open until it is done."))
                : page.phone ? qsTr("You find it under “My Hive”. “Computers” only shows PCs, because a phone has no screen to share.")
                             : qsTr("You find it under “My Hive”, and under “Computers” if it shares its screen.")
        }
        Action { objectName: "addDone"; visible: !!page.arrived; width: parent.width; primary: true; text: qsTr("Done"); onClicked: page.root.panel = "" }
        Action { objectName: "addShow"; visible: !!page.arrived; width: parent.width; text: qsTr("Show in My Hive"); onClicked: page.root.panel = "hive" }
    }
    Label {
        visible: page.expired || page.failed
        objectName: "addProblem"
        width: parent.width; wrapMode: Text.Wrap; color: "#ffaaa6"
        text: page.progress === "blocked" ? qsTr("Someone tried a wrong code too often, so it doesn’t work any more.")
            : page.expired ? qsTr("Nobody came within 10 minutes.")
            : page.root.welcome.failed === "network" ? qsTr("No network where other devices may reach this PC. If it’s your own network, mark it as “Private” in the Windows settings under “Network & internet”.")
            : page.root.welcome.failed === "file" ? qsTr("Can’t prepare the download. Check the free space on this PC.")
            : page.root.welcome.failed === "page" ? qsTr("This PC stopped offering the download.")
            : qsTr("Your Hive has just changed. Try again.")
    }
    Action {
        objectName: "addAgain"
        visible: page.expired || page.failed
        width: parent.width; text: qsTr("Try again")
        onClicked: page.choose(page.guest)
    }
}
