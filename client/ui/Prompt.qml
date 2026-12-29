pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

Dialog {
    id: prompt
    required property var root
    readonly property alias secret: secret
    objectName: "accessPrompt"
    property var setting: null
    readonly property var request: !setting && root.launcherVisible && ((!root.paused && !root.pauseMinutes) || root.incoming[0]?.joining)
                                   ? root.incoming[0] : null
    readonly property string outgoing: !request && (root.connecting || root.joining) && root.launcherVisible ? root.challenge : ""
    property bool enrollment
    readonly property string token: setting ? "set-" + setting.id
                                  : request ? request.id + "-" + request.rule + "-" + request.certificate : outgoing
    // Keep the labels stable during exit, but clear credentials and PINs immediately.
    property string page
    property string computer
    readonly property bool receiving: page === "allow" || page === "showPin"
    // Letting a device in is managing the Hive.
    readonly property bool authorizes: page === "allow" && enrollment && !!root.hive?.password
    readonly property bool needsInput: page === "set" || page === "pin" || page === "password" || authorizes
    readonly property string featureText: request && !request.joining
                                          && root.featurePage(request.feature)?.ask?.(request, page, computer) || ""
    visible: !!token
    enabled: !!token
    closePolicy: C.Popup.NoAutoClose
    function answer(allow) {
        root.refusal = ""
        root.answerRequested(request.id, request.certificate, allow, !!request.joining, allow && authorizes ? secret.text : "")
    }
    function cancel() {
        secret.clear()
        if (setting) setting = null
        else if (request) answer(false)
        else if (root.joining) root.joinRequested(false)
        else if (outgoing) root.disconnectRequested()
    }
    onTokenChanged: {
        secret.clear()
        if (!token) return
        page = setting ? "set" : request ? (request.rule === "ask" ? "allow" : "showPin") : outgoing
        enrollment = !setting && !!(request ? request.joining : root.joining)
        computer = setting ? setting.name || "" : request ? request.name : root.joining || root.peerName
        if (request?.joining) computer += " · " + request.id.slice(0, 8)
        if (request) decline.forceActiveFocus()
        Qt.callLater(() => {
            if (visible) (needsInput ? secret : decline).forceActiveFocus()
        })
    }
    contentItem: Column {
        spacing: 18
        Keys.onEscapePressed: prompt.cancel()
        Item {
            width: parent.width; height: 39
            Label {
                objectName: "promptTitle"
                width: parent.width - 48; height: parent.height
                font.pixelSize: 21; font.bold: true; font.letterSpacing: -0.5
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
                text: prompt.page === "set" ? qsTr("Set session password")
                    : prompt.enrollment ? (prompt.receiving ? qsTr("Add %1 to your Hive?").arg(prompt.computer)
                                                          : qsTr("Join the Hive"))
                    : prompt.receiving ? qsTr("Connection from %1").arg(prompt.computer)
                    : prompt.page === "ask" ? qsTr("Waiting for approval")
                    : prompt.page === "pin" ? qsTr("Session PIN") : qsTr("Session password")
            }
            Action {
                anchors.right: parent.right; width: 39; height: 39
                text: "✕"
                Accessible.name: prompt.receiving ? qsTr("Decline") : qsTr("Cancel")
                property string pressedToken
                onPressed: pressedToken = prompt.token
                onClicked: if (pressedToken === prompt.token) prompt.cancel()
            }
        }
        Label {
            width: parent.width; color: "#b9bbcc"; wrapMode: Text.Wrap; maximumLineCount: 3
            objectName: "promptDetails"
            text: prompt.page === "set" ? (prompt.computer
                     ? qsTr("Required when %1 connects to this PC.").arg(prompt.computer)
                     : qsTr("Required for incoming sessions that use default access."))
                : prompt.enrollment && prompt.page === "allow" ? qsTr("Check that it shows the same code. Each of your PCs still decides for itself whether it can see or control it.")
                : prompt.enrollment && prompt.page === "showPin" ? qsTr("Enter this one-time PIN on %1 to add it.").arg(prompt.computer)
                : prompt.enrollment && prompt.page === "password" ? qsTr("Enter the password for joining this Hive.")
                : prompt.featureText ? prompt.featureText
                : prompt.page === "allow" ? qsTr("Allow control of this desktop?")
                : prompt.page === "showPin" ? qsTr("Enter this one-time PIN on %1 to allow control.").arg(prompt.computer)
                : prompt.page === "ask" ? qsTr("Someone on %1 needs to allow this connection.").arg(prompt.computer)
                : prompt.page === "pin" ? qsTr("Enter the one-time PIN shown on %1.").arg(prompt.computer)
                : qsTr("Enter the password for streaming from %1.").arg(prompt.computer)
        }
        Label {
            objectName: "sessionPin"
            visible: prompt.page === "showPin"
            width: parent.width; height: 40; horizontalAlignment: Text.AlignHCenter
            text: prompt.request?.pin || ""
            font.pixelSize: 30; font.letterSpacing: 5; font.weight: 600; color: "#bbabff"
        }
        HivePassword {
            id: secret
            objectName: "credential"
            visible: prompt.needsInput
            placeholderText: prompt.authorizes ? qsTr("Hive password") : prompt.page === "pin" ? qsTr("8-digit PIN")
                             : prompt.enrollment ? qsTr("Joining password") : qsTr("Session password")
            validator: RegularExpressionValidator {
                regularExpression: prompt.page === "pin" ? /[0-9]{8}/ : /.+/
            }
            onAccepted: if (prompt.needsInput && submit.enabled) submit.click()
        }
        Label {
            objectName: "credentialError"
            visible: prompt.authorizes ? root.refusal === "password" : !!prompt.outgoing && prompt.needsInput && root.credentialRejected
            width: parent.width; color: "#ffaaa6"
            Accessible.role: Accessible.AlertMessage
            Accessible.name: text
            text: prompt.outgoing === "pin" ? qsTr("Incorrect PIN. Try again.") : qsTr("Incorrect password. Try again.")
        }
        Action {
            id: submit
            objectName: "submit"
            property string pressedToken
            width: parent.width; primary: true
            visible: prompt.needsInput || prompt.page === "allow"
            enabled: !prompt.needsInput || (secret.length > 0 && secret.acceptableInput)
            text: prompt.page === "set" ? qsTr("Save password") : prompt.receiving ? qsTr("Allow")
                  : prompt.enrollment ? qsTr("Join") : qsTr("Connect")
            onPressed: pressedToken = prompt.token
            onClicked: {
                if (pressedToken !== prompt.token) return
                if (prompt.setting) {
                    root.ruleRequested(prompt.setting.id, "password", secret.text)
                    prompt.setting = null
                } else if (prompt.request?.rule === "ask") {
                    prompt.answer(true)
                } else if (prompt.needsInput) root.credentialSubmitted(secret.text)
                secret.clear()
            }
        }
        Action {
            id: decline
            objectName: "decline"
            width: parent.width
            text: prompt.receiving ? qsTr("Decline") : qsTr("Cancel")
            property string pressedToken
            onPressed: pressedToken = prompt.token
            onClicked: if (pressedToken === prompt.token) prompt.cancel()
        }
    }
}
