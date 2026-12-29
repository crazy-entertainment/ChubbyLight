pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

Flickable {
    id: household
    required property var root
    readonly property var info: root.hive
    readonly property bool conflict: !!info?.conflict
    readonly property bool editable: !root.exporting && !!info?.canManage && !conflict && !root.busy
    readonly property var members: info?.self ? [{id:info.self, name:root.localName}].concat(root.computers) : []
    readonly property var choices: info?.choices || []
    readonly property var branches: choices.filter(c => c.mode === "open" || c.mode === "protected" ||
                                                  (c.mode === "restricted" && c.admins.includes(info.self)))
    readonly property var modes: ["open", "protected", "restricted"]
    readonly property var modeNames: [qsTr("Open"), qsTr("Protected"), qsTr("Restricted")]
    readonly property var joins: ["instant", "pin", "password", "ask", "block"]
    readonly property var joinNames: [qsTr("Automatic"), qsTr("One-time PIN"), qsTr("Password"), qsTr("Approval"), qsTr("Block")]
    function choiceName(c) {
        return qsTr("%1 · Joining — %2 · %3").arg(modeNames[modes.indexOf(c.mode)])
                 .arg(joinNames[joins.indexOf(c.join)]).arg(c.id.slice(0,8))
    }
    enabled: root.hivePage
    visible: opacity > 0
    // Without computers it also stays behind a dialog.
    opacity: root.hivePage || (root.dialog && !root.views) ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: Look.speed } }
    readonly property bool managing: manage.visible
    property string removing
    contentHeight: sections.height + sections.y + 32
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    C.ScrollBar.vertical: C.ScrollBar {}
    Label {
        y: 42; height: 43
        text: qsTr("My Hive")
        font.bold: true; font.pixelSize: 32; font.letterSpacing: -1
    }
    Label {
        y: 88; color: "#b9bbcc"
        text: household.conflict ? qsTr("Access is blocked until the conflicting settings are resolved.")
              : household.members.length === 1 ? qsTr("1 device")
              : qsTr("%1 devices").arg(household.members.length)
    }
    Action {
        objectName: "hiveAdd"
        visible: !household.conflict && household.info?.join !== "block"
        x: household.width - width; y: 55; primary: true
        text: qsTr("＋   Add device")
        onClicked: root.panel = "add"
        onVisualFocusChanged: if (visualFocus) household.contentY = 0
    }
    Column {
        id: sections
        width: household.width; y: 143; spacing: 20
        HivePanel {
            visible: !household.conflict
            HiveRow {
                title: qsTr("Who can manage this Hive?")
                detail: (household.info?.mode === "open" ? qsTr("Anyone using a member PC can add and remove devices, change these rules and share updates.")
                      : household.info?.mode === "protected" ? qsTr("Members need the Hive password to add or remove devices, change these rules or share updates.")
                      : household.info?.password ? qsTr("Only administrators with the Hive password can add or remove devices, change these rules or share updates.")
                      : qsTr("Only administrators can add or remove devices, change these rules or share updates."))
                      + " " + qsTr("Nobody decides here who may see or control a PC. That is up to each PC.")
                Action {
                    objectName: "management"
                    enabled: household.editable
                    text: household.modeNames[household.modes.indexOf(household.info?.mode)] || ""
                    Accessible.name: qsTr("Hive management · %1").arg(text)
                    onClicked: manage.begin("management")
                }
            }
            HiveRow {
                title: qsTr("Joining method")
                detail: household.info?.join === "block" ? qsTr("Nobody new gets in. Devices that are in your Hive keep their access, and copies of ChubbyLight.exe stay valid for later.")
                                                         : qsTr("Applies to new devices only.")
                Picker {
                    objectName: "joining"
                    enabled: household.editable
                    Accessible.name: qsTr("Joining method")
                    model: household.joinNames
                    currentIndex: household.joins.indexOf(household.info?.join)
                    onActivated: i => {
                        currentIndex = Qt.binding(() => household.joins.indexOf(household.info?.join))
                        if (i === currentIndex && household.joins[i] !== "password") return
                        manage.begin("join")
                        method.currentIndex = i
                    }
                }
            }
            HiveRow {
                title: "ChubbyLight.exe"
                detail: qsTr("The same file for every PC. Keep it private. “Replace” makes old copies useless.")
                Action { objectName: "copyHive"; enabled: household.editable; text: qsTr("Make a copy"); onClicked: manage.begin("copy") }
                Action { objectName: "replaceHive"; enabled: household.editable; text: qsTr("Replace"); onClicked: manage.begin("replace") }
            }
        }
        HivePanel {
            visible: household.conflict
            HiveRow {
                title: qsTr("Conflicting settings")
                detail: household.info?.disputedAuthor ? qsTr("Membership changed while a new member set access rules. Sharing is blocked. Leave this Hive to start over.")
                      : !household.choices.length ? qsTr("No administrator remains to approve changes.")
                      : !household.branches.length ? qsTr("An administrator needs to approve a choice on another PC.")
                      : qsTr("Each set of rules must approve the same choice before access resumes.")
                Action {
                    objectName: "freshHive"
                    text: qsTr("Leave Hive…")
                    enabled: !root.busy && !!household.info?.root
                    onClicked: manage.begin("startFresh")
                }
            }
            Repeater {
                model: household.choices
                HiveRow {
                    id: option
                    required property var modelData
                    readonly property var admins: household.members.filter(p => modelData.admins.includes(p.id))
                    title: household.choiceName(modelData)
                    detail: (modelData.password ? qsTr("Hive password required") : qsTr("No Hive password"))
                            + (modelData.mode === "restricted" ? " · " + (admins.length
                               ? qsTr("Admins — %1").arg(admins.map(p => p.name).join(", ")) : qsTr("No administrator remains")) : "")
                    Action {
                        objectName: "choose-" + option.modelData.id
                        text: qsTr("Choose")
                        Accessible.name: qsTr("Choose %1").arg(option.title)
                        enabled: !root.busy && household.branches.length > 0 && (option.modelData.mode !== "restricted" || option.admins.length > 0)
                        onClicked: manage.begin("endorse", option.modelData.id)
                        onVisualFocusChanged: if (visualFocus) root.reveal(household, this)
                    }
                }
            }
        }
        Repeater {
            model: root.features.filter(feature => feature.hivePanel)
            Loader {
                required property var modelData
                width: sections.width
                sourceComponent: modelData.hivePanel
            }
        }
        Label { text: qsTr("Members"); topPadding: 12; font.bold: true; font.pixelSize: 21 }
        HivePanel {
            // Shrink only once the service confirms the change.
            animateHeight: household.enabled
            Repeater {
                // Keep the buttons in place across status updates. A change of membership
                // or access rules cancels a pending removal below.
                model: household.members.length
                HiveRow {
                    id: member
                    required property int index
                    readonly property var modelData: household.members[index] || ({id:"", name:""})
                    readonly property bool isSelf: modelData.id === household.info?.self
                    readonly property bool confirming: !!household.removing && household.removing === modelData.id
                    title: modelData.name
                    detail: confirming ? qsTr("Removes access as PCs sync and cancels old invitations.")
                        : (isSelf ? qsTr("This PC") : modelData.phone ? qsTr("Phone") : modelData.online ? qsTr("Online") : modelData.behind ? qsTr("Only reachable from %1").arg(modelData.behind) : qsTr("Offline · Syncs when back online"))
                            + (household.info?.admins.includes(modelData.id) ? qsTr(" · Admin") : "")
                            + root.features.map(f => f.memberDetail?.(modelData)).filter(Boolean).map(s => " · " + s).join("")
                    Action {
                        objectName: "confirmRemove-" + member.modelData.id
                        visible: member.confirming
                        primary: true
                        text: qsTr("Remove device")
                        Accessible.name: qsTr("Confirm removal of %1").arg(member.title)
                        onClicked: {
                            if (!member.confirming || !manage.available || !household.editable || household.info.password) return
                            household.removing = ""
                            root.hiveRequested({op:"remove", id:member.modelData.id, password:"", revision:household.info.revision})
                        }
                    }
                    Action {
                        objectName: "remove-" + member.modelData.id
                        // A double click lands on Cancel, never on the confirmation.
                        text: member.confirming ? qsTr("Cancel") : qsTr("Remove")
                        Accessible.name: member.confirming ? text : qsTr("Remove %1").arg(member.title)
                        visible: !member.isSelf && household.editable
                        onClicked: {
                            if (household.info.password) manage.begin("remove", member.modelData.id)
                            else if (manage.available) household.removing = member.confirming ? "" : member.modelData.id
                        }
                        onVisualFocusChanged: if (visualFocus) root.reveal(household, this)
                    }
                }
            }
        }
    }
    Dialog {
        id: manage
        parent: root
        objectName: "hiveDialog"
        property string operation
        property string target
        property var admins: []
        property bool withPassword
        readonly property bool protection: operation === "management"
        readonly property bool joining: operation === "join"
        readonly property bool voting: operation === "endorse"
        readonly property bool leaving: operation === "startFresh"
        readonly property var info: household.info
        readonly property var branch: household.branches[method.currentIndex]
        readonly property var choice: household.choices.find(c => c.id === target)
        readonly property string mode: protection ? household.modes[method.currentIndex] || "" : info?.mode || ""
        readonly property string join: joining ? household.joins[method.currentIndex] || "" : info?.join || ""
        readonly property bool restricted: protection && mode === "restricted"
        readonly property bool wantsPassword: joining ? join === "password" : protection && (mode === "protected" || (restricted && withPassword))
        readonly property bool hasPassword: joining ? info?.join === "password" : !!info?.password
        readonly property bool needsCurrent: !leaving && (voting ? !!branch?.password : !!info?.password)
        readonly property bool available: root.hivePage && root.launcherVisible && !root.busy && !root.exporting && !root.incoming.length
        readonly property string policy: JSON.stringify([info, household.members.map(m => [m.id, m.name])])
        onPolicyChanged: { household.removing = ""; if (visible) close() }
        onAvailableChanged: if (!available) { household.removing = ""; close() }
        onAboutToHide: { replacement.clear(); current.clear() }
        function begin(action, id = "") {
            household.removing = ""
            if (!available || (action === "startFresh" ? !household.conflict || !info?.root
                    : action === "endorse" ? !household.branches.length : !household.editable)) return
            operation = action
            target = id
            withPassword = info.password
            admins = household.members.filter(m => m.id === info.self || info.admins.includes(m.id)).map(m => m.id)
            method.currentIndex = protection ? household.modes.indexOf(info.mode) : joining ? household.joins.indexOf(info.join) : 0
            adminList.contentY = 0
            open()
            cancelHive.forceActiveFocus()
        }
        function send() {
            if (!opened || !available || !confirmHive.enabled) return
            const command = {op:operation, password:needsCurrent ? current.text : ""}
            if (info.revision) command.revision = info.revision
            if (protection || joining) {
                const updated = wantsPassword ? replacement.text || null : hasPassword ? "" : null
                command.op = "configure"
                command.management = mode
                command.admins = mode === "restricted" ? admins : []
                command.managementPassword = protection ? updated : null
                command.join = join
                command.joinPassword = joining ? updated : null
            } else if (operation === "remove") command.id = target
            else if (leaving) command.root = info.root
            else if (voting) {
                command.branch = branch.id
                command.target = target
            }
            close()
            root.hiveRequested(command)
        }
        closePolicy: C.Popup.CloseOnEscape
        contentItem: Column {
            spacing: 14
            Label {
                width: parent.width; font.pixelSize: 21; font.bold: true; font.letterSpacing: -0.5
                wrapMode: Text.Wrap; maximumLineCount: 3
                text: manage.protection ? qsTr("Hive management") : manage.joining ? qsTr("Joining method")
                    : manage.operation === "copy" ? qsTr("Make another copy")
                    : manage.operation === "replace" ? qsTr("Replace invitation?")
                    : manage.leaving ? qsTr("Leave this Hive?")
                    : manage.voting ? qsTr("Approve this choice?")
                    : qsTr("Remove %1?").arg(household.members.find(pc => pc.id === manage.target)?.name || "")
            }
            Label {
                width: parent.width; color: "#b9bbcc"; wrapMode: Text.Wrap
                text: manage.restricted ? qsTr("Choose administrators. This PC stays an administrator.")
                    : manage.protection ? (manage.mode === "open" ? qsTr("Anyone using a member PC can remove devices or change these rules.")
                         : qsTr("Members need the Hive password to add or remove devices, change these rules or share updates."))
                    : manage.joining ? (manage.join === "block" ? qsTr("Nobody new gets in. Existing members keep their access. To make old copies of ChubbyLight.exe useless, replace the invitation instead.")
                         : qsTr("Existing members keep their access. Each PC still decides who can see and control it."))
                    : manage.operation === "copy" ? qsTr("Save another private ChubbyLight.exe. Existing copies keep working. It is small, because each PC gets its features from one of yours or from the internet.")
                    : manage.operation === "replace" ? qsTr("Old copies stop working as each PC syncs. Existing members stay joined. Remove unfamiliar devices separately.")
                    : manage.leaving ? qsTr("This PC will start a separate Hive with sharing paused and joining blocked. It will forget all members and their access settings. The other PCs won’t change.")
                    : manage.voting ? qsTr("Keep %1. Select which rules to use for this approval.").arg(manage.choice ? household.choiceName(manage.choice) : "")
                    : qsTr("This device loses access as each PC syncs. Old invitations stop working too.")
            }
            Picker {
                id: method
                objectName: "hiveMethod"
                visible: manage.protection || manage.joining || manage.voting
                width: parent.width; height: 43
                Accessible.name: manage.voting ? qsTr("Approve under") : manage.joining ? qsTr("Joining method") : qsTr("Hive management")
                model: manage.protection ? household.modeNames : manage.joining ? household.joinNames
                     : household.branches.map(c => household.choiceName(c))
                onActivated: { current.clear(); replacement.clear() }
            }
            Flickable {
                id: adminList
                interactive: !method.popup.visible
                visible: manage.restricted
                width: parent.width; height: Math.min(contentHeight, 112)
                contentHeight: adminRows.height + 8
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                C.ScrollBar.vertical: C.ScrollBar { policy: adminList.height < adminList.contentHeight ? C.ScrollBar.AlwaysOn : C.ScrollBar.AsNeeded }
                Column {
                    id: adminRows
                    x: 5; y: 4; width: parent.width - 20; spacing: 7
                    Repeater {
                        model: household.members
                        Toggle {
                            required property var modelData
                            objectName: "admin-" + modelData.id
                            width: adminRows.width
                            text: modelData.name
                            enabled: modelData.id !== manage.info?.self
                            opacity: enabled ? 1 : 0.7
                            on: manage.admins.includes(modelData.id)
                            onClicked: manage.admins = on ? manage.admins.filter(id => id !== modelData.id) : manage.admins.concat(modelData.id)
                            onVisualFocusChanged: if (visualFocus) adminList.contentY = Math.min(adminList.contentHeight - adminList.height, y)
                        }
                    }
                }
            }
            Toggle {
                objectName: "requireHivePassword"
                visible: manage.restricted
                text: qsTr("Administrators must also enter a password")
                on: manage.withPassword
                onClicked: manage.withPassword = !manage.withPassword
            }
            HivePassword {
                id: replacement
                objectName: "newHivePassword"
                visible: manage.wantsPassword
                placeholderText: manage.joining
                    ? (manage.hasPassword ? qsTr("New joining password · Leave blank to keep it") : qsTr("New joining password"))
                    : (manage.hasPassword ? qsTr("New Hive password · Leave blank to keep it") : qsTr("New Hive password"))
            }
            HivePassword {
                id: current
                objectName: "currentHivePassword"
                visible: manage.needsCurrent
                placeholderText: qsTr("Current Hive password")
            }
            Action {
                id: confirmHive
                objectName: "confirmHive"
                width: parent.width; primary: true
                enabled: manage.available && (manage.leaving ? household.conflict && !!manage.info?.root : manage.voting ? !!manage.branch && !!manage.choice : household.editable)
                      && (!manage.wantsPassword || manage.hasPassword || replacement.length > 0)
                      && (!manage.needsCurrent || current.length > 0)
                text: manage.protection || manage.joining ? qsTr("Save changes")
                    : manage.operation === "copy" ? qsTr("Save a copy…")
                    : manage.operation === "replace" ? qsTr("Replace invitation…")
                    : manage.leaving ? qsTr("Leave and start a new Hive")
                    : manage.voting ? qsTr("Approve choice") : qsTr("Remove device")
                onClicked: manage.send()
            }
            Action {
                id: cancelHive
                objectName: "cancelHive"
                width: parent.width
                text: qsTr("Cancel")
                onClicked: manage.close()
            }
        }
    }
}
