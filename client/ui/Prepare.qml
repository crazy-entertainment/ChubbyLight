pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Window

// ChubbyLightSetup.exe: it creates a Hive and its private ChubbyLight.exe. What a PC can do and who may use it is up to that file on each PC.
SetupFrame {
    id: root
    mode: "prepare"
    property bool protectedDraft
    readonly property string recoveryPassword: step === "recover" ? credential.text : ""
    property bool prepared
    signal prepare()
    readonly property bool needsPasswords: joining.needed || managing.needed
    readonly property bool passwordsValid: joining.valid && managing.valid
    // On a PC that has ChubbyLight this program only brings the newest version and every feature.
    step: prepared ? "ready" : mode === "recover" || mode === "change" ? mode
          : page < 2 ? ["welcome", "access"][page]
          : page === 2 && needsPasswords ? "passwords" : "review"
    needsCredential: !busy && step === "recover" && protectedDraft
    prompt: qsTr("Hive password")
    captionText: step === "welcome" ? qsTr("Setup") : ""
    canGoBack: mode === "prepare" && page > 0 && !prepared
    previousText: canGoBack ? qsTr("Back") : prepared ? qsTr("Close") : qsTr("Cancel")
    progressText: step === "ready" ? qsTr("Opening…") : mode === "change" ? qsTr("Getting ready…") : qsTr("Creating file…")
    nextEnabled: step !== "passwords" || passwordsValid
    showError: step === "review" || prepared || mode !== "prepare"
    readonly property var accessOptions: ({
        management: management.value, managementPassword: managing.password,
        join: join.value, joinPassword: joining.password
    })
    copy: {
        switch (step) {
        case "welcome": return [qsTr("Set up ChubbyLight"), qsTr("Connect your PCs with one private file."), qsTr("Create a Hive")]
        case "change": return [qsTr("ChubbyLight is on %1").arg(device), qsTr("Get the version of this file, and choose what this PC can do. Your Hive and settings stay."), qsTr("Continue")]
        case "access": return [qsTr("Who can add devices?"), qsTr("These rules are for the whole Hive. Each PC decides for itself who can see and control it."), needsPasswords ? qsTr("Set passwords") : qsTr("Review")]
        case "passwords": return [qsTr("Set passwords"), qsTr("Enter each password twice. Keep a copy somewhere safe."), qsTr("Review")]
        case "review": return [qsTr("Your private file"), join.value === "instant"
                               ? qsTr("Keep ChubbyLight.exe private. Anyone with a copy can join automatically.")
                               : join.value === "block" ? qsTr("Keep ChubbyLight.exe private. New PCs are blocked from joining.")
                               : qsTr("Keep ChubbyLight.exe private. Anyone with a copy can request to join."), qsTr("Create ChubbyLight.exe")]
        case "recover": return [qsTr("Save your installer again"), qsTr("Keep your Hive and its rules. Open the new copy on this PC first."), qsTr("Save ChubbyLight.exe")]
        case "ready": return [qsTr("Your file is ready"), mode === "recover" ? qsTr("Open this copy to finish setting up your Hive.") : join.value === "block"
                              ? qsTr("Open it here to start your Hive. New PCs are blocked from joining.")
                              : qsTr("Open it here first. The same file works on all your other PCs."), qsTr("Open on %1").arg(device)]
        default: return ["", "", ""]
        }
    }
    onBack: {
        if (busy) return
        if (canGoBack) page--
        else closeRequested()
    }
    onAdvance: {
        if (busy) return
        if (prepared || mode === "change") install()
        else if (step === "recover") {
            if (!protectedDraft || canSubmit) prepare()
        } else if ((step === "passwords" || step === "review") && !passwordsValid) return
        else if (step === "review") prepare()
        else page++
    }
    function confirmPassword() {
        if (passwordsValid) advance()
        else root.Window.activeFocusItem?.nextItemInFocusChain().forceActiveFocus(Qt.TabFocusReason)
    }

    Column {
        y: 85
        width: parent.width
        spacing: 19
        visible: root.step === "welcome"
        Repeater {
            model: [
                ["files", qsTr("Create your private installer"), qsTr("ChubbyLight.exe is also your invitation to join.")],
                ["home", qsTr("Open it on each PC"), qsTr("Run the same file here and on your other PCs.")],
                ["settings", qsTr("Choose what each PC can do"), qsTr("A PC only gets the features you choose for it.")]
            ]
            Item {
                id: row
                required property int index
                required property var modelData
                width: root.contentWidth
                height: 48
                Image { y: 12; width: 23; height: 23; source: "art/" + row.modelData[0] + ".png"; mipmap: true }
                SetupLabel { x: 39; y: -1; height: 23; text: row.modelData[1]; font.pixelSize: 15; font.weight: Font.DemiBold; font.letterSpacing: -0.5 }
                SetupParagraph { x: 39; y: 26; width: parent.width - x; text: row.modelData[2] }
                transform: Translate { id: lift }
                SequentialAnimation {
                    running: root.animationsEnabled && root.step === "welcome"
                    onStopped: { row.opacity = 1; lift.y = 0 }
                    PropertyAction { target: row; property: "opacity"; value: 0 }
                    PauseAnimation { duration: row.index * 45 }
                    ParallelAnimation {
                        NumberAnimation { target: row; property: "opacity"; to: 1; duration: 280; easing.bezierCurve: [0, 0, 0.58, 1, 1, 1] }
                        NumberAnimation { target: lift; property: "y"; from: 6; to: 0; duration: 280; easing.bezierCurve: [0, 0, 0.58, 1, 1, 1] }
                    }
                }
            }
        }
    }

    Row {
        id: rules
        y: 85
        width: parent.width
        spacing: 12
        visible: root.step === "access"
        SetupRule {
            id: join
            objectName: "join"
            width: (rules.width - 12) / 2
            busy: root.busy
            label: qsTr("New devices join with")
            options: [["ask",qsTr("Approval")], ["pin",qsTr("One-time PIN")], ["password",qsTr("Password")],
                      ["instant",qsTr("Automatic")], ["block",qsTr("Block")]]
        }
        SetupRule {
            id: management
            objectName: "management"
            width: (rules.width - 12) / 2
            busy: root.busy
            label: qsTr("Who can manage this Hive?")
            options: [["restricted",qsTr("Administrators only")], ["protected",qsTr("Anyone with the Hive password")], ["open",qsTr("All member PCs")]]
        }
    }
    SetupParagraph {
        id: joinHelp
        y: 166; width: parent.width; visible: rules.visible
        text: ({
            ask: qsTr("Someone who manages the Hive says yes to each new device."),
            pin: qsTr("A PC that manages the Hive shows a PIN to enter on the new device."),
            password: qsTr("Whoever has the private file also needs a password."),
            instant: qsTr("Whoever opens the private file is in. Choose this only if nobody else can get it."),
            block: qsTr("Nobody new gets in until you change this.")
        })[join.value] || ""
    }
    SetupParagraph {
        id: managementHelp
        y: joinHelp.y + joinHelp.height + 10
        width: parent.width
        visible: rules.visible
        text: management.value === "restricted"
              ? qsTr("Managing means adding and removing devices, changing these rules and sharing updates. This PC starts as the only administrator.")
              : management.value === "protected" ? qsTr("Members need the Hive password to add or remove devices, change these rules or share updates.")
              : qsTr("Anyone using a member PC can add or remove devices, change these rules and share updates.")
    }
    SetupChoice {
        id: requirePassword
        objectName: "requirePassword"
        y: managementHelp.y + managementHelp.height + 12; width: parent.width
        visible: rules.visible && management.value === "restricted"
        enabled: !root.busy
        checked: false
        text: qsTr("Also require a Hive password")
    }
    Column {
        y: 85
        width: parent.width
        spacing: 16
        visible: root.step === "passwords"
        SetupPassword {
            id: joining
            objectName: "join"
            width: parent.width
            needed: join.value === "password"
            used: root.step === "review"; forgotten: root.prepared
            label: qsTr("Joining password")
            onConfirmed: root.confirmPassword()
        }
        SetupPassword {
            id: managing
            objectName: "management"
            width: parent.width
            needed: management.value === "protected" || (management.value === "restricted" && requirePassword.checked)
            used: root.step === "review"; forgotten: root.prepared
            label: qsTr("Hive password")
            onConfirmed: root.confirmPassword()
        }
    }

    SetupRows {
        y: 100; width: parent.width
        visible: root.step === "review"
        prefix: "review-"
        model: [[qsTr("New devices"), join.description],
                [qsTr("Hive management"), management.value === "restricted" && requirePassword.checked ? qsTr("Administrators with a password") : management.description],
                [qsTr("Each PC"), qsTr("Chooses its features and who can connect when you open the file there")],
                [qsTr("Encryption"), qsTr("Always")]]
    }

    Row {
        y: 99
        spacing: 12
        visible: root.step === "ready"
        Image { y: 1; width: 24; height: 24; source: "art/files.png"; mipmap: true }
        SetupLabel { height: 27; font.pixelSize: 18; font.weight: Font.DemiBold; text: "ChubbyLight.exe" }
    }
    SetupParagraph {
        y: 150; width: parent.width
        visible: root.step === "ready"
        text: qsTr("Only share your file with people you trust.\n\nThe file is small. A new PC gets its features from one of yours or from the internet. For a PC without either, put ChubbyLightSetup.exe beside your file.")
    }
}
