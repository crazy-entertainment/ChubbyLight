import QtQuick
import QtTest
import "../../client/ui"

Item {
    width: 780
    height: 490
    property var setup: wizard
    Prepare {
        id: wizard
        anchors.fill: parent
        localName: "Living Room"
        visible: setup === wizard
    }
    Setup {
        id: installer
        anchors.fill: parent
        localName: "Living Room"
        visible: setup === installer
    }
    function showPage(view, mode) {
        setup = view
        setup.mode = mode
        setup.forceActiveFocus()
    }
    SignalSpy { id: prepareSpy; target: wizard; signalName: "prepare" }
    SignalSpy { id: installSpy; target: setup; signalName: "install" }
    SignalSpy { id: folderSpy; target: setup; signalName: "folderRequested" }
    SignalSpy { id: closeSpy; target: setup; signalName: "closeRequested" }
    SignalSpy { id: credentialSpy; target: installer; signalName: "submitCredential" }
    SignalSpy { id: fileSpy; target: installer; signalName: "fileRequested" }
    SignalSpy { id: laterSpy; target: installer; signalName: "joinLater" }
    SignalSpy { id: cancelSpy; target: installer; signalName: "cancelEnrollment" }
    TestCase {
        name: "Prepare"
        when: windowShown
        // The real features and one that doesn't exist, because a new one must not need anything else here.
        function initTestCase() {
            installer.features = ["host", "viewer", "agents", "clipboard", "remote", "screens", "control", "microphone", "messenger", "updates"].map(folder => {
                const request = new XMLHttpRequest()
                request.open("GET", Qt.resolvedUrl("../../features/" + folder + "/feature.json"), false)
                request.send()
                return Object.assign({size:folder === "host" ? 68000000 : folder === "viewer" ? 34800000 : 600000}, JSON.parse(request.responseText))
            }).concat({name:"Something new", bit:1024, about:"Nobody has built it yet.", size:3000000})
        }
        function bit(name) { return installer.features.find(f => f.name === name).bit }
        function row(title) { return findChild(setup, "summary-" + title)?.text }
        // All tests share these windows.
        function init() {
            for (const view of [wizard, installer]) Object.assign(view, {installed:false, busy:false, errorText:"", page:0, animationsEnabled:true, localName:"Living Room"})
            Object.assign(installer, {enrolling:false, knocking:false, collecting:false, problem:null, joinChallenge:"", sponsorName:"", host:"", origin:"", deviceCode:"",
                                      before:0, present:false, decided:false, customizing:false, pending:false, available:0, selection:0, installedVersion:"", newVersion:""})
            Object.assign(wizard, {prepared:false, protectedDraft:false})
            for (const spy of [prepareSpy, installSpy, folderSpy, closeSpy, credentialSpy, cancelSpy, fileSpy, laterSpy]) spy.clear()
        }
        function shot(label) {
            wait(430)
            const img = grabImage(setup)
            verify(img.width === 780 && img.height === 490)
            img.save("qt-"+label+".png")
        }
        function click(id) {
            let b = findChild(setup,id)
            verify(b !== null)
            mouseClick(b, b.width*0.5, b.height*0.5)
            mouseMove(setup, 530, 327)
        }
        // The public installer creates a Hive. It has nothing to say about what a PC can do.
        function test_setup() {
            showPage(wizard, "prepare")
            verify(!findChild(wizard, "feature-Host") && !findChild(wizard, "sessionPicker"))
            compare(setup.step, "welcome")
            shot("prepare")
            click("next")
            compare(setup.step, "access")
            compare(setup.accessOptions, {management:"restricted", managementPassword:"", join:"ask", joinPassword:""})
            shot("access")
            click("next")
            compare(setup.step, "review")
            verify(findChild(setup, "review-New devices").text === "Approval" && findChild(setup, "review-Hive management").text === "Administrators only")
            shot("review")
            click("previous")
            wait(250)
            compare(setup.step, "access")
            click("next")
            wait(250)
            click("next")
            compare(prepareSpy.count, 1)
            setup.busy = true
            click("next")
            compare(prepareSpy.count, 1)
            shot("busy")
            setup.busy = false
            setup.errorText = "The file already exists. Choose another folder or rename the file, then try again."
            shot("error")
            setup.errorText = ""
            setup.prepared = true
            shot("ready")
            click("next")
            compare(installSpy.count, 1)
            setup.prepared = false
            setup.animationsEnabled = false
            setup.page = 0
            keyClick(Qt.Key_Return)
            compare(setup.step, "access")
            keyClick(Qt.Key_Escape)
            compare(setup.step, "welcome")
            keyClick(Qt.Key_Escape)
            compare(closeSpy.count, 1)
            // A PC that has ChubbyLight goes on in Setup, which shows what is there.
            showPage(wizard, "change")
            shot("change-public")
            click("next")
            compare(installSpy.count, 2)
            compare(prepareSpy.count, 1)
        }
        function test_setupAccess() {
            showPage(wizard, "prepare")
            setup.animationsEnabled = false
            setup.page = 1
            const join = findChild(setup, "joinPicker"), management = findChild(setup, "managementPicker"), next = findChild(setup, "next")
            const joinPassword = findChild(setup, "joinPassword"), hivePassword = findChild(setup, "managementPassword"), confirm = findChild(setup, "managementPasswordConfirm")
            click("joinPicker")
            tryCompare(join.popup, "visible", true)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            compare(setup.accessOptions.join, "pin")
            join.currentIndex = 2
            click("requirePassword")
            shot("restricted")
            click("next")
            compare(setup.step, "passwords")
            verify(!next.enabled)
            keyClick(Qt.Key_Return)
            compare(setup.step, "passwords")
            keyClick(Qt.Key_Tab)
            verify(joinPassword.activeFocus)
            for (const prefix of ["join", "management"]) {
                const first = findChild(setup, prefix + "Password"), repeat = findChild(setup, prefix + "PasswordConfirm")
                verify(first.visible && repeat.visible && first.echoMode === TextInput.Password && repeat.echoMode === TextInput.Password)
                first.text = repeat.text = prefix + " test"
                compare(setup.accessOptions[prefix + "Password"], "")
            }
            confirm.text = "typo"
            verify(!next.enabled)
            shot("passwords")
            confirm.text = hivePassword.text
            confirm.forceActiveFocus()
            keyClick(Qt.Key_Return)
            compare(setup.step, "review")
            compare(setup.accessOptions, {management:"restricted", managementPassword:"management test", join:"password", joinPassword:"join test"})
            shot("restricted-review")
            click("previous")
            compare(setup.accessOptions.joinPassword, "")
            click("previous")
            click("requirePassword")
            compare(hivePassword.text + confirm.text, "")
            management.currentIndex = 1
            join.currentIndex = 3
            compare(joinPassword.text, "")
            compare(setup.accessOptions.join + setup.accessOptions.management, "instantprotected")
            click("next")
            verify(!next.enabled && hivePassword.visible && !joinPassword.visible)
            hivePassword.text = confirm.text = "sample"
            click("next")
            verify(setup.copy[1].includes("automatically"))
            click("next")
            compare(prepareSpy.count, 1)
            compare(setup.accessOptions.managementPassword, "sample")
            setup.prepared = true
            compare(hivePassword.text + confirm.text + setup.accessOptions.managementPassword, "")
            setup.prepared = false
            setup.page = 1
            management.currentIndex = 2
            join.currentIndex = 4
            click("next")
            compare(setup.step + setup.accessOptions.join + setup.accessOptions.management, "reviewblockopen")
            management.currentIndex = join.currentIndex = 0
        }
        // Most people take what is recommended: they see what that means, and nobody gets in without being asked about.
        function test_setupRecommended() {
            installer.available = 0
            installer.origin = "STUDIO"
            showPage(installer, "founder")
            compare(setup.step, "start")
            verify(!findChild(setup, "next").visible)
            tryVerify(() => findChild(setup, "recommended").activeFocus)
            shot("start")
            click("recommended")
            compare(setup.step, "summary")
            const gets = row("This PC gets")
            verify(gets.includes("Host") && gets.includes("Viewer") && gets.includes("Messenger") && !gets.includes("AI agents") && !gets.includes("Remote") && !gets.includes("new"))
            verify(row("Who can connect").startsWith("Ask each time") && row("AI agents") === "Not installed")
            compare(setup.rule, "ask")
            compare(row("Download"), "106 MB from STUDIO")
            shot("summary")
            click("next")
            compare(installSpy.count, 1)
            installer.available = 2047
            compare(row("Download"), "Nothing. Everything is here.")
            // Getting the features, with a way out at every point.
            installer.progress = -1
            installer.collecting = true
            compare(setup.step, "collect")
            verify(!findChild(setup, "next").visible)
            installer.progress = 0.4
            shot("collect")
            click("previous")
            compare(cancelSpy.count, 1)
            installer.collecting = false
            compare(setup.step, "summary")
            installer.problem = {missing:256 | 512, offline:true}
            verify(setup.step === "missing" && setup.copy[1].includes("Host, Viewer") && setup.copy[1].includes("connection"))
            shot("missing")
            click("next")
            compare(installSpy.count, 2)
            verify(!installer.problem)
            installer.problem = {missing:1024, offline:false}
            verify(setup.copy[1].includes("Something new"))
            click("extra")
            compare(fileSpy.count, 1)
            click("previous")
            compare(setup.step, "summary")
            click("previous")
            compare(setup.step, "start")
            setup.installed = true
            shot("first")
            verify(setup.copy[1].includes("Add device"))
            setup.missingShortcut = true
            shot("no-shortcut")
            click("appFolder")
            compare(folderSpy.count, 1)
            setup.missingShortcut = false
            click("next")
            compare(closeSpy.count, 1)
        }
        // Everything else is up to whoever sits at this PC.
        function test_setupCustomize() {
            showPage(installer, "join")
            setup.animationsEnabled = false
            setup.selection = 0
            click("customize")
            compare(setup.step, "features")
            // What only works beside a stream can't be ticked alone.
            const voice = findChild(setup, "feature-Microphone")
            verify(!voice.enabled)
            click("feature-Microphone")
            compare(setup.selection, 0)
            shot("select")
            const list = [...Array(11).keys()].map(i => setup.features[i].name)
            for (const name of list) {
                const choice = findChild(setup, "feature-" + name)
                mouseMove(choice, 5, 5)
                const about = findChild(setup, "about")
                tryVerify(() => about.text.includes(setup.features.find(f => f.name === name).about.slice(0, 20)))
                verify(about.mapToItem(setup, 0, about.height).y < findChild(setup, "next").mapToItem(setup, 0, 0).y - 10, name)
            }
            // Messages alone.
            click("feature-Messenger")
            compare(setup.selection, 64)
            compare(setup.route.join(), "start,features,summary")
            click("next")
            verify(row("Who can connect").startsWith("Nobody") && row("Messages") && !row("Download").includes("106"))
            shot("messenger-only")
            click("previous")
            click("feature-Host")
            click("feature-Microphone")
            click("feature-AI agents")
            compare(setup.selection, 64 | 256 | 32 | 1)
            // Whatever needs a stream goes with it.
            click("feature-Host")
            compare(setup.selection, 65)
            click("feature-Host")
            click("feature-Remote")
            shot("multiple")
            click("next")
            compare(setup.step, "access")
            const access = findChild(setup, "accessPicker"), pictures = findChild(setup, "picturesPicker")
            compare(setup.rule + setup.previews, "asknormal")
            verify(!pictures.visible)
            shot("who")
            access.currentIndex = 1
            verify(pictures.visible)
            pictures.currentIndex = 1
            compare(setup.rule + setup.previews, "instantblur")
            shot("who-instant")
            access.currentIndex = 3
            compare(setup.previews, "normal")
            click("next")
            compare(setup.step, "password")
            const next = findChild(setup, "next"), first = findChild(setup, "accessPassword"), repeat = findChild(setup, "accessPasswordConfirm")
            verify(!next.enabled && first.visible)
            first.text = "honey"
            repeat.text = "hone"
            verify(!next.enabled)
            repeat.text = "honey"
            shot("who-password")
            click("next")
            compare(setup.step + setup.rulePassword, "summaryhoney")
            verify(row("Who can connect").startsWith("Password") && row("AI agents").includes("until you allow it"))
            shot("custom-summary")
            click("next")
            compare(installSpy.count, 1)
            setup.installed = true
            compare(first.text, "")
            setup.installed = false
            // Whoever goes back and takes what is recommended gets that, whatever they looked at before.
            access.currentIndex = 1
            pictures.currentIndex = 1
            while (setup.step !== "start") click("previous")
            click("recommended")
            compare(setup.step + setup.rule + setup.previews + setup.rulePassword, "summaryasknormal")
            verify(row("Who can connect").startsWith("Ask each time"))
            access.currentIndex = pictures.currentIndex = 0
            // The program was removed, but the PC never left its Hive.
            installer.returning = true
            click("previous")
            verify(setup.copy[1].includes("still has its place"))
            installer.returning = false
        }
        // A file from the download page of another PC asks there first, and then goes on like the private one.
        function test_setupKnock() {
            installer.host = installer.origin = "STUDIO"
            showPage(installer, "welcome")
            compare(setup.step, "start")
            click("recommended")
            compare(installer.copy[2], "Install and join")
            click("next")
            compare(installSpy.count, 1)
            installer.deviceCode = "A0413BF8"
            installer.knocking = true
            compare(installer.copy[0], "Say yes on STUDIO")
            verify(!findChild(setup,"next").visible && findChild(setup, "approvalCode").text === "A0413BF8")
            shot("setup-knock")
            click("previous")
            compare(cancelSpy.count, 1)
            installer.knocking = false
            installer.errorText = "STUDIO said no."
            tryVerify(() => findChild(setup,"setupError").visible && findChild(setup,"next").enabled)
            shot("setup-refused")
            installer.errorText = ""
            installer.mode = "join"
            compare(installer.step, "summary")
            installer.enrolling = true
            verify(!findChild(setup,"next").visible)
            installer.joinChallenge = "pin"
            tryVerify(() => findChild(setup,"next").visible)
            // One that is installed already only asks.
            installer.enrolling = false
            installer.mode = "welcome"
            installer.present = true
            verify(setup.step === "welcome" && setup.copy[2] === "Join Hive")
        }
        function test_setupUpdate() {
            installer.animationsEnabled = false
            installer.localName = "Desk"
            installer.installedVersion = "21 December 2026, 10:00"
            installer.newVersion = "23 December 2026, 14:05"
            showPage(installer, "update")
            compare(installer.copy[0], "Update ChubbyLight?")
            verify(installer.copy[1].includes("23 December") && installer.copy[1].includes("21 December") && installer.copy[2] === "Update")
            shot("update")
            installer.installedVersion = installer.newVersion
            compare(installer.copy[2], "Install again")
            installer.newVersion = installer.installedVersion = ""
            compare(installer.copy[2], "Update")
            installer.installed = true
            compare(installer.copy[0], "Desk is up to date")
            shot("updated")
            installer.installed = false
            // An old copy of the private file changes nothing.
            installer.installedVersion = "23 December 2026, 14:05"
            installer.newVersion = "21 December 2026, 10:00"
            installer.mode = "newer"
            verify(setup.copy[1].includes("newer") && setup.copy[2] === "Open ChubbyLight")
            shot("newer")
            click("next")
            compare(closeSpy.count, 1)
            compare(installSpy.count, 0)
        }
        // From Settings: only what changes, and a decision about access if there was none.
        function test_setupChange() {
            installer.animationsEnabled = false
            const now = 64 | 128
            Object.assign(installer, {before:now, selection:now, available:now, decided:true, present:true, installedVersion:"A", newVersion:"A"})
            showPage(installer, "change")
            compare(setup.step, "summary")
            verify(!findChild(setup, "next").enabled)
            installer.selection = 128 | 1
            verify(row("Adds") === "AI agents" && row("Removes") === "Messenger" && row("Permissions") && row("AI agents").includes("until you allow it") && !row("Who can connect"))
            shot("change")
            click("next")
            compare(installSpy.count, 1)
            installer.selection = now | 256
            compare(setup.step, "access")
            click("next")
            verify(setup.step === "summary" && row("Who can connect").startsWith("Ask") && row("Download") === "68 MB from the internet")
            installer.newVersion = "B"
            compare(row("Version"), "B instead of A")
            shot("change-host")
            setup.installed = true
            verify(setup.copy[1].includes("stayed"))
            shot("changed")
            // Whoever opens a file with features chooses first.
            setup.installed = false
            Object.assign(installer, {selection:now, decided:false, customizing:true, page:0})
            compare(setup.step, "features")
            verify(findChild(setup, "feature-Messenger").checked && !findChild(setup, "feature-Host").checked)
        }
        function test_setupDraft() {
            showPage(wizard, "recover")
            setup.protectedDraft = true
            const field = findChild(setup, "joinCredential")
            verify(field.visible && !findChild(setup, "next").enabled)
            shot("recover")
            field.text = "fixture"
            compare(setup.recoveryPassword, "fixture")
            click("next")
            compare(prepareSpy.count, 1)
            setup.busy = true
            compare(setup.recoveryPassword, "")
            setup.prepared = true
            setup.busy = false
            compare(setup.step, "ready")
            setup.prepared = false
            setup.protectedDraft = false
            verify(!field.visible && findChild(setup, "next").enabled)
            showPage(installer, "rejoin")
            shot("rejoin")
            setup.enrolling = true
            compare(setup.step, "enroll")
            setup.enrolling = false
        }
        function test_setupEnrollment() {
            showPage(installer, "join")
            const field = findChild(setup, "joinCredential")
            const next = findChild(setup, "next")
            const error = findChild(setup, "setupError")
            const code = findChild(setup, "approvalCode")
            setup.enrolling = true
            compare(setup.step, "enroll")
            shot("finding")
            setup.offline = true
            compare(setup.copy[0], "Waiting for your network")
            verify(!field.visible && !next.visible)
            shot("offline")
            // The PC can be set up without the others. It joins when one of them is there.
            click("extra")
            compare(laterSpy.count, 1)
            setup.offline = false
            compare(setup.copy[0], "Looking for a member PC")
            setup.showNetworkHelp = true
            verify(setup.copy[1].includes("install now"))
            shot("join-network")
            click("extra")
            compare(laterSpy.count, 2)
            // Someone in the Hive has to let it back in, so there is no later.
            const mode = setup.mode
            setup.mode = "rejoin"
            verify(!findChild(setup, "extra").visible && !setup.copy[1].includes("install now"))
            setup.mode = mode
            verify(!next.visible && !field.visible)
            keyClick(Qt.Key_Return)
            compare(installSpy.count, 0)
            setup.sponsorName = "Studio PC"
            setup.joinChallenge = "ask"
            verify(!code.visible)
            setup.deviceCode = "wrong"
            verify(!code.visible)
            setup.deviceCode = "A0413BF8"
            shot("approval")
            verify(code.visible && !next.visible)
            compare(code.text, setup.deviceCode)
            verify(setup.copy[1].includes(setup.sponsorName))
            click("previous")
            compare(cancelSpy.count, 1)
            setup.enrolling = false
            compare(setup.step, "start")
            compare(code.text, "")

            setup.animationsEnabled = false
            setup.joinChallenge = "pin"
            setup.enrolling = true
            tryCompare(field, "activeFocus", true)
            compare(field.echoMode, TextInput.Password)
            verify(!code.visible && !next.enabled)
            for (const invalid of ["0123", "1234567X", "123456789"]) {
                field.text = invalid
                verify(!next.enabled)
                keyClick(Qt.Key_Return)
            }
            compare(credentialSpy.count, 0)
            field.text = "01234567"
            keyClick(Qt.Key_Return)
            compare(credentialSpy.count, 1)
            compare(credentialSpy.signalArguments[0][0], "01234567")
            compare(field.text, "")
            setup.credentialRejected = true
            verify(error.visible && error.text.includes("PIN"))
            shot("pin-retry")
            field.text = "54321098"
            setup.sponsorName = "Laptop"
            compare(field.text, "")
            field.text = "4321"
            setup.credentialRejected = false
            setup.joinChallenge = "password"
            compare(field.text, "")
            verify(!error.visible && !next.enabled)
            field.text = "sample"
            shot("joining-password")
            click("next")
            compare(credentialSpy.count, 2)
            compare(credentialSpy.signalArguments[1][0], "sample")
            compare(field.text, "")
            field.text = "unsent"
            keyClick(Qt.Key_Escape)
            compare(cancelSpy.count, 2)
            compare(closeSpy.count, 0)
            compare(field.text, "")
            setup.enrolling = false
            setup.enrolling = true
            field.text = "unsent"
            setup.busy = true
            verify(!field.visible)
            compare(field.text, "")
            keyClick(Qt.Key_Escape)
            compare(cancelSpy.count, 2)
            setup.installed = true
            setup.busy = false
            compare(setup.step, "installed")
            verify(setup.copy[1].includes("has joined"))
            setup.pending = true
            verify(setup.copy[1].includes("as soon as"))
            shot("pending")
            verify(!field.visible && !code.visible)
            click("next")
            compare(closeSpy.count, 1)
            compare(credentialSpy.count, 2)
            compare(installSpy.count, 0)
        }
    }
}
