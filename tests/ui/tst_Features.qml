import QtQuick
import QtTest

// What the window offers for every choice in Setup.
Item {
    width: 1360; height: 850
    Loader { id: screen; anchors.fill: parent }
    TextEdit { id: pasted; visible: false; textFormat: TextEdit.PlainText }
    SignalSpy { id: start; target: screen.item; signalName: "connectRequested" }

    TestCase {
        name: "Features"
        when: windowShown
        function init() {
            screen.source = Qt.resolvedUrl("../../client/ui/Home.qml")
            tryCompare(screen, "status", Loader.Ready)
        }
        function cleanup() { screen.source = "" }
        function read(file) {
            const request = new XMLHttpRequest()
            request.open("GET", Qt.resolvedUrl(file), false)
            request.send()
            return request.responseText
        }
        // A feature that brings nothing, and one that only adds a choice. Everything else must cope with that.
        function test_small_feature() {
            const home = screen.item
            home.addFeature("Quiet", 'import QtQuick\nQtObject { property var home; readonly property string name: "Quiet" }')
            home.addFeature("Extra", `import QtQuick
                QtObject {
                    property var home
                    readonly property string name: "Extra"
                    readonly property bool offered: true
                    readonly property string option: "One more choice"
                    property bool chosen: true
                }`)
            verify(findChild(home,"option-Extra").on && !findChild(home,"option-Quiet").visible && !home.replacement && !home.maker)
            home.resetSource()
            compare(home.requestText({feature:"Quiet"}), "A PC is asking to see your desktop.")
            for (const name of ["Quiet","Unknown"])
                compare(home.featureFailure(name,"failed"), name + " isn’t available on the other PC. Install ChubbyLight there again.")
        }
        function test_selection_data() {
            return [0, 4, 8, 12].map(mask => ({tag: String(mask), mask}))
        }
        function test_selection(data) {
            const remote = !!(data.mask & 4)
            const multi = !!(data.mask & 8)
            const home = screen.item
            home.Window.window.x = 0
            home.localName = "Desk"
            home.displays = [{device:"A", key:"one", route:"idA", title:"TV", number:1},
                             {device:"B", key:"two", route:"idB", title:"Desk", number:2}]
            home.here = "A"
            home.serviceReady = true
            home.computers = [{id:"one", name:"Studio", online:true,
                               screens:[{id:"a",name:"Left"}, {id:"b",name:"Right"}]}]
            if (remote) {
                home.addFeature("Remote", read("../../features/remote/Remote.qml"))
                verify(home.featureFailure("Remote","driver").includes("SudoVDA"))
                verify(home.featureFailure("Remote","missing").includes("Install ChubbyLight"))
            }
            if (multi) {
                home.addFeature("Multiple screens", read("../../features/screens/Screens.qml"))
                tryVerify(() => !!home.beside)
            }
            const card = findChild(home,"pc-one")
            verify(!!card)
            mouseClick(card,card.width / 2,card.height / 2)
            tryCompare(home, "panel", "choose")
            const stream = findChild(home,"stream")
            tryCompare(stream.parent, "progress", 1)
            tryVerify(() => stream.activeFocus && stream.enabled)
            compare(!!findChild(home,"option-Remote"), remote)
            compare(!!findChild(home,"select-b"), multi)
            compare(!!findChild(home,"select-add"), multi && remote)
            if (remote) {
                const option = findChild(home,"option-Remote")
                option.click()
                verify(home.replacement && stream.enabled)
                home.computers = [Object.assign({}, home.computers[0], {screenMaker:""})]
                verify(option.visible && !stream.enabled && !home.maker)
                option.click()
                verify(!option.visible && stream.enabled && !home.replacement)
                home.computers = [Object.assign({}, home.computers[0], {screenMaker:"Remote"})]
                verify(findChild(home,"option-Remote").visible && !!home.maker)
            }
            if (multi) {
                const second = findChild(home,"select-b")
                // Newly inserted cards share the column origin until its first layout.
                waitForRendering(second)
                if (remote) {
                    const add = findChild(home,"select-add")
                    const offset = add.mapToItem(second,0,0)
                    verify(Math.abs(offset.x) >= second.width || Math.abs(offset.y) >= second.height)
                }
                mouseClick(second, second.width / 2, second.height / 2)
                tryVerify(() => home.several)
                const together = findChild(home,"combineScreens")
                tryVerify(() => together.visible)
                together.click()
                compare(home.beside.shown.combined,true)
                together.click()
                compare(home.beside.shown.combined,false)
                const routes = JSON.parse(home.requestedRoutes)
                compare([home.sourceId, ...routes.map(r => r.screen)], ["a","b"])
                verify(routes[0].display !== home.destination.route)
            }
            const chooser = findChild(home,"sourceScreen")
            compare(chooser.visible, !multi)
            compare(findChild(home, "sourceLabel").visible, multi)
            home.computers = [Object.assign({}, home.computers[0], {screens:[
                {id:"b", name:"Studio"}, {id:"a", name:"Studio"}, {id:"c", name:""}]})]
            compare(chooser.currentText,"Studio · 2")
            compare(chooser.currentText, home.sourceName)
            compare(chooser.textAt(0),"Studio · 1")
            compare(chooser.textAt(2),"Monitor 3")
            const destination = findChild(home,"destination")
            destination.forceActiveFocus()
            keyClick(Qt.Key_Down)
            compare(home.destination.route,"idB")
            const displays = home.displays
            home.displays = [displays[0]]
            verify(!stream.enabled && destination.visible)
            compare(destination.displayText,"Choose a monitor")
            home.displays = [displays[1], displays[0]]
            compare(destination.currentText,"Desk (2)")
            verify(stream.enabled)
            if (multi) compare(JSON.parse(home.requestedRoutes)[0].display,"idA")
            start.clear()
            mouseClick(stream,stream.width / 2,stream.height / 2)
            compare(start.count,1)
            const routes = start.signalArguments[0][0].routes
            compare(routes.length, multi ? 2 : 1)
            compare([routes[0].display, routes[0].screen], ["idB","a"])
            compare(start.signalArguments[0][0].shown, multi ? {feature:"Multiple screens", combined:false} : undefined)
            if (multi) compare(home.presets["pc-one"].combined, false)
            // Each choice lives on the stream dialog and follows only this computer.
            home.panel = "settings"
            verify(!findChild(home,"combineScreens")?.visible)
            verify(!findChild(home,"fullscreen") && !findChild(home,"sendShortcuts"))
            compare(home.savedChoices, {})
        }
        // Settings only prepares a change. Setup shows it once more, and Windows asks.
        function test_changeFeatures() {
            const home = screen.item
            const item = id => findChild(home, id)
            const press = id => { const it = item(id); verify(it.visible && it.enabled, id); mouseClick(it, it.width / 2, it.height / 2) }
            const asked = createTemporaryQmlObject('import QtTest; SignalSpy { signalName: "featuresRequested" }', home)
            asked.target = home
            home.localName = "Desk"
            home.catalog = ["host", "viewer", "clipboard", "messenger", "agents", "updates"].map(name =>
                Object.assign(JSON.parse(read("../../features/" + name + "/feature.json")), {size: 12000000}))
            home.addFeature("Messenger", read("../../features/messenger/Messenger.qml"))
            home.version = {features: 256 | 512 | 2 | 64}
            home.panel = "settings"
            home.settingsSection = 3
            tryVerify(() => !!item("install-Host") && item("install-Host").on)
            verify(item("install-Copy and paste").on && !item("install-AI agents").on && !item("reviewFeatures").visible)
            wait(400)
            grabImage(home).save("features.png")
            press("install-Messenger")
            press("install-AI agents")
            verify(item("reviewFeatures").visible && item("keepSettings").on)
            wait(400)
            grabImage(home).save("features-changed.png")
            // On a small screen the list is longer than the window. What is left to confirm stays in sight and scrolls to its place.
            home.height = 560
            const view = item("preferences"), review = item("reviewFeatures")
            const seen = () => { const y = review.mapToItem(home, 0, 0).y; return y > 210 && y + review.height < home.height }
            view.contentY = 0
            tryVerify(seen)
            wait(100)
            grabImage(home).save("features-small.png")
            view.contentY = view.contentHeight - view.height
            tryVerify(seen)
            verify(item("exportFeatures").mapToItem(home, 0, 0).y + 40 < review.mapToItem(home, 0, 0).y)
            view.contentY = 0
            home.height = 850
            press("undoFeatures")
            verify(item("install-Messenger").on && !item("reviewFeatures").visible)
            // What only goes along with a stream leaves with the last of both sides.
            press("install-Host")
            verify(item("install-Copy and paste").on)
            press("install-Viewer")
            verify(!item("install-Copy and paste").on && !item("install-Copy and paste").enabled)
            compare(asked.count, 0)
            press("keepSettings")
            press("reviewFeatures")
            const change = asked.signalArguments[0][0]
            compare(change.features, 64)
            compare(Object.keys(change.forget).sort(), ["Copy and paste", "Host", "Viewer"])
            verify(change.forget.Viewer.includes("resolution"))
            // Setup changed it, and the page follows.
            home.version = {features: 64}
            tryVerify(() => !item("reviewFeatures").visible && !item("install-Host").on)
        }
        // It belongs to streaming, so it is on until the person at this PC takes it away.
        function test_copies() {
            const home = screen.item
            home.serviceReady = true
            home.localName = "Desk"
            home.computers = [{id:"one", name:"Studio", online:true}, {id:"two", name:"TV", online:false}]
            home.openHost()
            home.addFeature("Copy and paste", read("../../features/clipboard/Copy.qml"))
            const formats = findChild(home,"copyFormats")
            home.featureDone("Copy and paste", '{"mode":0,"ok":true}')
            compare(formats.currentText, "Everything")
            compare(formats.currentIndex, 2)
            compare([0,1,2].map(i => formats.textAt(i)), ["Text only", "Text and media", "Everything"])
            requested.clear()
            formats.activated(1)
            compare(Array.from(requested.signalArguments[0]), ["Copy and paste","--mode1"])
            home.featureDone("Copy and paste", '{"mode":1,"ok":true}')
            compare(formats.currentText, "Text and media")
            formats.activated(0)
            compare(Array.from(requested.signalArguments[1]), ["Copy and paste","--mode2"])
            home.featureDone("Copy and paste", '{"mode":2,"ok":true}')
            compare(formats.currentText, "Text only")
            const scroll = findChild(home,"preferences")
            tryCompare(scroll, "opacity", 1)
            home.reveal(scroll, formats)
            formats.popup.open()
            tryCompare(formats.popup, "opened", true)
            grabImage(home).save("clipboard-choices.png")
            const everything = formats.popup.contentItem.itemAtIndex(2)
            mouseClick(everything)
            tryCompare(formats.popup, "visible", false)
            compare(Array.from(requested.signalArguments[2]), ["Copy and paste","--mode0"])
            home.featureDone("Copy and paste", '{"mode":2,"ok":false}')
            compare(formats.currentText, "Text only")
            verify(home.featurePage("Copy and paste").failed && formats.enabled)
            const first = findChild(home,"copies-one")
            verify(!first.visible)
            findChild(home, "copies-devices").click()
            tryVerify(() => first.visible && first.on)
            allowed.clear()
            first.click()
            compare(Array.from(allowed.signalArguments[0]), ["one","Copy and paste",false])
            home.channels = {permissions:{"Copy and paste":{peers:[], refused:["one"], stopped:false}}}
            verify(!first.on && findChild(home,"copies-two").on && !home.stoppable.length)
            const all = findChild(home,"copies")
            verify(all.on)
            stopped.clear()
            all.click()
            compare(Array.from(stopped.signalArguments[0]), ["Copy and paste",true])
            home.channels = {permissions:{"Copy and paste":{peers:[], refused:[], stopped:true}}}
            verify(!all.on && !first.visible)
        }
        // Explorer may launch the program separately for each selected path.
        function test_explorer() {
            const home = screen.item
            home.computers = [{id:"one", name:"Studio", online:true}, {id:"two", name:"Living Room", online:false}]
            home.openHost()
            compare(home.fileMenu, "")
            home.addFeature("Messenger", read("../../features/messenger/Messenger.qml"))
            const page = home.featurePage("Messenger"), toggle = findChild(home,"sendFromExplorer")
            requested.clear()
            verify(!home.offerFiles(["C:/ignored"],"one"))
            toggle.click()
            verify(home.savedChoices.sendFromExplorer && home.fileMenu.length)
            compare(JSON.parse(home.fileRecipients).map(pc => [pc.id,pc.online]), [["two",false],["one",true]])
            verify(!home.offerFiles(["C:/ignored"]))
            verify(!home.offerFiles(["C:/ignored"], "removed"))
            verify(home.offerFiles(["C:/a b.png"], "two"))
            verify(home.offerFiles(["C:/other.txt"], "one"))
            verify(home.offerFiles(["C:/folder","C:/a b.png"], "two"))
            tryCompare(requested, "count", 2)
            compare(JSON.parse(requested.signalArguments[0][1]), {to:"two",files:["C:/a b.png","C:/folder"]})
            compare(JSON.parse(requested.signalArguments[1][1]), {to:"one",files:["C:/other.txt"]})
            verify(!page.destination)
            requested.clear()
            verify(home.offerFiles(["C:/will-not-send.txt"], "two"))
            home.computers = [{id:"one", name:"Studio", online:false}]
            tryCompare(page.settle, "running", false)
            compare(JSON.parse(home.fileRecipients)[0].online, false)
            compare(requested.count, 0)
            verify(home.offerFiles(["C:/cancel.txt"], "one"))
            toggle.click()
            verify(!page.settle.running && !home.fileMenu)
            compare(page.pendingFiles, {})
        }
        function test_notifications() {
            const home = screen.item
            home.serviceReady = true
            home.localName = "Desk"
            home.trayArea = Qt.rect(0, 0, 1920, 1080)
            home.trayIcon = Qt.rect(1700, 1044, 24, 24)
            home.computers = [{id:"one",name:"Studio",online:true},{id:"two",name:"Galaxy S25",online:true}]
            home.addFeature("Messenger", read("../../features/messenger/Messenger.qml"))
            const page = home.featurePage("Messenger"), bubble = page.bubble
            const incoming = [{id:"A", text:"Here are the pictures."}, {id:"B", file:"IMG-20261225-Christmas-with-the-family-WA0011.jpg"},
                              {id:"C", file:"images (10).jpg"}, {id:"D",text:"Which one do you like?"}].map((m,i) => Object.assign({time:1798272000000+i*1000}, m))
            const send = list => page.done(JSON.stringify({messages:{two:list}}))
            send(incoming)
            verify(bubble.visible && bubble.width < 290 && bubble.fade.running)
            tryCompare(bubble.contentItem, "opacity", 1)
            const file = findChild(bubble.contentItem,"line-1")
            compare(file.text, incoming[1].file)
            verify(file.truncated && file.lineCount === 1 && file.elide === Text.ElideMiddle)
            verify(!findChild(bubble.contentItem,"line-2").truncated)
            wait(120)
            grabImage(bubble.contentItem).save("files-bubble.png")
            const revealSecond = findChild(bubble.contentItem,"fileFolder-2")
            verify(revealSecond.visible && revealSecond.enabled)
            requested.clear()
            revealSecond.click()
            compare(JSON.parse(requested.signalArguments[0][1]), {to:"two",reveal:"C"})
            verify(bubble.visible && page.peer !== "two")
            for (let style of [1,2,0]) {
                page.setStyle("two", style)
                wait(340)
                compare(page.styleOf("two"), style)
                grabImage(bubble.contentItem).save("notice-" + style + ".png")
            }
            page.setStyle("two", -1)
            // In the installed app Home::reveal activates the launcher.
            home.revealRequested.connect(() => home.Window.window.requestActivate())
            findChild(bubble.contentItem,"bubbleSettings").click()
            tryCompare(page,"peer","two")
            const dialog = findChild(home, "chatSettingsDialog")
            const gear = findChild(home, "chatSettings")
            const option = name => findChild(dialog.contentItem, name)
            tryCompare(dialog, "opened", true)
            tryCompare(bubble, "visible", false)
            verify(!dialog.modal && gear.visible)
            compare(dialog.parent, gear)
            verify(dialog.y >= gear.height)
            compare(option("chatNotifications-0").text, "Default (On)")
            compare(option("chatNotifications").current, 0)
            verify(dialog.width < 460, "Keep the popover close to its content width")
            for (const name of ["chatStyle","chatNotifications"]) {
                const row = option(name)
                for (let i = 0; i < 4; ++i) {
                    const button = option(name + "-" + i)
                    fuzzyCompare(button.mapToItem(row, 0, button.height / 2).y, row.height / 2, 1)
                    verify(!button.contentItem.truncated)
                }
            }
            compare(option("chatStyle").current, 0)
            compare(option("chatPreview").sender, "Galaxy S25")
            mouseClick(option("chatStyle-2"))
            compare(page.styleOf("two"), 1)
            compare(page.styleOf("one"), 0)
            compare(option("chatPreview").theme, 1)
            waitForRendering(dialog.contentItem)
            grabImage(home).save("chat-settings.png")
            let captured = false
            verify(dialog.background.parent.grabToImage(result => { captured = result.saveToFile("chat-options.png") }))
            tryVerify(() => captured)
            keyClick(Qt.Key_Escape)
            tryCompare(dialog, "visible", false)
            grabImage(home).save("notification-header.png")
            mouseClick(gear)
            tryCompare(dialog, "opened", true)
            compare(option("chatStyle").current, 2)
            mouseClick(option("chatStyle-3"))
            compare(option("chatPreview").theme, 2)
            mouseClick(option("chatStyle-0"))
            compare(page.styleOf("two"), 0)
            mouseClick(option("chatNotifications-2"))
            compare(option("chatNotifications").current, 2)
            mouseClick(option("closeChatSettings"))
            tryCompare(dialog, "visible", false)
            mouseClick(gear)
            tryCompare(dialog, "opened", true)
            page.choose("one")
            tryCompare(dialog, "visible", false)
            page.choose("two")
            verify(!page.enabledFor("two") && page.enabledFor("one"))
            compare(home.savedChoices.messageNotifications, "{}")
            home.panel = ""
            send(incoming.concat({id:"E",text:"Muted"}))
            verify(!bubble.visible && page.news === 5)
            page.change("two", "off")
            const saved = home.savedChoices
            page.change("two", "session")
            compare(home.savedChoices, saved)
            page.quiet = ({})
            compare(page.setting("two"), "off")
            page.change("two", "global")
            home.panel = "settings"
            home.settingsSection = 2
            const global = findChild(home, "globalNotifications")
            tryVerify(() => !!global && global.visible)
            const previews = findChild(home, "autoWebPreviews")
            verify(!previews.on && !home.savedChoices.autoWebPreviews)
            previews.click()
            verify(previews.on && home.savedChoices.autoWebPreviews)
            home.choices = Object.assign({}, home.choices, {autoWebPreviews:"true"})
            verify(previews.on)
            previews.click()
            verify(!home.savedChoices.autoWebPreviews)
            home.reveal(findChild(home,"preferences"), previews)
            wait(400)
            grabImage(home).save("messenger-link-settings.png")
            home.reveal(findChild(home,"preferences"), findChild(home, "styleSamples"))
            wait(400)
            grabImage(home).save("notification-global.png")
            findChild(home, "style-1").click()
            compare(page.styleOf("two"), 1)
            page.setStyle("two", 2)
            compare(page.styleOf("two"), 2)
            compare(page.styleOf("one"), 1)
            global.activated(2)
            verify(!page.enabledFor("one") && !page.enabledFor("two"))
            const activity = findChild(home, "activityNotice")
            home.notifyActivity("Screen sharing", "Laptop is streaming this PC.")
            tryCompare(activity.contentItem, "opacity", 1)
            verify(activity.visible && !activity.draft.visible && activity.theme === 1)
            verify(!findChild(activity.contentItem, "bubbleSettings").visible)
            wait(100)
            grabImage(activity.contentItem).save("stream-start.png")
            activity.dismissed()
            tryCompare(activity, "visible", false)
            home.addFeature("AI agents", read("../../features/agents/Agents.qml"))
            const work = {feature:"AI agents", peer:"one", action:"run", summary:"Testing Doorlight"}
            home.notifyActivity("Remote activity", home.arrivalText(work), work.peer)
            tryCompare(activity.contentItem, "opacity", 1)
            compare(activity.messages[0].text, "Agent on Studio · Testing Doorlight")
            home.notifyActivity("Remote activity", home.arrivalText(work), work.peer)
            compare(activity.messages.length, 1)
            wait(100)
            grabImage(activity.contentItem).save("agent-start.png")
            home.notifyActivity("Remote activity", "Agent on Desk · Receiving files", "two")
            home.notifyActivity("Remote activity", "Agent on Studio · Installing ChubbyLight", "one")
            compare(activity.messages.map(m => m.text), ["Agent on Desk · Receiving files", "Agent on Studio · Installing ChubbyLight"])
            activity.dismissed()
            tryCompare(activity, "visible", false)
            page.change("two", "on")
            verify(page.enabledFor("two") && !page.enabledFor("one"))
            global.activated(1)
            page.quiet = ({})
            verify(!page.enabledFor("one") && page.enabledFor("two"))
            send(incoming.concat({id:"F",text:"Unmuted"}))
            tryCompare(bubble.contentItem, "opacity", 1)
            page.dismiss()
            verify(bubble.visible && bubble.fade.running)
            wait(80)
            const before = bubble.width
            home.computers = home.computers.map(pc => Object.assign({}, pc, {viewing:pc.id === "one"}))
            bubble.draft.text = "Still typing"
            const position = bubble.y
            home.notifyActivity("Screen sharing", "Studio is viewing your screen.", "", "one")
            compare(bubble.y, position)
            const action = findChild(activity.contentItem, "activityAction")
            verify(action.visible && action.text === "Stop")
            compare(activity.theme, bubble.theme)
            const single = home.computers
            home.computers = single.map(pc => Object.assign({}, pc, {viewing:true}))
            compare(action.text, "×")
            home.computers = single
            compare(action.text, "Stop")
            const more = incoming.concat([{id:"F", text:"We made it!"}, {id:"G", text:"Here's the view from our cabin. Wait until you see the sunset!"}])
            send(more)
            verify(page.leave.running && bubble.fade.to === 1)
            tryVerify(() => bubble.width > before)
            const settled = bubble.width
            tryCompare(activity, "width", settled)
            tryCompare(activity, "x", bubble.x)
            tryVerify(() => activity.y + activity.height + 8 === bubble.y)
            tryCompare(bubble.contentItem, "opacity", 1)
            wait(120)
            compare(bubble.width, settled)
            verify(bubble.visible && page.leave.running)
            compare(bubble.draft.text, "Still typing")
            compare(activity.width, bubble.width)
            grabImage(activity.contentItem).save("notice-sharing.png")
            let stops = 0
            home.stopSharingRequested.connect(() => ++stops)
            action.click()
            compare(stops, 1)
            tryCompare(activity, "visible", false)
            verify(bubble.visible && bubble.draft.text === "Still typing")
            bubble.draft.clear()
            grabImage(bubble.contentItem).save("notice-wide.png")
            page.setStyle("two", 1)
            const movie = {id:"H", file:"Evening.mp4", path:"C:/Evening.mp4"}
            send(more.concat([movie]))
            page.done(JSON.stringify({poster:"H", to:"two", image:Qt.resolvedUrl("../../client/ui/art/dawn.png").toString()}))
            tryVerify(() => findChild(bubble.contentItem, "attachmentPreview-" + (page.lines.length - 1))?.status === Image.Ready)
            wait(350)
            grabImage(bubble.contentItem).save("notice-video.png")
            page.dismiss()
            tryCompare(bubble, "visible", false)
        }
        function test_messenger() {
            const home = screen.item
            home.animationsEnabled = false
            home.localName = "Desk"
            home.serviceReady = true
            home.computers = [{id:"one", name:"Studio", online:true}, {id:"two", name:"Living Room", online:false}]
            requested.clear()
            home.addFeature("Messenger", read("../../features/messenger/Messenger.qml"))
            const asked = () => { const all = Array.from({length:requested.count}, (x, i) => requested.signalArguments[i][1]); requested.clear(); return all }
            verify(asked().includes("--show"))
            const answer = (messages, after="", refused) => home.featureDone("Messenger", JSON.stringify({messages, after, refused}))
            const theirs = {id:"A", mine:false, time:1798018522816, state:"received", seen:false, text:"Are you <b>there</b>?"}
            answer({one:[theirs]})
            const tab = findChild(home,"page-Messenger")
            verify(tab.visible && tab.count === 1)
            // A speech bubble over the icon in the taskbar, and an answer right in it.
            const page = home.featurePage("Messenger"), bubble = page.bubble
            compare(page.webLinks("javascript:alert(1) file:///C:/test"), [])
            compare(page.webLinks("<img src=\"https://example.org/a\">"), [])
            compare(page.webLinks("look https://example.org/a?b=1 here http://example.net"), ["https://example.org/a?b=1", "http://example.net"])
            compare(page.localPhoto({file:"a.jpg",path:"//share/a.jpg"}), "")
            compare(page.localPhoto({file:"a.jpg",path:"C:\\My #1\\a.jpg"}), "file:///C:/My%20%231/a.jpg")
            verify(bubble.visible && !bubble.pointing && !bubble.active)
            compare(findChild(bubble.contentItem,"line-0").text, "Are you <b>there</b>?")
            answer({one:[theirs]})
            compare(page.lines.length, 1)
            home.trayArea = Qt.rect(0, 0, 1920, 1080)
            home.trayIcon = Qt.rect(1700, 1044, 24, 24)
            answer({one:[theirs, Object.assign({}, theirs, {id:"A2", text:"We are waiting for you."})]})
            compare(page.lines.length, 2)
            // The tail is drawn once, one picture after the very first bubble. From then on it only moves.
            bubble.place()
            wait(60)
            // The taskbar can be on any side, also on a second screen left of the first one.
            const icons = [[0, 1700, 1044], [0, 1890, 1044], [0, 12, 787], [0, 1884, 787], [0, 1700, 12], [-1920, -1908, 787]]
            const activity = findChild(home, "activityNotice")
            home.notifyActivity("Screen sharing", "Studio disconnected.")
            icons.forEach(([left, x, y], number) => {
                home.trayArea = Qt.rect(left, 0, 1920, 1080)
                home.trayIcon = Qt.rect(x, y, 24, 24)
                bubble.place()
                const where = "icon at " + x + ", " + y
                compare(activity.tail, 0, where)
                compare(activity.x, bubble.x, where)
                compare(activity.y, bubble.upward ? bubble.y + bubble.height + 8 : bubble.y - activity.height - 8, where)
                verify(bubble.x >= left && bubble.x + bubble.width <= left + 1920 && bubble.y >= 0 && bubble.y + bubble.height <= 1080, where)
                compare(bubble.leftward ? bubble.x + bubble.tip : bubble.x + bubble.width - bubble.tip, x + 12, where)
                compare(bubble.upward ? bubble.y : bubble.y + bubble.height, bubble.upward ? y + 22 : y + 2, where)
                // Complete from the first picture on, or it would flicker with each message.
                const picture = grabImage(bubble.contentItem)
                compare(String(picture.pixel(145, bubble.upward ? 26 : 5)), "#ffffe1", where)
                compare(String(picture.pixel(bubble.leftward ? bubble.tip + 4 : bubble.width - bubble.tip - 4, bubble.upward ? 12 : bubble.height - 12)), "#ffffe1", where)
                picture.save("bubble" + number + ".png")
            })
            // Windows reserves the taskbar strip outside the usable rectangle, including on a left-hand monitor.
            for (const [area, icon] of [
                [Qt.rect(-1872, 0, 1872, 1080), Qt.rect(-1908, 140, 24, 24)],
                [Qt.rect(0, 0, 1864, 1080), Qt.rect(1880, 1002, 24, 24)],
                [Qt.rect(0, 48, 1920, 1032), Qt.rect(1600, 12, 24, 24)],
                [Qt.rect(0, 0, 1920, 1024), Qt.rect(1700, 1044, 24, 24)]]) {
                home.trayArea = area
                home.trayIcon = icon
                bubble.place()
                for (const notice of [bubble, activity]) {
                    verify(notice.x >= area.x + 4 && notice.x + notice.width <= area.x + area.width - 4)
                    verify(notice.y >= area.y + 4 && notice.y + notice.height <= area.y + area.height - 4)
                }
                verify(activity.y + activity.height <= bubble.y || activity.y >= bubble.y + bubble.height)
            }
            activity.dismissed()
            home.trayArea = Qt.rect(0, 0, 1920, 1080)
            home.trayIcon = Qt.rect(1700, 1044, 24, 24)
            bubble.place()
            asked()
            const reply = findChild(bubble.contentItem,"reply")
            reply.text = "Five minutes"
            keyClick(Qt.Key_Return)  // Goes to the window in front, and that isn't the bubble.
            compare(reply.text, "Five minutes")
            verify(page.answer(reply.text))
            compare(asked().map(a => JSON.parse(a)), [{to:"one", text:"Five minutes", seen:["A","A2"]}])
            const talk = [Object.assign({}, theirs, {seen:true}), Object.assign({}, theirs, {id:"A2", seen:true, text:"We are waiting for you."}), {id:"M", mine:true, time:1798018532816, state:"sent", text:"Five minutes"}]
            answer({one:talk})
            compare(findChild(bubble.contentItem,"line-2").text, "You: Five minutes")
            wait(80)
            grabImage(bubble.contentItem).save("bubble.png")
            // It says so if the answer doesn't get there.
            answer({one:talk.slice(0, 2).concat(Object.assign({}, talk[2], {state:"waiting"}))}, "delivery", {one:"stopped"})
            compare(findChild(bubble.contentItem,"line-2").text, "You: Five minutes\nBlocked by Studio")
            // Whoever else writes waits, so what is being written can't go to the wrong PC.
            const hello = Object.assign({}, theirs, {id:"T", text:"Hello"})
            answer({one:talk, two:[hello]}, "delivery", {})
            compare(page.speaker.id, "one")
            compare(reply.text, "Five minutes")
            // What someone has begun to write stays, and so does the bubble while nobody is there.
            page.leave.triggered()
            verify(bubble.visible && page.speaker.id === "one" && reply.text === "Five minutes")
            reply.clear()
            // Moving a test window between taskbar edges can leave the offscreen pointer over it.
            mouseMove(bubble.contentItem, -30, -30)
            tryCompare(bubble, "busy", false)
            const more = talk.concat(Object.assign({}, theirs, {id:"A5", text:"Still there?"}))
            answer({one:more, two:[hello]})
            home.idle = 20000
            page.leave.triggered()
            verify(bubble.visible && page.speaker.id === "one")
            // Unless everything is answered. Then the next one may come.
            answer({one:talk, two:[hello]})
            asked()
            page.leave.triggered()
            home.idle = 0
            compare(asked(), [])
            verify(bubble.visible && page.speaker.id === "two")
            compare(findChild(bubble.contentItem,"line-0").text, "Hello")
            // An answer counts as read only for what the bubble shows.
            const many = Array.from({length:6}, (x, i) => Object.assign({}, hello, {id:"T" + i, text:"Part " + i}))
            answer({one:talk, two:many})
            compare(page.lines.length, 4)
            page.answer("Yes")
            compare(asked().map(a => JSON.parse(a)), [{to:"two", text:"Yes", seen:["T2","T3","T4","T5"]}])
            // Clicking on it leads to the whole conversation, also if someone else wrote later. That one stays unread and is next.
            answer({one:talk.concat(Object.assign({}, theirs, {id:"A9", time:1798018542816, text:"Hurry"})), two:many})
            compare(page.entries[0].id, "one")
            page.openTalk()
            verify(home.ownPage === page)
            compare(page.peer, "two")
            verify(asked().every(a => JSON.parse(a).to === "two"))
            verify(bubble.visible && page.speaker.id === "one")
            // Closed for good: no timer of it may take the next message away.
            page.dismiss()
            verify(!bubble.visible && !page.leave.running && !page.talks.length)
            home.panel = ""
            // Nobody wants it in a game. It comes afterwards.
            home.undisturbed = true
            answer({one:[Object.assign({}, theirs, {seen:true}), Object.assign({}, theirs, {id:"A3", text:"Now?"})]})
            verify(!bubble.visible && page.lines.length === 1)
            home.undisturbed = false
            tryVerify(() => bubble.visible, 6000)
            // The PC gets locked while it is there.
            home.undisturbed = true
            page.leave.triggered()
            verify(!bubble.visible && page.lines.length === 1)
            home.undisturbed = false
            page.later.triggered()
            verify(bubble.visible)
            // Read on the page, it goes by itself.
            answer({one:[Object.assign({}, theirs, {seen:true})]})
            verify(!bubble.visible)
            answer({one:[theirs]})
            // Opening the page reads what is there.
            asked()
            tab.click()
            tryVerify(() => !!findChild(home,"write"))
            verify(!home.dialog && tab.active)
            compare(asked().map(a => JSON.parse(a)), [{to:"one", seen:["A"]}])
            answer({one:[Object.assign({}, theirs, {seen:true})]})
            compare(tab.count, 0)
            tryCompare(findChild(home,"message-0") || {}, "text", "Are you <b>there</b>?")
            compare(findChild(home,"message-0").textFormat, Text.PlainText)
            // What is written waits until the program has brought it over.
            const field = findChild(home,"write")
            const send = findChild(home, "send")
            const actions = []
            home.featureSession.connect((name, start, keep) => actions.push([name,start,keep]))
            verify(send.mic)
            grabImage(home).save("voice-ready.png")
            field.text = "  Yes  "
            verify(!send.mic)
            grabImage(home).save("voice-typing.png")
            findChild(home,"send").click()
            compare(asked().map(a => JSON.parse(a)), [{to:"one", text:"Yes"}])
            compare(field.text, "")
            send.click()
            compare(actions, [["Messenger","one",false]])
            verify(!send.enabled && !field.visible)
            for (let i = 0; i < 130; ++i)
                home.featureEvent("Messenger",JSON.stringify({ms:50*(i+1), peak:Math.round(29000*Math.pow(Math.sin(i*.11)*Math.cos(i*.53),2))}))
            tryCompare(findChild(home,"recordedTime"), "text", "0:06")
            verify(send.enabled && !send.mic)
            wait(100)
            grabImage(home).save("voice-recording.png")
            findChild(home,"sendFiles").click()
            compare(actions.pop(),["Messenger","",false])
            home.featureEvent("Messenger","")
            verify(send.mic && field.visible)
            compare(asked(), [])
            send.click()
            home.featureEvent("Messenger",'{"ms":1000,"peak":500}')
            send.click()
            compare(actions.pop(),["Messenger","",true])
            verify(!send.enabled)
            home.featureEvent("Messenger",'{"saved":true}')
            home.featureEvent("Messenger","")
            compare(asked(),["--show","--deliver"])
            send.click()
            page.choose("two")
            compare(actions.pop(),["Messenger","",false])
            home.featureEvent("Messenger","")
            page.choose("one")
            verify(send.mic && !page.recording)
            send.click()
            home.featureEvent("Messenger",'{"ms":900000,"peak":30}')
            verify(findChild(home,"voiceMeter").full)
            home.interruptFeatures()
            compare(actions.pop(),["Messenger","",false])
            home.featureEvent("Messenger","")
            verify(!page.recording)
            asked()
            const attach = findChild(home,"sendFiles")
            attach.click()
            verify(!attach.enabled && !!page.fileRequest)
            const request = asked()[0]
            home.featureDone("Messenger", "", "--show")
            verify(!attach.enabled)
            home.featureDone("Messenger", "", request)
            verify(attach.enabled)
            const mine = {id:"B", mine:true, time:1798018552816, state:"waiting", text:"Yes"}
            answer({one:[Object.assign({}, theirs, {seen:true}), mine]}, "wish")
            compare(asked(), ["--deliver"])
            const pc = home.computers[0]
            compare(page.stateOf(mine, pc), "Sending…")
            const sentBubble = () => findChild(home,"messageBubble-1")
            tryVerify(() => !!sentBubble()?.visible)
            fuzzyCompare(sentBubble().x + sentBubble().width, sentBubble().parent.width, 1)
            answer({one:[Object.assign({}, theirs, {seen:true}), mine]}, "delivery", {one:"stopped"})
            compare(asked(), [])
            compare(page.stateOf(mine, pc), "Blocked by Studio")
            tryVerify(() => !!findChild(home,"takeBack-1")?.visible)
            findChild(home,"takeBack-1").click()
            compare(asked().map(a => JSON.parse(a)), [{to:"one", remove:"B"}])
            // Files from this PC and from another one in the network, and more than fit at once.
            page.sendFiles(["file:///C:/My%20files/50%25.txt", "file://nas/share/b.txt"])
            compare(asked().map(a => JSON.parse(a)), [{to:"one", files:["C:/My files/50%.txt", "//nas/share/b.txt"]}])
            page.sendFiles(Array.from({length:300}, (x, i) => "file:///C:/" + "long".repeat(20) + i))
            const several = asked().map(a => JSON.parse(a).files.length)
            verify(several.length > 2 && several.reduce((a, b) => a + b) === 300)
            const file = {id:"C", mine:false, time:1798018582816, state:"received", seen:true, file:"Holiday (2).zip", path:"C:/x"}
            const sending = Object.assign({}, mine, {file:"Holiday.zip", transferred:420, total:1000})
            answer({one:[Object.assign({}, theirs, {seen:true,text:"Can you send me the photos?"}),sending]}, "delivery", {})
            tryVerify(() => !!findChild(home,"transfer-1")?.visible)
            fuzzyCompare(sentBubble().x + sentBubble().width, sentBubble().parent.width, 1)
            compare(page.stateOf(sending, pc), "Sending · 42%")
            verify(page.stateOf(Object.assign({}, sending, {total:0}), pc).includes("420"))
            wait(100)
            grabImage(home).save("explorer-progress.png")
            const long = {id:"D", mine:true, time:1798018592816, state:"sent", text:"Great, I am opening it now. Tell your brother to finally connect, too, so that we can start the game before it is midnight again."}
            answer({one:[Object.assign({}, theirs, {seen:true}), Object.assign({}, mine, {state:"sent"}), file, long], two:[Object.assign({}, mine, {id:"E"}), Object.assign({}, theirs, {id:"F", text:"Later"})]}, "delivery", {})
            tryCompare(page, "news", 1)
            compare(asked(), [])  // The other one is off.
            tryVerify(() => !!findChild(home,"message-3"))
            wait(120)
            grabImage(home).save("messenger.png")
            // Each PC unfolds below "Messages", whoever wrote something new on top.
            compare(page.entries.map(entry => entry.id), ["two","one"])
            compare(findChild(home,"entry-two").about.count, 1)
            verify(findChild(home,"entry-one").chosen && tab.count === 0)
            // Also in a small window it is readable who wrote.
            const size = home.width
            home.width = 1000
            wait(120)
            grabImage(home).save("messenger-small.png")
            const compactName = findChild(findChild(home,"entry-two"),"name")
            verify(home.compact && compactName.truncated && compactName.elide === Text.ElideRight)
            compare(compactName.text, "Living Room")
            home.width = size
            const photo = Object.assign({}, file, {file:"Dawn.png", path:decodeURIComponent(Qt.resolvedUrl("../../client/ui/art/dawn.png").toString().slice(8))})
            answer({one:[photo, Object.assign({}, theirs, {seen:true, text:"Here’s the new wallpaper."}),
                         Object.assign({}, mine, {state:"sent", text:"Thanks! https://example.org/gallery"}),
                         Object.assign({}, file, {id:"P", file:"Album.pdf", time:file.time + 86400000})]})
            tryVerify(() => findChild(home,"filename-0")?.y > 100)
            const firstLine = findChild(home,"message-0").parent.parent
            verify(firstLine.startsDay && firstLine.grouped)
            verify(findChild(home,"message-3").parent.parent.startsDay)
            let picture = findChild(home, "photo-0")
            waitForRendering(picture)
            grabImage(home).save("messenger-media.png")
            const portrait = Object.assign({}, photo, {file:"IMG-20261225-Christmas-with-the-family-WA0011.png"})
            answer({one:[portrait, Object.assign({}, file, {id:"P", file:"Album.pdf"})]})
            tryVerify(() => findChild(home, "filename-0")?.text === portrait.file)
            picture = findChild(home, "photo-0")
            // Use a portrait region of the same fixture for the narrow preview.
            picture.sourceClipRect = Qt.rect(498, 0, 360, 640)
            tryVerify(() => picture.height > picture.width && picture.height > 200)
            verify(Math.abs(picture.width - picture.paintedWidth) < 1)
            verify(Math.abs(picture.height - picture.paintedHeight) < 1)
            const caption = findChild(home,"filename-0")
            verify(caption.truncated && caption.elide === Text.ElideMiddle && !caption.font.underline)
            const folder = findChild(home, "openFolder-0")
            verify(folder.visible && folder.x >= caption.x + caption.width)
            wait(100)
            grabImage(home).save("messenger-portrait.png")
            folder.click()
            compare(asked().map(a => JSON.parse(a)), [{to:"one", reveal:portrait.id}])
            picture.sourceClipRect = Qt.rect(0,0,0,0)
            tryVerify(() => picture.width > picture.height && picture.height > 0)
            mouseClick(findChild(home,"photo-0"))
            const preview = findChild(home,"photoPreview")
            tryCompare(preview, "opened", true)
            // Offscreen Qt can leave the reply balloon as the keyboard window after the photo click.
            home.Window.window.requestActivate()
            tryCompare(preview, "activeFocus", true)
            keyClick(Qt.Key_Escape)
            tryCompare(preview, "visible", false)
            const tiles = [[0,0,1,.25],[0,.25,.28,.64],[.28,.25,.72,.32],[.28,.57,.32,.32],[.60,.57,.40,.32]]
            const pictures = ["dawn","night","sunset","dawn","night"].map((name,i) =>
                Object.assign({}, photo, {id:"photo"+i, path:photo.path.replace("dawn.png",name+".png"),
                    batch:"trip", tiles:i === 0 ? tiles : undefined}))
            const voice = Object.assign({}, file, {id:"voice", mine:true, read:true, state:"sent", file:"Voice note.wav", path:"C:/Voice note.wav"})
            answer({one:pictures.concat([voice])})
            tryVerify(() => findChild(home,"tile-0-4")?.visible && findChild(home,"waveform-1")?.visible)
            compare(findChild(home,"filename-0").text, "5 photos")
            tryVerify(() => page.waveQueue.length === 1)
            compare(asked().map(a => JSON.parse(a)), [{to:"one", wave:"voice"}])
            home.featureDone("Messenger", JSON.stringify({to:"one", wave:"voice", audio:{
                duration:13527, peaks:Array.from({length:96}, (_,i) => (i*37)%101)}}))
            const speed = findChild(home,"voiceSpeed-1")
            for (const rate of [1.5, 2, 1]) {
                speed.click()
                compare(page.voiceRate, rate)
                compare(speed.text, rate + "×")
            }
            const slider = findChild(home,"waveform-1")
            tryCompare(slider, "to", 13527)
            mouseClick(slider, slider.width/2, slider.height/2)
            tryCompare(findChild(home,"audioTime-1"),"text","0:06")
            verify(!page.playing)
            wait(150)
            grabImage(home).save("messenger-album.png")
            findChild(home,"tile-0-4").click()
            tryCompare(preview,"opened",true)
            compare(preview.current,4)
            findChild(home,"nextPhoto").click()
            compare(preview.current,0)
            preview.close()
            tryCompare(preview,"visible",false)
            const pdfs = ["Travel itinerary.pdf","Boarding passes.PDF"].map((name,i) =>
                Object.assign({}, file, {id:"P"+i, file:name, bytes:i ? 486000 : 2270000, time:file.time + i*1000}))
            answer({one:pdfs})
            tryVerify(() => findChild(home,"document-0")?.visible && findChild(home,"document-1")?.visible)
            verify(findChild(home,"document-0").parent.parent.grouped)
            verify(findChild(home,"fileSize-0").text.includes("MB"))
            verify(findChild(home,"fileSize-1").text.toLowerCase().includes("kb"))
            verify(findChild(home,"filename-0").x > findChild(home,"document-0").x + 44)
            verify(!findChild(home,"document-1").parent.parent.grouped)
            wait(100)
            grabImage(home).save("messenger-pdfs.png")
            findChild(home,"openFolder-1").click()
            compare(asked().map(a => JSON.parse(a)), [{to:"one",reveal:"P1"}])
            const folderFile = Object.assign({}, file, {id:"F", file:"Holiday photos", folder:true})
            const archive = Object.assign({}, file, {id:"Z", file:"Project materials.zip", bytes:24120000})
            const unusual = Object.assign({}, file, {id:"U", file:"Scene.workspace", bytes:12000})
            answer({one:[folderFile, archive, unusual].concat(pdfs)})
            tryVerify(() => findChild(home,"fileSize-0")?.text === "Folder")
            verify(findChild(home,"document-1").parent.parent.archive)
            compare(findChild(home,"document-2").parent.parent.fileType, "FILE")
            compare(page.localPhoto({file:"Folder.jpg",path:"C:/Folder.jpg",folder:true}), "")
            wait(100)
            grabImage(home).save("messenger-files.png")
            const url = "https://youtu.be/demo_ab-123?si=abcdefghijklmnopqrstuvwxyz1234567890&t=73"
            compare(page.videoId(url), "demo_ab-123")
            compare(page.videoId("https://www.youtube.com/watch?list=x&v=demo_ab-123&t=73"), "demo_ab-123")
            compare(page.videoId("https://youtube.com.example.org/watch?v=demo_ab-123"), "")
            compare(page.videoId("https://youtu.be/demo_ab-123x"), "")
            page.videos = {"v-demo_ab-123":{title:"A quiet evening in the mountains", author:"Studio Stories",
                           image:Qt.resolvedUrl("../../client/ui/art/dawn.png").toString()}}
            answer({one:[Object.assign({}, theirs, {seen:true, text:url}),
                         Object.assign({}, mine, {state:"sent", read:true, text:"That view!"}),
                         Object.assign({}, mine, {id:"C", state:"sent", text:"Is that from the trip?"}),
                         Object.assign({}, mine, {id:"D", text:"Send me the photos too."})]})
            tryVerify(() => findChild(home, "thumbnail-0")?.status === Image.Ready)
            compare(findChild(home,"link-0").modelData, url)
            const address = findChild(home,"message-0")
            tryCompare(address, "truncated", true)
            compare(address.width, findChild(home,"link-0").width)
            compare(address.parent.width, address.width + 28)
            compare(address.singleLink, url)
            compare(address.linkAt(8, address.height / 2), "0")
            if (Qt.platform.pluginName === "offscreen") {
                mouseClick(address, 8, address.height / 2, Qt.RightButton)
                const copyLink = findChild(home, "copyLink")
                tryCompare(copyLink, "visible", true)
                mouseClick(copyLink, copyLink.width / 2, copyLink.height / 2)
                tryCompare(copyLink, "visible", false)
                pasted.paste()
                compare(pasted.text, url)
            }
            verify(!findChild(home,"receipt-0").visible)
            verify(findChild(home,"receipt-1").read)
            verify(findChild(home,"receipt-2").delivered && !findChild(home,"receipt-2").read)
            verify(!findChild(home,"receipt-3").delivered)
            verify(!findChild(home,"receipt-1").visible && !findChild(home,"receipt-2").visible)
            verify(findChild(home,"receipt-3").visible)
            const batch = page.messagesOf("one").slice()
            batch[3] = Object.assign({}, batch[3], {state:"blocked"})
            answer({one:batch})
            tryVerify(() => !findChild(home,"receipt-3").visible && findChild(home,"takeBack-3").visible)
            batch[3] = Object.assign({}, batch[3], {state:"sent", read:true})
            answer({one:batch})
            tryVerify(() => findChild(home,"receipt-3").read)
            verify(!findChild(home,"receipt-1").parent.visible && !findChild(home,"receipt-2").parent.visible)
            wait(120)
            grabImage(home).save("messenger-youtube.png")
            const story = "https://example.org/mountains"
            const plain = "https://example.org/empty"
            const pages = [Object.assign({}, theirs, {text:"Take a look " + story, seen:true}),
                           Object.assign({}, mine, {text:plain, state:"sent"})]
            asked()
            answer({one:pages})
            tryVerify(() => findChild(home, "link-0")?.manual)
            compare(asked(), [])
            compare(page.linkedText("<img src=x> " + story, [story]), '&lt;img src=x&gt; <a href="0">' + story + '</a>')
            wait(120)
            grabImage(home).save("messenger-preview-off.png")
            findChild(home, "link-0").click()
            const lookup = JSON.parse(asked()[0])
            compare(lookup.web, theirs.id)
            compare(lookup.start, 12)
            compare(lookup.length, story.length)
            home.featureDone("Messenger", JSON.stringify({ticket:lookup.ticket, card:{
                title:"A walk through the mountains", description:"A quiet trail along the lake at sunrise.",
                image:Qt.resolvedUrl("../../client/ui/art/dawn.png").toString()}}))
            tryVerify(() => findChild(home, "thumbnail-0")?.status === Image.Ready)
            home.choices = Object.assign({}, home.choices, {autoWebPreviews:true})
            verify(!findChild(home, "message-0").compact)
            tryVerify(() => page.pages[plain] === false)
            const automatic = JSON.parse(asked()[0])
            compare(automatic.web, mine.id)
            home.featureDone("Messenger", JSON.stringify({ticket:automatic.ticket, card:null}))
            tryVerify(() => !findChild(home,"link-1").visible)
            verify(findChild(home,"message-1").text.includes(plain))
            verify(!findChild(home, "message-1").compact)
            wait(150)
            grabImage(home).save("messenger-new-links.png")
            home.choices = Object.assign({}, home.choices, {autoWebPreviews:false})
            compare(page.mediaSource({file:"a.mp4",path:"//remote/share/a.mp4"}), "")
            compare(page.mediaSource({file:"a.mp4",path:"C:/a.mp4.exe"}), "")
            compare(page.mediaSource({file:"a.mp4",path:"C:/a.mp4",folder:true}), "")
            compare(page.mediaSource({file:"a.mp4",path:"C:/My #1/a.mp4"}), "file:///C:/My%20%231/a.mp4")
            const video = Object.assign({}, file, {id:"V", file:"Day.mp4",path:"C:/Day.mp4"})
            answer({one:[video], two:[mine, theirs]})
            const poster = findChild(home, "poster-0")
            verify(poster.visible)
            poster.click()
            compare(asked().map(a => JSON.parse(a)), [{to:"one",poster:"V"}])
            home.featureDone("Messenger", JSON.stringify({to:"one",poster:"V",image:""}))
            compare(poster.text,"Preview unavailable")
            field.text = "Only for Studio"
            findChild(home,"entry-two").click()
            compare(field.text, "")
            verify(!page.poster)
            compare(asked().map(a => JSON.parse(a)), [{to:"two", seen:["A"]}])
            // A PC that comes back gets what waited.
            home.computers = [{id:"one", name:"Studio", online:true}, {id:"two", name:"Living Room", online:true}]
            tryVerify(() => Array.from({length:requested.count}, (x, i) => requested.signalArguments[i][1]).includes("--deliver"), 11000)
            asked()
            answer({}, "delivery", {})
            // A phone comes for its messages by itself.
            home.computers = home.computers.concat({id:"pocket", name:"Pocket", online:false, phone:true})
            answer({pocket:[Object.assign({}, mine, {id:"G"})]}, "wish")
            compare(asked(), [])
            tryVerify(() => !!findChild(home,"entry-pocket"))
            findChild(home,"entry-pocket").click()
            const state = () => page.stateOf(page.messagesOf("pocket")[0], home.computers[2])
            compare(state(), "Waiting for ChubbyLight to open on Pocket")
            home.channels = {permissions:{"Messenger":{peers:[], refused:["pocket"], stopped:false}}}
            compare(state(), "Blocked here for Pocket")
            home.channels = {permissions:{"Messenger":{peers:[], refused:[], stopped:false}}}
            wait(120)
            grabImage(home).save("messenger-phone.png")
            home.openHost()
            compare(findChild(home, "messages").currentText, "Messages and files")
        }
        SignalSpy { id: receiveChoice; target: screen.item; signalName: "featureReceive" }
        function test_receiveChoices() {
            const home = screen.item
            home.animationsEnabled = false
            home.localName = "Desk"
            home.serviceReady = true
            home.computers = [{id:"one", name:"Studio", online:true}, {id:"two", name:"Living Room", online:false}]
            home.openHost()
            home.addFeature("Messenger", read("../../features/messenger/Messenger.qml"))
            const page = home.featurePage("Messenger")
            const all = findChild(home, "messages")
            const devices = findChild(home, "messages-devices")
            const scroll = findChild(home, "preferences")
            const apply = (limits, refused = [], stopped = false) => home.channels = {permissions:{Messenger:{limits,refused,stopped}}}
            apply({}, ["two"])
            devices.click()
            tryVerify(() => !!findChild(home,"receive-one")?.visible)
            const first = findChild(home,"receive-one")
            compare(first.currentText, "Use default")
            compare(findChild(home,"receive-two").currentText, "Block")
            compare(all.currentText, "Messages and files")
            receiveChoice.clear()
            first.activated(1)
            compare(Array.from(receiveChoice.signalArguments[0]), ["one","Messenger",1])
            compare(first.currentIndex, 3)
            apply({one:1}, ["two"])
            compare(first.currentText, "Messages only")
            compare(page.receiveMode("two"), 0)
            waitForPolish(home.Window.window)
            scroll.contentY = all.mapToItem(scroll.contentItem, 0, 0).y - 88
            mouseClick(all)
            tryCompare(all.popup, "opened", true)
            wait(200)
            grabImage(home).save("messenger-receive.png")
            mouseClick(all.popup.contentItem.itemAtIndex(2))
            compare(Array.from(receiveChoice.signalArguments[1]), ["","Messenger",2])
            apply({"":2,one:1})
            compare(all.currentText, "Files only")
            compare(page.receiveMode("one"), 0)
            compare(devices.summary, "1 of 2 allowed")
            compare(page.receiveMode("two"), 2)
            compare(page.stateOf({state:"blocked"}, home.computers[0]), "Blocked by Studio")
            mouseClick(first)
            tryCompare(first.popup, "opened", true)
            home.computers = home.computers.slice().reverse()
            tryCompare(first.popup, "visible", false)
            compare(receiveChoice.count, 2)
            all.activated(0)
            compare(Array.from(receiveChoice.signalArguments[2]), ["","Messenger",0])
            apply({}, [], true)
            compare(all.currentText, "Off")
            verify(!devices.visible && !page.receiveMode("one"))
        }
        // One PC gets another version, and the others follow when that disturbs nobody.
        function test_updates() {
            const home = screen.item
            home.animationsEnabled = false
            home.localName = "Desk"
            home.serviceReady = true
            const version = (list, day) => ({list:list.repeat(8), features:255, built:1798000000 + day * 86400})
            const old = version("7F1A29E3", -2), next = version("4B7AC913", 0)
            const pc = (id, name, online, version) => ({id, name, online, version})
            const wish = (id, due, version) => Object.assign({}, version, {id, due})
            const hive = {self:"me", canManage:true, conflict:false, password:false, mode:"open", join:"instant", admins:[], choices:[], revision:"1"}
            requested.clear(); wished.clear()
            home.computers = [pc("one", "Studio", true, old), pc("two", "Living Room", false, null)]
            home.hive = hive
            home.version = next
            home.addFeature("Hive updates", read("../../features/updates/Updates.qml"))
            const page = home.featurePage("Hive updates")
            compare(requested.signalArguments[0][1], "--show")
            home.featureDone("Hive updates", JSON.stringify({previous:old}))
            home.panel = "hive"
            const show = findChild(home,"viewVersions")
            const dialog = findChild(findChild(home,"versionPanel"),"updateDialog")
            show.click()
            tryVerify(() => dialog.opened)
            const others = findChild(dialog.contentItem,"updateOthers"), back = findChild(dialog.contentItem,"updateBack")
            verify(others.visible && back.visible && others.enabled)
            verify(page.detail.includes("on Studio"))  // Nobody knows about the one that was off all the time.
            const table = findChild(dialog.contentItem,"versionList")
            const status = id => findChild(table, "versionStatus-" + id)?.text
            home.computers = home.computers.concat([pc("three","Office",true,next),{id:"phone", name:"Phone", phone:true}])
            tryCompare(table, "count", 4)
            tryVerify(() => status("one") === "Older" && status("two") === "Unknown" && status("three") === "Matches")
            wait(120)
            grabImage(home).save("updates.png")
            // The wish needs a confirmation, and in a protected Hive the password.
            others.click()
            const confirm = findChild(dialog.contentItem,"confirmUpdate")
            verify(dialog.opened && confirm.enabled)
            wait(60)
            grabImage(home).save("updates-ask.png")
            confirm.click()
            compare(wished.count, 1)
            compare(JSON.parse(JSON.stringify(wished.signalArguments[0][0])), {op:"update", revision:"1", password:"", version:next})
            home.hive = Object.assign({}, hive, {password:true, mode:"protected"})
            show.click()
            tryVerify(() => dialog.opened)
            back.click()
            wait(80)
            grabImage(home).save("updates-restore.png")
            const password = findChild(dialog.contentItem,"updatePassword")
            verify(password.visible && !confirm.enabled)
            password.text = "secret"
            confirm.click()
            compare(wished.signalArguments[1][0].password, "secret")
            compare(wished.signalArguments[1][0].version.list, old.list)
            compare(password.text, "")
            // A peer may already run a newer build. Changing the Hive invalidates a pending confirmation.
            home.computers = [pc("one", "Studio", true, version("4CACD873", 3)),
                              pc("two", "Living Room", false, Object.assign({}, next, {features:7}))]
            show.click()
            tryVerify(() => dialog.opened && status("one") === "Newer" && status("two") === "Matches")
            verify(!others.primary)
            others.click()
            verify(findChild(dialog.contentItem,"versionWarning").visible)
            password.text = "private"
            home.hive = Object.assign({}, home.hive, {revision:"2"})
            verify(!confirm.enabled)
            findChild(dialog.contentItem,"backToVersions").click()
            compare(password.text, "")
            compare(wished.count, 2)
            home.hive = Object.assign({}, hive, {canManage:false})
            verify(!back.enabled && !others.enabled)
            home.computers = Array.from({length:20}, (_, i) => pc("node" + i, "PC " + i, true, next))
            tryCompare(table, "count", 21)
            verify(table.height < table.contentHeight && dialog.height < home.height)
            table.positionViewAtEnd()
            tryVerify(() => status("node19") === "Matches")
            findChild(dialog.contentItem,"closeVersions").click()
            tryVerify(() => !dialog.visible)
            // Asked. The others are on their way, and the one that has it needs nothing more.
            home.hive = Object.assign({}, hive, {update:wish("1", false, next)})
            home.computers = [pc("one", "Studio", true, next), pc("two", "Living Room", false, old)]
            show.click()
            tryVerify(() => dialog.opened)
            verify(page.asked && page.detail.includes("Waiting for Living Room"))
            home.computers = [pc("one", "Studio", true, next), pc("two", "Living Room", false, next)]
            verify(!others.visible && page.detail.includes("All PCs match"))
            home.computers = [pc("one", "Studio", true, next), pc("two", "Living Room", false, null)]
            verify(!others.visible && page.detail.includes("Version unknown: Living Room"))
            home.featureDone("Hive updates", JSON.stringify({previous:next}))
            verify(!back.visible)  // The same version installed twice is nothing to go back to.
            home.featureDone("Hive updates", JSON.stringify({previous:old}))
            // Now this PC is the one that follows, but not while someone streams.
            requested.clear()
            home.viewers = 1
            home.version = old
            home.computers = [pc("one", "Studio", true, next), pc("two", "Living Room", true, old)]
            home.hive = Object.assign({}, hive, {update:wish("2", true, next)})
            page.soon.triggered()
            home.viewers = 0
            home.channels = {working:[{feature:"AI agents", peer:"two", tasks:["Build"]}]}
            page.soon.triggered()
            compare(requested.count, 0)
            home.channels = {working:[{feature:"AI agents", peer:"two", tasks:[]}]}
            page.soon.triggered()
            compare(requested.count, 1)
            const order = JSON.parse(requested.signalArguments[0][1])
            compare(order, {fetch:{list:next.list, features:next.features, built:next.built}, from:[{id:"one", features:255}], files:[], launcher:home.launcherVisible ? "window" : "tray"})
            page.soon.triggered()
            compare(requested.count, 1)  // Once at a time.
            // Nobody who has it is reachable any more. It goes on by itself when one is back.
            home.featureDone("Hive updates", JSON.stringify({failed:"unreachable"}))
            verify(!page.working && page.soon.running && page.soon.interval === 60000)
            wait(50)
            compare(requested.count, 1)  // Not again at once.
            home.computers = [pc("one", "Studio", false, next), pc("two", "Living Room", true, old)]
            page.soon.triggered()
            compare(requested.count, 1)
            // This PC has that one itself, so it needs nobody.
            home.featureDone("Hive updates", JSON.stringify({previous:next}))
            page.soon.triggered()
            compare(requested.count, 2)
            // It can't be installed here. Only a new wish makes sense of trying again.
            home.featureDone("Hive updates", JSON.stringify({failed:"invalid"}))
            verify(page.hopeless && page.detail.includes("can’t be installed"))
            page.soon.triggered()
            compare(requested.count, 2)
            home.hive = Object.assign({}, hive, {update:wish("3", true, next)})
            page.soon.triggered()
            compare(requested.count, 3)
            home.featureDone("Hive updates", "")
            // This PC has a feature that none of the others has. After a while it looks elsewhere, and says what it couldn't get.
            const brought = createTemporaryQmlObject('import QtTest; SignalSpy { signalName: "componentsRequested" }', home)
            brought.target = home
            home.catalog = [{name:"AI agents", bit:1}, {name:"Messenger", bit:64}]
            home.featureDone("Hive updates", JSON.stringify({previous:old}))
            home.computers = [pc("one", "Studio", true, Object.assign({}, next, {features:254}))]
            home.hive = Object.assign({}, hive, {update:wish("4", true, next)})
            page.soon.triggered()
            compare(brought.count, 0)
            page.alone -= 61000
            page.soon.triggered()
            page.soon.triggered()
            compare(Array.from(brought.signalArguments[0]), [next.list, 1, false])
            compare(brought.count, 1)
            home.components = {list:next.list, features:1, missing:1, offline:true}
            const file = findChild(home,"updateFile")
            verify(file.visible && page.detail.includes("no internet") && page.detail.includes("AI agents"))
            grabImage(home).save("updates-missing.png")
            file.click()
            compare(Array.from(brought.signalArguments[1]), [next.list, 1, true])
            compare(requested.count, 3)
            home.components = {list:next.list, features:1, file:"C:/parts/ChubbyLight.exe", chosen:true}
            tryCompare(requested, "count", 4)
            compare(JSON.parse(requested.signalArguments[3][1]).files, ["C:/parts/ChubbyLight.exe"])
            verify(!file.visible)
            home.featureDone("Hive updates", JSON.stringify({failed:"unreachable"}))
            compare(home.components, {})
            // A PC can say that it has everything and still not give it.
            home.computers = [pc("one", "Studio", true, next)]
            page.soon.triggered()
            compare(requested.count, 5)
            home.featureDone("Hive updates", JSON.stringify({failed:"unreachable", missing:64}))
            page.alone = page.searched = 1
            page.soon.triggered()
            compare(Array.from(brought.signalArguments[2]), [next.list, 64, false])
            home.components = {list:next.list, features:64, missing:64}
            verify(page.detail.includes("can’t be downloaded. Missing: Messenger."))
            page.soon.triggered()
            compare(requested.count, 6)  // Asked again, it may have recovered.
            home.featureDone("Hive updates", "")
            // The user here can say no.
            home.channels = {permissions:{"Hive updates":{peers:[], refused:[], stopped:true}}}
            verify(!page.due)
            page.follow()
            compare(requested.count, 6)
            verify(!back.visible)
        }
        // The page says where a voice arrives here, and helps if there is no such microphone yet.
        function test_microphone() {
            const home = screen.item
            home.serviceReady = true
            home.computers = [{id:"one", name:"Studio", online:true}]
            home.openHost()
            requested.clear()
            home.addFeature("Microphone", read("../../features/microphone/Microphone.qml"))
            const first = findChild(home,"microphone-one"), all = findChild(home,"microphone"), setUp = findChild(home,"setUpMicrophone")
            findChild(home, "microphone-devices").click()
            tryVerify(() => first.visible && first.on && all.on)
            compare(Array.from(requested.signalArguments[0]), ["Microphone","--check"])
            verify(!setUp.visible)
            home.featureDone("Microphone", '{"steam":true}')
            tryVerify(() => setUp.visible)
            setUp.click()
            compare(Array.from(requested.signalArguments[1]), ["Microphone","--install"])
            home.featureDone("Microphone", '{"microphone":"Microphone (Steam Streaming Microphone)","mismatch":true}')
            tryCompare(setUp, "text", "Match formats")
            verify(setUp.visible)
            setUp.click()
            compare(Array.from(requested.signalArguments[2]), ["Microphone","--install"])
            home.featureDone("Microphone", '{"microphone":"Microphone (Steam Streaming Microphone)"}')
            tryVerify(() => !setUp.visible)
            const devices = {sources:[{key:"usb",name:"USB"}], destinations:[{key:"steam",name:"Steam"}]}
            home.featureDone("Microphone", JSON.stringify(devices))
            const hostMic = findChild(home, "voiceDestination")
            tryVerify(() => hostMic.visible && hostMic.enabled)
            hostMic.activated(1)
            compare(Array.from(requested.signalArguments[3]), ["Microphone","--destination=steam"])
            home.featureDone("Microphone", JSON.stringify(Object.assign({},devices,{destination:"steam"})))
            compare(hostMic.currentIndex, 1)
            const mic = findChild(home, "streamInput")
            compare(mic.model[2], "USB")
            mic.activated(1)
            compare(Array.from(requested.signalArguments[4]), ["Microphone","--source=off"])
            home.featureDone("Microphone", JSON.stringify(Object.assign({},devices,{source:"missing"})))
            compare(mic.currentIndex, -1)
            home.featureDone("Microphone", "")
            verify(!setUp.visible)
            allowed.clear()
            first.click()
            compare(Array.from(allowed.signalArguments[0]), ["one","Microphone",false])
            home.channels = {permissions:{"Microphone":{peers:[], refused:[], stopped:true}}}
            verify(!all.on && !first.visible)
        }
        // Whether this PC shows who is watching is up to the person in front of it.
        function test_control() {
            const home = screen.item
            home.serviceReady = true
            home.settingsSection = 2
            home.panel = "settings"
            home.addFeature("Shared control", read("../../features/control/Control.qml"))
            const shown = findChild(home,"control")
            tryVerify(() => shown.visible && shown.on)
            stopped.clear()
            shown.click()
            compare(Array.from(stopped.signalArguments[0]), ["Shared control",true])
            home.channels = {permissions:{"Shared control":{peers:[], refused:[], stopped:true}}}
            verify(!shown.on && !home.stoppable.length)
        }
        SignalSpy { id: requested; target: screen.item; signalName: "featureRequested" }
        SignalSpy { id: allowed; target: screen.item; signalName: "featureAllowed" }
        SignalSpy { id: wished; target: screen.item; signalName: "hiveRequested" }
        SignalSpy { id: stopped; target: screen.item; signalName: "featureStopped" }
        // Who may work here is the choice of the person at this PC, and stopping is always one click away.
        function test_deviceAccess() {
            const home = screen.item
            home.animationsEnabled = false
            home.localName = "Desk"
            home.serviceReady = true
            home.computers = ["Studio", "Living Room", "Galaxy S25", "Office", "Mac mini", "Laptop"].map(
                (name, i) => ({id:"pc" + i, name, phone:i === 2, online:i < 3}))
            home.openHost()
            home.addFeature("AI agents", read("../../features/agents/Agents.qml"))
            const setAccess = peers => home.channels = {
                permissions:{"AI agents":{peers, stopped:false}}, working:[], entries:[]
            }
            const page = findChild(home,"preferences")
            const access = findChild(home,"agents-devices")
            const first = findChild(home,"agents-pc0")
            setAccess(["pc0","pc3"])
            tryVerify(() => access.visible && !first.visible)
            compare(access.summary, "2 of 6 allowed")
            waitForPolish(home.Window.window)
            page.contentY = access.mapToItem(page.contentItem, 0, 0).y - 175
            wait(140)
            grabImage(home).save("access-closed.png")
            mouseClick(access)
            tryVerify(() => first.visible)
            wait(180)
            grabImage(home).save("access-open.png")
            allowed.clear()
            mouseClick(first,first.width - 14,first.height / 2)
            compare(Array.from(allowed.signalArguments[0]), ["pc0","AI agents",false])
            compare(access.summary, "2 of 6 allowed")
            verify(first.on)
            setAccess(["pc3"])
            compare(access.summary, "1 of 6 allowed")
            verify(!first.on)
            mouseClick(access)
            tryVerify(() => !first.visible)
            home.computers = []
            verify(!access.visible)
        }
        function test_agents() {
            const home = screen.item
            home.localName = "Desk"
            home.serviceReady = true
            home.computers = [{id:"one", name:"Studio", online:true}, {id:"two", name:"TV", online:false}]
            home.openHost()
            verify(!home.stoppable.length && !home.featureState && !findChild(home,"stopAgents"))
            requested.clear()
            home.addFeature("AI agents", read("../../features/agents/Agents.qml"))
            compare(Array.from(requested.signalArguments[0]), ["AI agents","--register"])
            home.featureDone("AI agents", "Connected")
            verify(home.savedChoices.agentSetupDone)
            tryVerify(() => findChild(home,"defaultRule").visible)
            const stop = findChild(home,"stopAgents"), first = findChild(home,"agents-one")
            findChild(home,"agents-devices").click()
            verify(stop && !stop.visible && first && !first.on && !home.stoppable.length)
            allowed.clear()
            // A status update can move a different PC under a held key.
            const original = home.computers
            first.forceActiveFocus()
            keyPress(Qt.Key_Space)
            verify(first.pressed)
            home.computers = [original[1],original[0]]
            keyRelease(Qt.Key_Space)
            compare(allowed.count, 0, "permission must stay with the selected device")
            home.computers = original
            first.click()
            compare(Array.from(allowed.signalArguments[0]), ["one","AI agents",true])
            const channels = {permissions:{"AI agents":{peers:["one"], stopped:false}}, working:[],
                              entries:[{time:1, feature:"AI agents", peer:"one", name:"Studio", text:"<b>Claude</b> ran: dir"},
                                       {time:2, feature:"Another", peer:"one", name:"Studio", text:"something"}]}
            keyPress(Qt.Key_Space)
            verify(first.pressed)
            home.channels = channels
            keyRelease(Qt.Key_Space)
            compare(allowed.count, 1, "a permission change during a press must not reverse the requested action")
            tryVerify(() => first.on && stop.visible)
            verify(!findChild(home,"agents-two").on && stop.text === "Stop agents")
            compare(home.stoppable, [{feature:"AI agents", title:"Stop AI agents"}])
            compare(home.features[0].entries.length, 1)
            const work = {feature:"AI agents", peer:"one", action:"run", summary:"Testing Doorlight", tasks:["npm\n  test"]}
            home.channels = Object.assign({}, channels, {working:[work]})
            compare(home.featureState, "Testing Doorlight")
            compare(findChild(home,"localState").text, "Testing Doorlight")
            compare(first.parent.parent.detail, "Testing Doorlight")
            compare(home.arrivalText(work), "Agent on Studio · Testing Doorlight")
            compare(home.arrivalText({feature:"AI agents", peer:"one"}), "")
            for (const summary of ["", "C:/private", "cmd\nrun", "<b>hi</b>", "x".repeat(73)])
                compare(home.arrivalText(Object.assign({}, work, {summary})), "Agent on Studio · Running a command")
            compare(home.arrivalText(Object.assign({}, work, {action:"receive", summary:""})), "Agent on Studio · Receiving files")
            compare(home.arrivalText({feature:"Unknown", peer:"one"}), "")
            const page = findChild(home,"preferences")
            page.contentY = Math.min(420, page.contentHeight - page.height)
            wait(300)
            grabImage(home).save("agents-page.png")
            const more = findChild(home, "moreActivity")
            verify(!more.visible)
            const entries = Array.from({length:16}, (_, i) => Object.assign({}, channels.entries[0], {text:"Ran:\n  command " + i}))
            Object.assign(entries[15], {action:"run", summary:"Checking monitor settings", text:"Codex ran: Get-DisplayResolution\n  -Display 1"})
            Object.assign(entries[14], {action:"receive", summary:"Saving the settings preview", text:"Codex received settings.png"})
            Object.assign(entries[13], {action:"run", summary:"<b>unsafe</b>", text:"Codex ran: Get-Process"})
            Object.assign(entries[12], {action:"edit", text:"Codex edited Preferences.qml"})
            Object.assign(entries[11], {text:"Codex ran: Get-Date"})
            home.channels = Object.assign({}, channels, {entries})
            const shown = () => Array.from(more.parent.children).filter(row => row.modelData?.feature === "AI agents")
            compare(shown().length, 5)
            const latest = shown()[0]
            const title = row => findChild(row, "activityTitle").text
            compare(title(latest), "Checking monitor settings")
            compare(home.arrivalText(entries[15]), "Agent on Studio · " + title(latest))
            compare(title(shown()[1]), "Saving the settings preview")
            compare(title(shown()[2]), "Running a command")
            compare(title(shown()[3]), "Editing a file")
            compare(title(shown()[4]), "")
            compare(latest.contentItem.children[1].text, "Codex ran: Get-DisplayResolution -Display 1")
            waitForPolish(home.Window.window)
            page.contentY = latest.mapToItem(page.contentItem, 0, 0).y - 58
            wait(200)
            grabImage(home).save("agent-history.png")
            latest.click()
            compare(latest.contentItem.children[1].text, entries[15].text)
            compare(title(latest), "Checking monitor settings")
            more.click()
            compare(shown().length, 15)
            more.click()
            compare(shown().length, 16)
            compare(more.text, "Show less")
            more.click()
            compare(shown().length, 5)
            stop.click()
            compare(Array.from(stopped.signalArguments[0]), ["AI agents",true])
            home.channels = Object.assign({}, channels, {permissions:{"AI agents":{peers:["one"], stopped:true}}})
            compare(stop.text, "Allow again")
            verify(!stop.enabled)  // A double-click on "Stop agents" must not allow them again.
            tryVerify(() => stop.enabled)
            verify(!home.stoppable.length)
            home.featureDone("AI agents", "Connected")
            compare(home.features[0].connected, "Connected")
        }
    }
}
