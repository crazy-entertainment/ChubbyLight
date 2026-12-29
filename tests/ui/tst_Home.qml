import QtQuick
import QtTest
import "../../client/ui"

Item {
    width: 1360; height: 850
    id: testWindow
    property Home home
    Component {
        id: freshHome
        Home {
            width: 1360; height: 850
            localName: "Living Room"
            displays: [{device:"A", key:"one", route:"idA", title:"Studio monitor", number:1},{device:"B", key:"two", route:"idB", title:"TV", number:2}]
            here: "A"
            serviceReady: true
            onConnectRequested: busy = true
        }
    }
    SignalSpy { id: preview; signalName: "previewRequested" }
    SignalSpy { id: network; target: home; signalName: "networkRequested" }
    SignalSpy { id: wake; target: home; signalName: "wakeRequested" }
    SignalSpy { id: welcome; target: home; signalName: "welcomeRequested" }
    SignalSpy { id: answered; target: home; signalName: "guestAnswered" }
    SignalSpy { id: showViewer; target: home; signalName: "showViewer" }
    SignalSpy { id: stopViewer; target: home; signalName: "disconnectViewer" }
    SignalSpy { id: start; target: home; signalName: "connectRequested" }
    SignalSpy { id: stopAll; target: home; signalName: "stopAllRequested" }
    SignalSpy { id: stop; target: home; signalName: "disconnectRequested" }
    SignalSpy { id: startup; target: home; signalName: "startupRequested" }
    SignalSpy { id: timer; target: home; signalName: "hostingRequested" }
    SignalSpy { id: pause; target: home; signalName: "pauseRequested" }
    SignalSpy { id: close; target: home; signalName: "closeRequested" }
    SignalSpy { id: rule; target: home; signalName: "ruleRequested" }
    SignalSpy { id: answer; target: home; signalName: "answerRequested" }
    SignalSpy { id: credential; target: home; signalName: "credentialSubmitted" }
    SignalSpy { id: host; target: home; signalName: "hostOptionsRequested" }
    SignalSpy { id: hiveCommand; target: home; signalName: "hiveRequested" }

    Component { id: restoredHome; Home { visible: false } }
    TestCase {
        name: "Home"
        when: windowShown
        readonly property var peers: [{id:"one",name:"Studio PC",online:true},{id:"two",name:"Laptop",online:true}]
        function init() {
            home = createTemporaryObject(freshHome, testWindow)
            // Without a real desktop every new window takes the keyboard, except for this kind.
            findChild(home, "ribbon").flags = Qt.ToolTip
            for (const spy of [preview, network, wake, welcome, answered, showViewer, stopViewer, start, stopAll, stop, startup, timer, pause, close, rule, answer, credential, host, hiveCommand]) spy.clear()
        }
        // As the launcher does it once the service reports the feature. In the app the page comes from the feature's file.
        function read(path) {
            const file = new XMLHttpRequest()
            file.open("GET", Qt.resolvedUrl(path), false)
            file.send()
            return file.responseText
        }
        function setRemote(installed) {
            home.features = home.features.filter(f => f.name !== "Remote")
            if (installed) home.addFeature("Remote", read("../../features/remote/Remote.qml"))
            waitForPolish(home.Window.window)
        }
        function chosen() { return home.features.some(f => f.chosen) }
        function item(id) {
            const o = findChild(home, id) || findChild(home.Window.window.contentItem, id)
            verify(o !== null, id)
            return o
        }
        function click(id) {
            const b = item(id)
            verify(b.visible, id + " is visible")
            const page = item("preferences")
            for (let p = b.parent; p; p = p.parent) if (p === page.contentItem) home.reveal(page, b)
            mouseClick(b, b.width/2, b.height/2)
            mouseMove(home, 1000, 580)
        }
        function setQuality(key, value) {
            const slider = item("quality-" + key)
            const index = home.qualityFields.find(f => f.key === key).values.indexOf(value)
            verify(index >= 0)
            mouseClick(slider, slider.handle.width / 2 + (slider.width - slider.handle.width) * index / slider.to, slider.height / 2)
            compare(slider.value, index)
        }
        function shot(id, delay=385) {
            wait(delay)
            const img = grabImage(home)
            verify(img.width === home.width && img.height === home.height)
            img.save(id + ".png")
        }
        // Windows marks new networks as public, and then nobody gets in. Its own settings change that.
        function test_public() {
            home.computers = [{id:"one", name:"Living Room", online:false}]
            home.errorText = "Windows treats this network as public, so no other PC gets in here. At home, set it to private."
            compare(item("networkSettings").visible, false)
            home.publicNetwork = true
            shot("public")
            click("networkSettings")
            compare(network.count, 1)
            click("dismissNotice")
            compare(home.notice, "")
        }
        // A PC that sleeps can be woken if it once said how.
        function test_wake() {
            home.computers = [{id:"one", name:"Living Room", online:false}]
            compare(item("play-one").visible, false)
            home.computers = [{id:"one", name:"Living Room", online:false, wakes:true}]
            shot("wake")
            compare(item("play-one").text, "Wake Living Room")
            const name = item("name-one"), button = item("play-one")
            const status = item("offline-one")
            const position = () => [name.x + name.width, name.y, status.parent.x + status.parent.width, status.parent.y,
                                    button.x, button.y, button.height]
            const anchor = position(), wakeWidth = button.width
            verify(wakeWidth > button.height && wakeWidth < 80)
            compare(button.background.color, "#f3f0ff")
            verify(button.x + button.width < name.x)
            compare(name.horizontalAlignment, Text.AlignRight)
            compare(anchor[0], anchor[2])
            click("play-one")
            compare(wake.count, 1)
            compare(wake.signalArguments[0][0], "one")
            compare(home.panel, "")
            home.computers = [{id:"one", name:"Living Room", online:false, wakes:true, waking:true}]
            shot("waking")
            verify(button.visible && !button.enabled)
            compare(item("offline-one").text, "Wake sent")
            compare(position(), anchor)
            compare(button.width, wakeWidth)
            home.computers = [{id:"one", name:"Living Room", online:true}]
            verify(button.visible && button.enabled)
            compare(status.text, "Online")
            shot("awake")
            compare(position(), anchor)
            compare(button.width, button.height)
            compare(button.text, "Stream from Living Room")
            home.computers = [{id:"three", name:"Office PC", online:false, wakes:true}, peers[0], peers[1]]
            shot("cards")
        }
        function test_streamSizes() {
            const window = home.Window.window
            const previousWindow = {x:window.x, width:window.width, height:window.height}
            const previousHome = {width:home.width, height:home.height, displays:home.displays, features:home.features,
                                  animationsEnabled:home.animationsEnabled}
            window.x = 0
            home.animationsEnabled = false
            home.addFeature("Multiple screens", read("../../features/screens/Screens.qml"))
            home.displays = [home.displays[0]]
            home.computers = [Object.assign({}, peers[0], {screens:[
                {id:"a", name:"Desk monitor"}, {id:"b", name:"Studio"}, {id:"c", name:"TV"}]}), peers[1]]
            let previous = 0
            for (const [w,h] of [[900,640],[1200,800],[1360,850],[1920,1080]]) {
                window.width = home.width = w
                window.height = home.height = h
                waitForPolish(window)
                click("pc-one")
                const box = item("computerDialog")
                tryCompare(box,"progress",1)
                const main = item("primaryPreview")
                waitForRendering(main)
                tryVerify(() => box.height > main.height + 200)
                const before = box.height
                if (w === 900) {
                    verify(!item("nextMonitor").visible && !item("showMoreScreens").visible)
                    verify(item("select-b").visible)
                    shot("room-for-screens")
                    const tile = home.tileRect
                    home.tileRect = Qt.rect((w - tile.width) / 2, tile.y, tile.width, tile.height)
                    waitForPolish(window)
                    verify(item("nextMonitor").visible && !item("select-b").visible)
                    const arrow = item("nextMonitor")
                    fuzzyCompare(arrow.mapToItem(main,arrow.width / 2,0).x, main.width, 1)
                    home.animationsEnabled = true
                    let forward = false, backward = false
                    const movement = () => {
                        if (main.arrival > 0) forward = true
                        if (main.arrival < 0) backward = true
                    }
                    main.arrivalChanged.connect(movement)
                    compare(main.landscape, 0)
                    click("nextMonitor")
                    compare(home.sourceId, "b")
                    tryVerify(() => forward && main.arrival === 0)
                    compare(main.landscape, 1)
                    compare(item("sourceLabel").text, "Studio")
                    shot("carousel")
                    click("previousMonitor")
                    tryVerify(() => backward && main.arrival === 0)
                    main.arrivalChanged.disconnect(movement)
                    compare(main.landscape, 0)
                    home.animationsEnabled = false
                    shot("carousel-first")
                    compare(home.sourceId, "a")
                    click("previousMonitor")
                    compare(home.sourceId, "c")
                    click("nextMonitor")
                    compare(home.sourceId, "a")
                    click("showMoreScreens")
                    verify(item("select-b").visible && !item("nextMonitor").visible)
                    home.tileRect = tile
                    waitForRendering(item("select-c"))
                    shot("expanded-screens", 100)
                }
                verify(!item("nextMonitor").visible)
                verify(box.width >= 420 && box.width <= 480 && box.width > previous)
                previous = box.width
                for (const id of ["b","c"]) {
                    const side = item("select-" + id)
                    verify(side.visible)
                    fuzzyCompare(side.width, main.width * 0.56, 0.51)
                    fuzzyCompare(side.height, side.width * 9 / 16, 0.01)
                    click(side.objectName)
                    verify(home.beside.selected.includes(id), "Selected " + id + " at width " + w)
                }
                tryVerify(() => home.beside.selected.length === 2)
                waitForPolish(window)
                compare(box.height, before)
                fuzzyCompare(main.height, main.width * 9 / 16, 0.01)
                compare(main.width,box.width - 42)
                verify(box.y >= 12 && box.y + box.height <= h - 12)
                verify(!item("stream").contentItem.truncated)
                shot("stream-" + w + "x" + h, 120)
                grabImage(box).save("dialog-" + w + "x" + h + ".png")
                click("dismiss")
            }
            setRemote(true)
            click("pc-one")
            const dialog = item("computerDialog")
            tryVerify(() => item("option-Remote").visible && item("option-Remote").y > 0)
            waitForRendering(dialog)
            const expanded = dialog.height
            setRemote(false)
            tryCompare(dialog, "height", expanded - 44)
            click("dismiss")
            Object.assign(window, previousWindow)
            Object.assign(home, previousHome)
        }
        function test_fontSearch() {
            home.animationsEnabled = false
            home.panel = "settings"
            const prefs = item("preferences")
            waitForPolish(home.Window.window)
            click("statisticsTab2")
            const picker = item("pick-statsFont")
            waitForPolish(home.Window.window)
            home.reveal(prefs, picker)
            const saved = home.playback.statsFont
            const list = picker.popup.contentItem
            reopenPicker(picker)
            tryCompare(picker.popup, "opened", true)
            const field = findChild(picker.popup.background, "pickerSearch")
            verify(!!field)
            tryVerify(() => field.activeFocus || field.contentItem.activeFocus)
            tryCompare(list, "count", picker.count)
            keyClick(Qt.Key_C); keyClick(Qt.Key_O); keyClick(Qt.Key_N)
            tryCompare(field, "text", "con")
            tryVerify(() => list.count > 1 && list.count < picker.count)
            waitForPolish(home.Window.window)
            const first = list.itemAtIndex(0)
            verify(first.text.toLowerCase().includes("con"), first.text + " @" + first.sourceIndex + " " + picker.popup.matches.slice(0,3))
            compare(home.playback.statsFont, saved)
            keyClick(Qt.Key_Down)
            compare(list.currentIndex, 1)
            const second = list.itemAtIndex(1).text
            shot("font-search", 100)
            keyClick(Qt.Key_Return)
            tryCompare(picker.popup, "visible", false)
            compare(home.playback.statsFont, second)
            compare(picker.currentText, second)
            mouseClick(picker)
            tryCompare(picker.popup, "opened", true)
            const again = findChild(picker.popup.background, "pickerSearch")
            compare(again.text, "")
            again.text = "not-a-font-xyz"
            tryCompare(list, "count", 0)
            if (picker.popup.y >= 0) compare(list.height, picker.popup.rowHeight)
            keyClick(Qt.Key_Return)
            verify(picker.popup.opened)
            compare(home.playback.statsFont, second)
            mouseClick(again, again.width - 16, again.height / 2)
            tryCompare(again, "text", "")
            tryCompare(list, "count", picker.count)
            again.text = "oNSolaS"
            tryCompare(list, "count", 1)
            mouseClick(list.itemAtIndex(0))
            tryCompare(picker.popup, "visible", false)
            compare(home.playback.statsFont, "Consolas")
            mouseClick(picker)
            tryCompare(picker.popup, "opened", true)
            keyClick(Qt.Key_A)
            keyClick(Qt.Key_Escape)
            tryCompare(picker.popup, "visible", false)
            compare(home.playback.statsFont, "Consolas")
            compare(home.panel, "settings")
        }
        function test_warningControls() {
            home.animationsEnabled = false
            home.panel = "settings"
            const prefs = item("preferences")
            waitForPolish(home.Window.window)
            const delay = item("pick-statsDelay")
            compare(delay.displayText, "2 seconds")
            compare(item("pick-statsNetwork").displayText, "Above 25 ms")
            compare(item("pick-statsJitter").displayText, "Above 10 ms")
            compare(item("pick-statsLoss").displayText, "Above 1%")
            delay.activated(4)
            item("pick-statsNetwork").activated(10)
            compare(home.playbackFor(home.destination).statsDelay, 5)
            compare(item("pick-statsNetwork").displayText, "Above 150 ms")
            const saved = createTemporaryObject(restoredHome, testWindow, {playback:JSON.parse(home.savedPlayback)})
            compare(saved.playback.statsDelay, 5)
            compare(saved.playback.statsNetwork, 150)
            prefs.contentY = item("customize").mapToItem(prefs.contentItem, 0, 0).y - 15
            shot("warning-controls", 100)
            verify(!item("pick-statsFont").visible && !item("part-values-0").visible)
            click("statisticsTab1")
            waitForPolish(home.Window.window)
            verify(item("part-values-0").visible && !delay.visible)
            const sample = item("statisticsFallback")
            verify(sample.text.includes("FPS") && !sample.text.includes("Bitrate"))
            click("part-values-8")
            verify(sample.text.includes("Bitrate"))
            click("part-values-8")
            shot("statistics-metrics", 100)
            click("statisticsTab2")
            waitForPolish(home.Window.window)
            verify(item("pick-statsFont").visible && !item("part-values-0").visible)
            shot("statistics-appearance", 100)
            home.width = 900; home.height = 640
            waitForPolish(home.Window.window)
            const previewBox = item("statisticsExample").parent
            verify(previewBox.y > 0 && previewBox.x === 0)
            verify(item("statsAlarm-8").mapToItem(home,27,0).x < home.width)
            home.width = 1360; home.height = 850
            waitForPolish(home.Window.window)
            click("statisticsTab0")
            item("pick-diagnostics").activated(0)
            verify(!delay.visible && item("pick-diagnostics").visible)
            item("pick-diagnostics").activated(1)
            compare(delay.displayText, "5 seconds")
        }
        function test_rowPins() {
            home.animationsEnabled = false
            home.panel = "settings"
            waitForPolish(home.Window.window)
            click("advanced")
            const pin = item("pin-codec"), picker = item("pick-codec")
            const prefs = item("preferences")
            waitForPolish(home.Window.window)
            home.reveal(prefs, pin)
            mouseMove(home, 5, 5)
            tryCompare(pin.contentItem, "opacity", 0)
            mouseMove(picker, -65, picker.height / 2)
            tryCompare(pin.contentItem, "opacity", 1)
            mouseMove(picker, 10, 10)
            tryCompare(pin.contentItem, "opacity", 1)
            mouseClick(pin)
            mouseMove(home, 5, 5)
            verify(home.pinned("codec"))
            tryCompare(pin.contentItem, "opacity", 1)
            mouseMove(pin, 12, 12)
            mouseClick(pin)
            verify(!home.pinned("codec"))
            compare(pin.contentItem.opacity, 1)
            mouseMove(picker, -45, picker.height / 2)
            tryCompare(pin.contentItem, "opacity", 1)
            const another = item("pin-decoder")
            home.reveal(prefs, another)
            mouseMove(another, -30, 15)
            tryCompare(another.contentItem, "opacity", 1)
            tryCompare(pin.contentItem, "opacity", 0)
            home.reveal(prefs, pin)
            mouseMove(home, 5, 5)
            tryCompare(pin.contentItem, "opacity", 0)
            picker.forceActiveFocus(Qt.TabFocusReason)
            pin.forceActiveFocus(Qt.TabFocusReason)
            tryCompare(pin.contentItem, "opacity", 1)
            mouseClick(picker)
            tryCompare(picker.popup, "opened", true)
            mouseMove(picker.popup.contentItem.itemAtIndex(2), 20, 15)
            tryCompare(picker, "highlightedIndex", 2)
            shot("codec-menu", 100)
            mouseClick(picker)
            tryCompare(picker.popup, "visible", false)
            compare(home.playback.codec, 0)
            home.settingsSection = 1
            waitForPolish(home.Window.window)
            prefs.contentY = 0
            const access = item("defaultRulePicker")
            for (const id of ["hostPreviews","hostingTimer","host-encoder"]) {
                compare(item(id).width, access.width)
                compare(item(id).mapToItem(home, 0,0).x, access.mapToItem(home,0,0).x)
            }
            shot("host-alignment", 100)
        }
        function test_mouseModes() {
            const old = createTemporaryObject(restoredHome, testWindow, {playback:{absolute:false}, selected:{id:"one"},
                presets:{"pc-one":{absolute:true},pins:{absolute:true}}})
            compare(old.playback.mouseMode, 2)
            compare(old.streamPlayback.mouseMode, 0)
            verify(old.pinned("mouseMode"))
            home.animationsEnabled = false
            home.computers = peers
            home.panel = "settings"
            waitForPolish(home.Window.window)
            click("advanced")
            waitForPolish(home.Window.window)
            const mouse = item("pick-mouseMode")
            compare(mouse.textAt(1), "Desktop")
            click("pin-mouseMode")
            mouse.activated(1)
            compare(home.playback.mouseMode, 1)
            home.reveal(item("preferences"), mouse)
            const view = item("preferences")
            const y = mouse.mapToItem(view, 0, 0).y
            verify(y >= 0 && y + mouse.height <= view.height, "Mouse mode inside settings after expansion, y=" + y)
            mouseClick(mouse)
            tryCompare(mouse.popup, "opened", true)
            shot("mouse-modes", 100)
            keyClick(Qt.Key_Escape)
            home.panel = ""
            click("pc-one")
            const quick = item("quickPick-mouseMode")
            compare(quick.currentText, "Desktop")
            quick.activated(2)
            compare(home.playback.mouseMode, 1)
            compare(home.streamPlayback.mouseMode, 2)
            click("stream")
            compare(start.signalArguments[0][0].routes[0].playback.mouseMode, 2)
        }
        function reopenPicker(picker) {
            const before = picker.currentIndex
            mouseDoubleClickSequence(picker, picker.width / 2, picker.height / 2)
            compare(picker.popup.visible, false, "Second click closes")
            mouseClick(picker)
            compare(picker.popup.visible, true, "Third click opens")
            compare(picker.currentIndex, before)
        }
        function test_pickerDismiss() {
            home.animationsEnabled = false
            home.computers = peers
            click("pc-one")
            const place = item("placeChoice")
            const before = place.currentIndex
            const backdrop = item("dimmer")
            tryCompare(backdrop, "visible", true)
            // A new top-level window can be visible before Qt has sized its content.
            tryVerify(() => backdrop.contentItem.width > 40 && backdrop.contentItem.height > 60)
            function dismissWith(where, action) {
                mouseClick(place)
                tryCompare(place.popup, "opened", true)
                action()
                tryCompare(place.popup, "visible", false, 5000, where)
                compare(home.panel, "choose")
                compare(place.currentIndex, before)
            }
            reopenPicker(place)
            mouseClick(place)
            compare(home.panel, "choose")
            dismissWith("place", () => mouseClick(place))
            dismissWith("home", () => mouseClick(home, 12, home.height - 24))
            dismissWith("backdrop", () => mouseClick(backdrop.contentItem, 40, 60))
            dismissWith("dismiss", () => mouseClick(item("dismiss")))
            dismissWith("stream", () => mouseClick(item("stream")))
            dismissWith("escape", () => keyClick(Qt.Key_Escape))
            mouseClick(item("quickQuality"))
            tryCompare(item("qualityBox"), "opened", true)
            mouseClick(backdrop.contentItem, 40, 60)
            tryCompare(item("qualityBox"), "visible", false)
            compare(home.panel, "choose")
            compare(start.count, 0)
            mouseClick(home, 12, home.height - 24)
            compare(home.panel, "")
        }
        function test_pickerRepeat() {
            click("settings")
            const picker = item("fpsPicker")
            home.reveal(item("preferences"), picker)
            waitForPolish(home.Window.window)
            const before = picker.currentIndex
            mouseClick(picker)
            compare(picker.popup.visible, true, "First click during the page transition")
            mouseClick(picker)
            compare(picker.popup.visible, false)
            tryCompare(item("preferences"), "opacity", 1)
            mouseMove(picker, picker.width / 2, picker.height / 2)
            tryCompare(picker, "hovered", true)
            reopenPicker(picker)
            const list = picker.popup.contentItem
            const row = list.itemAtIndex(before + 1)
            mouseMove(row, 16, row.height / 2)
            tryCompare(row, "hovered", true)
            compare(picker.highlightedIndex, before + 1)
            mouseMove(picker, picker.width / 2, picker.height / 2)
            for (let i = 0; i < 5; ++i) {
                mouseClick(picker)
                compare(picker.popup.visible, i % 2 === 1, "Click " + (4 + i))
            }
            compare(picker.currentIndex, before)
            reopenPicker(picker)
            mouseClick(list.itemAtIndex(before + 1))
            compare(picker.currentIndex, before + 1)
            compare(picker.popup.visible, false)
        }
        function test_pickerList() {
            home.animationsEnabled = false
            click("settings")
            const picker = item("fpsPicker")
            const page = item("preferences")
            home.reveal(page, picker)
            waitForPolish(home.Window.window)
            const before = picker.currentIndex
            mouseClick(picker)
            tryCompare(picker.popup, "opened", true)
            const list = picker.popup.contentItem
            compare(list.height, 5 * picker.popup.rowHeight)
            const at = list.mapToItem(home, 0, 0).y
            const field = picker.mapToItem(home, 0, 0).y
            verify(at > field + picker.height || at + list.height < field, "Keep trigger clear")
            verify(at >= 0 && at + list.height <= home.height)
            fuzzyCompare(list.contentY % picker.popup.rowHeight, 0, 0.01)
            const row = list.itemAtIndex(before + 1)
            verify(!!row)
            mouseMove(row, 20, row.height/2)
            tryCompare(row, "hovered", true)
            compare(picker.currentIndex, before)
            compare(picker.highlightedIndex, before + 1)
            shot("fps-hover", 100)
            const y = page.contentY, first = list.contentY
            mouseWheel(list, 35, 45, 0, -120)
            tryVerify(() => list.contentY > first)
            tryCompare(list, "moving", false)
            compare(page.contentY, y)
            keyClick(Qt.Key_Escape)
            compare(picker.currentIndex, before)
            mouseClick(picker)
            tryCompare(picker.popup, "opened", true)
            keyClick(Qt.Key_End)
            tryCompare(picker, "highlightedIndex", picker.count - 1)
            keyClick(Qt.Key_Up) // Last row is Custom…
            keyClick(Qt.Key_Return)
            compare(picker.currentText, "360 FPS")
            tryCompare(picker.popup, "visible", false)
            mouseClick(picker)
            tryCompare(picker.popup, "opened", true)
            tryVerify(() => list.atYEnd)
            mouseClick(list.itemAtIndex(picker.count - 3))
            compare(picker.currentText, "240 FPS")
            tryCompare(picker.popup, "visible", false)
        }
        function test_monitorPicker() {
            const displays = home.displays
            home.displays = [Object.assign({}, displays[0], {area:Qt.rect(-1280,0,1280,720)}),
                             Object.assign({}, displays[1], {area:Qt.rect(0,0,1920,1080), number:3})]
            home.width = 900; home.height = 640
            setRemote(true)
            home.addFeature("Multiple screens", read("../../features/screens/Screens.qml"))
            home.computers = [Object.assign({}, peers[0], {screens:[{id:"a", name:"Desk monitor"}, {id:"b", name:"TV"}], screenMaker:"Remote"})]
            click("pc-one")
            tryCompare(item("computerDialog"), "progress", 1)
            compare(item("sourceLabel").text, "Desk monitor")
            verify(item("sourceLabel").visible && item("destination").visible)
            const picture = item("primaryPreview")
            const menu = item("destination")
            const pos = menu.mapToItem(picture, 0, 0)
            fuzzyCompare(pos.y - picture.height, 5, 0.01)
            compare(pos.x + menu.width, picture.width)
            compare(menu.height, 26)
            verify(!menu.contentItem.truncated && menu.contentItem.contentWidth <= menu.availableWidth)
            compare(menu.indicator.text, "\ue70d")
            compare(item("sourceLabel").mapToItem(picture, 0, 0).y, pos.y)
            verify(item("option-Remote").width <= item("option-Remote").parent.width)
            verify(!item("sourceScreen").visible && !item("sourceScreen").enabled)
            compare(home.sourceId, "a")
            compare(menu.displayText, "Studio monitor")
            shot("monitor-picker")
            item("placeChoice").activated(0)
            click("streamShortcuts")
            click("dismiss")
            tryCompare(item("computerDialog"), "progress", 0)
            click("pc-one")
            tryCompare(item("computerDialog"), "progress", 1)
            verify(home.openFullscreen && !home.openExclusive && !home.openShortcuts)
            click("destination")
            tryCompare(item("destination").popup, "opened", true)
            verify(menu.popup.width > menu.width)
            const badges = findChild(menu, "monitorBadges")
            tryCompare(badges, "count", 2)
            for (let i = 0; i < badges.count; ++i) {
                const badge = badges.objectAt(i), screen = home.displays[i]
                verify(badge.visible && (badge.flags & Qt.WindowTransparentForInput) !== 0)
                compare(findChild(badge.contentItem, "monitorNumber").text, String(screen.number))
                compare(menu.textAt(i), screen.title + " (" + screen.number + ")")
                compare(badge.x + badge.width, screen.area.x + screen.area.width - 24)
                compare(badge.y + badge.height, screen.area.y + screen.area.height - 64)
            }
            shot("monitor-list")
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            compare(home.destination.key, "two")
            compare(home.sourceId, "a")
            tryCompare(badges, "count", 0)
            compare(menu.displayText, "TV")
            click("destination")
            tryCompare(badges, "count", 2)
            keyClick(Qt.Key_Escape)
            tryCompare(badges, "count", 0)
            compare(home.destination.key, "two")
            const original = home.displays
            // Monitor numbers belong to the displays, even after Windows reorders them.
            home.displays = [original[1], Object.assign({}, original[0], {title:"TV"})]
            compare(menu.displayText, "TV (3)")
            compare(menu.textAt(1), "TV (1)")
            click("destination")
            tryCompare(badges, "count", 2)
            compare(findChild(badges.objectAt(0).contentItem, "monitorNumber").text, "3")
            keyClick(Qt.Key_Escape)
            tryCompare(badges, "count", 0)
            home.displays = [original[0], Object.assign({}, original[1], {title:"Extra long monitor name with a high resolution display"})]
            tryVerify(() => menu.contentItem.lineCount > 1)
            verify(!menu.contentItem.truncated && menu.contentItem.contentHeight <= menu.height)
            home.displays = displays
            home.features = home.features.filter(f => f.name !== "Multiple screens")
            tryVerify(() => item("sourceScreen").visible)
            click("sourceScreen")
            tryCompare(item("sourceScreen").popup, "opened", true)
            home.computers = [Object.assign({},home.computers[0],{viewing:true})]
            waitForPolish(home.Window.window)
            verify(item("sourceScreen").popup.opened)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            compare(home.sourceName, "TV")
            compare(home.destination.key, "two")
            compare(menu.displayText, "TV (here!)")
            menu.activated(0)
            compare(menu.displayText, "Studio monitor")
        }
        function test_sameMonitorNames_data() {
            return [{tag:"separate",combined:false}, {tag:"combined",combined:true}]
        }
        function test_sameMonitorNames(data) {
            home.animationsEnabled = false
            home.localName = "Viewer"
            home.displays = home.displays.map(d => Object.assign({}, d, {title:"Desk LCD"}))
            home.addFeature("Multiple screens", read("../../features/screens/Screens.qml"))
            home.computers = [Object.assign({}, peers[0], {sharing:true, screens:[
                {id:"a", name:"Desk LCD"}, {id:"b", name:"HDMI"}]})]
            home.changeQuality("screen-two", "fps", 75)
            home.changeQuality("screen-two", "hdr", true)
            home.changeQuality("pc-one-a", "resolution", 1000)
            home.changeQuality("pc-one-a", "bitrate", 12500)
            click("pc-one")
            tryCompare(item("computerDialog"), "progress", 1)
            verify(!findChild(home, "sourcePC") && !findChild(home, "destinationPC"))
            verify(item("sourceLabel").visible && !item("sourceScreen").visible)
            compare(item("sourceLabel").text, "Desk LCD")
            compare(item("destination").displayText, "Desk LCD (1) (here!)")
            compare(item("destination").textAt(0), "Desk LCD (1)")
            compare(item("destination").textAt(1), "Desk LCD (2)")
            home.tileRect = Qt.rect(440, 140, 480, 270)
            waitForPolish(home.Window.window)
            if (!data.combined) shot("same-monitors")
            compare(home.destination.key, "one")
            click("destination")
            tryCompare(item("destination").popup, "opened", true)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            compare(item("destination").displayText, "Desk LCD (2) (here!)")
            compare(home.destination.key, "two")
            compare(home.sourceId, "a")
            compare(home.beside.otherScreens[0].id, "b")
            waitForRendering(item("select-b"))
            click("select-b")
            verify(home.several)
            home.changePlayback("mouseMode", 2)
            compare(home.streamPlayback.mouseMode, 1)
            compare(home.playback.mouseMode, 2)
            compare(item("to-b").displayText, "Desk LCD (1)")
            home.displays = [Object.assign({}, home.displays[0], {title:"HDMI"}), home.displays[1]]
            compare(item("to-b").displayText, "HDMI (here!)")
            compare(item("destination").displayText, "Desk LCD (here!)")
            if (data.combined) home.beside.toggleLayout()
            home.chooseForComputer("codec", 1)
            verify(!home.playbackFor(home.destination).hdr)
            home.chooseForComputer("codec", 2)
            click("stream")
            compare(start.count, 1)
            const routes = start.signalArguments[0][0].routes
            compare(routes.map(r => [r.screen,r.display,r.width,r.height,r.fps,r.bitrate,r.playback.hdr]),
                    [["a","idB",1778,1000,75,12500,true],
                     data.combined ? ["b","idB",1920,1080,75,20000,true] : ["b","idA",1920,1080,60,20000,false]])
        }
        function test_headlessPlay() {
            setRemote(true)
            home.computers = [Object.assign({}, peers[0], {screens:[], screenMaker:"Remote"})]
            click("play-one")
            compare(home.panel, "")
            compare(start.count, 1)
            const route = start.signalArguments[0][0].routes[0]
            compare([route.screen, route.feature], ["", "Remote"])
        }
        function test_replayWhileClosing() {
            home.computers = [Object.assign({}, peers[0], {sharing:true, screens:[{id:"ending",name:"Virtual display"}]})]
            home.streams = [{session:"old", peer:"one", playing:true, closing:true}]
            verify(!item("disconnect-one").visible)
            click("play-one")
            compare(showViewer.count, 0)
            compare(start.count, 1)
            compare(start.signalArguments[0][0].id, "one")
            compare(start.signalArguments[0][0].routes[0].screen, "")
            click("pc-one")
            compare(home.sourceId, "ending")
        }
        function test_noMonitor() {
            setRemote(true)
            home.computers = [Object.assign({}, peers[0], {screens:[], screenMaker:"Remote"})]
            click("pc-one")
            compare(start.count, 0)
            compare(home.panel, "choose")
            verify(home.maker.automatic && item("stream").enabled)
            compare(home.replacement.route.feature, "Remote")
            tryCompare(item("computerDialog"), "progress", 1)
            const option = item("option-Remote")
            compare(option.text, "Replace physical screens with a virtual display")
            verify(option.visible && option.on && !option.enabled && option.opacity < 1)
            verify(!findChild(home,"automaticDisplay"))
            mouseClick(option, 9, option.height / 2)
            verify(option.on && !chosen() && item("stream").enabled)
            shot("no-monitor")
            click("dismiss")
            tryCompare(item("computerDialog"), "progress", 0)
            click("pc-one")
            tryCompare(item("computerDialog"), "progress", 1)
            verify(home.maker.automatic && item("stream").enabled)
            compare(start.count, 0)
            home.computers = [Object.assign({}, peers[0], {screens:[{id:"a", name:"TV"}], screenMaker:"Remote"})]
            tryVerify(() => item("stream").enabled)
            verify(option.visible && option.enabled && !option.on && option.opacity === 1)
            compare(home.sourceId, "a")
            shot("monitor-restored")
            click("option-Remote")
            verify(chosen() && option.on)
            click("option-Remote")
            verify(!chosen() && !option.on)
            home.computers = [Object.assign({}, peers[0], {screens:[], screenMaker:"Remote"})]
            verify(home.maker.automatic && option.visible && option.on && !option.enabled)
            compare(home.replacement.route.feature, "Remote")
            setRemote(false)
            verify(!item("stream").enabled && !findChild(home,"option-Remote"))
            setRemote(true)
            tryVerify(() => item("stream").enabled)
            click("stream")
            compare(start.count, 1)
            compare(start.signalArguments[0][0].routes[0].feature, "Remote")
        }
        // A PC that watches another one offers the way straight there. Play still opens the PC itself.
        function test_beyond() {
            home.computers = peers
            verify(!item("beyond-one").visible)
            home.computers = peers.map(pc => Object.assign({}, pc, {watching: pc.id === "one" ? "two" : ""}))
            tryVerify(() => item("beyond-one").visible && !item("beyond-two").visible)
            compare(item("beyond-one").text, "Watching " + peers.find(pc => pc.id === "two").name + "  ↗")
            shot("beyond")
            const button = item("beyond-one")
            const before = home.computers
            mousePress(button, 20, 16)
            home.computers = [Object.assign({}, peers[0], {watching:"three"}), {id:"three",name:"Other",online:true}]
            compare(button.target.id, "three")
            mouseRelease(button, 20, 16)
            compare(start.count, 0)
            home.computers = before
            click("beyond-one")
            compare(home.selected.id, "two")
            home.disconnectRequested()
            home.connecting = home.busy = false
            home.computers = peers.map(pc => Object.assign({}, pc, {watching: pc.id === "one" ? "gone" : ""}))
            verify(!item("beyond-one").visible)
        }
        // Adding a PC or a phone, with everything that can happen on the way.
        function test_add() {
            const last = () => welcome.signalArguments[welcome.count-1][0]
            home.computers = peers
            home.hive = {self:"me", canManage:true, join:"instant", mode:"open", password:false, admins:[], revision:"r1"}
            click("add")
            shot("add")
            click("addPc")
            compare(last().guest, "pc")
            compare(last().revision, "r1")
            shot("add-preparing")
            verify(item("addFile").text.includes("ready"))
            // A click beside the window doesn't lose the new PC. The window has to be closed on purpose.
            mouseClick(home, 5, 300)
            compare(home.panel, "add")
            home.welcomed = "open"
            home.welcome = {address:"192.168.1.20"}
            tryVerify(() => item("addAddress").text === "192.168.1.20" && item("addFile").text.includes("download"))
            shot("add-pc")
            // Someone who joins in another way isn't the one this page waits for.
            home.computers = peers.concat([{id:"other", name:"ATTIC"}])
            verify(item("addAddress").visible)
            home.computers = peers
            // It knocks. Whoever isn't expected can be turned away.
            home.knocking = [{id:"k1", name:"KITCHEN"}, {id:"k2", name:"STRANGER"}]
            tryVerify(() => item("letIn-k1") !== null)
            verify(item("guestCode-k1").text.includes("Code k1"))
            shot("add-knocking")
            click("turnAway-k2")
            compare(Array.from(answered.signalArguments[0]), ["k2", false])
            home.knocking = [{id:"k1", name:"KITCHEN"}]
            click("letIn-k1")
            compare(Array.from(answered.signalArguments[1]), ["k1", true])
            home.knocking = []
            home.welcomed = "used"
            verify(item("addState").text.includes("KITCHEN is joining"))
            shot("add-joining")
            home.computers = peers.concat([{id:"new", name:"0E7F8215"}])  // Its own name comes with its first call.
            tryVerify(() => item("addState").text === "KITCHEN is in your Hive")
            verify(!item("addAddress").visible && !item("addBack").visible)
            verify(item("addWhere").text.includes("if it shares its screen"))
            shot("add-done")
            click("addDone")
            compare(home.panel, "")
            compare(last().guest, undefined)

            home.hive = Object.assign({}, home.hive, {password:true})
            home.welcome = {}
            home.welcomed = ""
            click("add")
            wait(200)
            click("addPhone")
            tryVerify(() => item("addPassword").visible)
            compare(welcome.signalArguments.filter(s => s[0].guest).length, 1)
            shot("add-password")
            item("addPassword").text = "wrong"
            click("addContinue")
            compare(last().password, "wrong")
            verify(!item("addRefused").visible)
            home.refusal = "password"
            home.welcome = {failed:"password"}
            tryVerify(() => item("addPassword").visible && item("addRefused").visible)
            compare(item("addPassword").text, "")
            verify(item("addRefused").text.includes("isn’t the password"))
            shot("add-password-wrong")
            item("addPassword").text = "wrong"
            click("addContinue")
            compare(home.refusal, "")
            // Without a password the same answer means that the Hive has changed meanwhile.
            home.hive = Object.assign({}, home.hive, {password:false})
            tryVerify(() => item("addProblem").visible && item("addAgain").visible)
            home.welcomed = "open"
            home.welcome = {picture:"data:image/png;base64,iVBORw0KGgoAAAANSUhEUgAAAC0AAAAtCAAAAAAfcb1GAAABQklEQVR42s2VQZYCQQhDc/+TcSxHuyA/dM97MztdqC1UEZKAqv+89F3Zul7vp6fPjnb2OehAJ/98majf3sFzWceuPE10Z/ftk39d8Fv256mRlLqnW/b1u7MWqsQ9XZ8SKifX5uQUJavCCcA6ydfxAHs6SpIrQT+FlVpW32veauAcNGy1aS6T0cgPhVEKmrOJZ+UtnA+AgkQyUIsCjgrb3w6436gWWnbrZafTI6GlRRFQhBDZqpoAtQtHiN0UJae/NPVqSQv7YyowQRvJOAUTEybdrcS0z4DexDBfM3Kc1zWXhfXR/aFOJRLWFRFgSOzYUtDFEqql5fArG9x6zdgCN/EaabgcBrXEYjej3N4nMQXlvZmT1lGMMo17W1ii/z0M2FxPGxmY0Z6e7ubeMjlcIIlbm6S90ZITbvwBr2/9v/xz9guBHQkNrdPT2wAAAABJRU5ErkJggg=="}
            tryVerify(() => item("addPicture").visible && !item("addPassword").visible)
            shot("add-phone")
            // A phone is a device with rights like any other, but nothing to open.
            home.welcomed = "used"
            home.computers = home.computers.concat([{id:"phone", name:"Galaxy", phone:true}])
            tryVerify(() => item("addState").text === "Galaxy is in your Hive")
            compare(home.pcs.length, 3)
            verify(item("addWhere").text.includes("“Computers” only shows PCs"))
            shot("add-phone-done")
            click("addShow")
            compare(home.panel, "hive")
            tryVerify(() => item("remove-phone").visible)
            shot("add-phone-hive")
            home.computers = home.computers.slice(0, 3)
            click("hiveAdd")
            wait(200)
            click("addPhone")
            home.welcomed = "open"
            home.computers = home.computers.concat([{id:"phone", name:"Galaxy", phone:true}])
            home.computers = home.computers.slice(0, 3)
            home.welcomed = "blocked"
            tryVerify(() => item("addProblem").visible && !item("addPicture").visible)
            shot("add-blocked")
            click("addBack")
            tryVerify(() => item("addPc").visible)
            verify(!item("addAgain").visible)
            home.welcomed = ""
            home.hive = Object.assign({}, home.hive, {join:"block"})
            verify(!item("addPc").visible && !item("addPicture").visible)
            shot("add-nobody")
            // Only the PCs that may change the Hive add devices, and the page says which.
            home.hive = Object.assign({}, home.hive, {join:"ask", mode:"restricted", canManage:false, admins:["one"]})
            shot("add-admins", 50)
            click("dismiss")
            compare(home.panel, "")
        }
        // One dialog lets a new PC in. It names the PC and its code, and asks for the Hive password if there is one.
        function test_letIn() {
            home.computers = peers
            home.hive = {self:"me", canManage:true, join:"ask", mode:"protected", password:true, admins:[], revision:"r1"}
            home.incoming = [{id:"0123456789ABCDEF", name:"KITCHEN", joining:true, rule:"ask", certificate:"0123456789ABCDEF"}]
            tryVerify(() => item("promptTitle").text === "Add KITCHEN · 01234567 to your Hive?" && item("credential").visible)
            verify(!item("submit").enabled && item("promptDetails").text.includes("same code"))
            shot("let-in")
            item("credential").text = "secret"
            click("submit")
            compare(Array.from(answer.signalArguments[0]), ["0123456789ABCDEF","0123456789ABCDEF",true,true,"secret"])
            compare(item("credential").text, "")
            home.refusal = "password"
            tryVerify(() => item("credentialError").visible && !item("submit").enabled)
            shot("let-in-wrong")
            // Turning it away needs no password.
            click("decline")
            compare(Array.from(answer.signalArguments[1]), ["0123456789ABCDEF","0123456789ABCDEF",false,true,""])
        }
        // A PC that shares its screen or watches others only offers that, and one that does neither starts with its messages.
        function test_roles() {
            home.hive = {self:"me", canManage:true, join:"ask", mode:"open", password:false, admins:[], revision:"r1"}
            home.computers = [Object.assign({hosts:false}, peers[0]), Object.assign({hosts:true}, peers[1])]
            tryVerify(() => !!findChild(home, "pc-two"))
            verify(!findChild(home, "pc-one"))
            shot("roles-viewer")
            home.computers = [Object.assign({hosts:false}, peers[0])]
            shot("roles-nothing-to-watch")
            home.catalog = [{name:"Host", bit:256, about:"Shares."}, {name:"Viewer", bit:512, about:"Watches."}, {name:"Messenger", bit:64, about:"Writes."}]
            home.version = {features:512}
            home.hosts = false
            home.panel = "settings"
            tryVerify(() => item("settingsTab0").visible && item("settingsTab3").visible)
            verify(!findChild(home, "settingsTab1"))
            home.panel = ""
            home.addFeature("Messenger", read("../../features/messenger/Messenger.qml"))
            home.version = {features:64}
            home.views = false
            compare(home.panel, "page Messenger")
            verify(!item("computers").visible && item("myHive").visible && item("page-Messenger").visible)
            shot("roles-messenger")
            click("myHive")
            compare(home.panel, "hive")
            tryVerify(() => item("hiveAdd").visible)
            click("hiveAdd")
            compare(home.panel, "add")
            shot("roles-add")
            click("dismiss")
            compare(home.panel, "page Messenger")
            click("settings")
            verify(!findChild(home, "settingsTab0"))
            tryVerify(() => item("settingsScope").text !== "")
            shot("roles-settings")
            home.settingsSection = 2
            tryVerify(() => item("licenses").visible && item("source").visible)
            shot("general")
            // Whoever adds "Viewer" again finds the computers where they were.
            home.panel = ""
            home.views = true
            tryVerify(() => item("computers").visible)
        }
        function test_home() {
            home.Window.window.x = 0
            shot("empty")
            click("add")
            compare(home.panel, "add")
            shot("add")
            click("dismiss")
            compare(home.panel,"")
            home.computers = peers
            shot("home")
            home.streams = [{session:"alpha",peer:"one",playing:true},{session:"beta",peer:"two",playing:true}]
            home.watching = "two"
            home.browsing = true
            tryVerify(() => home.atTile)
            shot("two-streams")
            click("play-one")
            compare(showViewer.signalArguments[0][0], "alpha")
            click("disconnect-two")
            compare(stopViewer.signalArguments[0][0], "beta")
            const stopOne = item("disconnect-one")
            mousePress(stopOne, 30, 16)
            verify(stopOne.pressed)
            home.streams = [{session:"new",peer:"one",playing:true}]
            mouseRelease(stopOne, 30, 16)
            compare(stopViewer.count,1)
            verify(!item("disconnect-two").visible && item("disconnect-one").visible)
            click("pc-two")
            compare(home.panel, "choose")
            home.watching = ""
            compare(home.panel, "choose")
            home.panel = ""
            home.streams = []
            home.browsing = false
            wait(450)
            click("pc-one")
            compare(home.panel, "choose")
            shot("chooser")
            verify(item("stream").activeFocus)
            home.computers = [Object.assign({},peers[0],{screens:[{id:"a",name:"Studio"},{id:"b",name:"Side"}]}),peers[1]]
            tryVerify(() => item("sourceScreen").visible)
            item("sourceScreen").activated(1)
            compare(home.sourceId,"b")
            compare(home.sourceName,"Side")
            const label = item("sourceLabel")
            const target = item("destination")
            compare(label.text, "Side")
            compare(label.x, 0)
            compare(target.x + target.width, label.parent.width)
            verify(!target.contentItem.truncated && label.width + 8 < target.x)
            verify(!findChild(home,"fromComputer") && !findChild(home,"toComputer"))
            compare(item("placeChoice").y, item("stream").y)
            verify(item("placeChoice").x > item("stream").x + item("stream").width)
            compare(home.primaryKey,"pc-one-b")
            shot("source-screen")
            home.addFeature("Multiple screens", read("../../features/screens/Screens.qml"))
            tryVerify(() => !!home.beside)
            const previous = home.computers
            home.computers = [Object.assign({},peers[0],{screens:[{id:"a",name:"Studio"},{id:"b",name:"Side"},{id:"c",name:"TV"}]}),peers[1]]
            verify(label.visible && !item("sourceScreen").visible)
            compare(label.text, "Side")
            shot("choose-group")
            click("select-a")
            verify(home.several)
            tryVerify(() => item("combineScreens").visible && item("combineScreens").y > 0)
            click("combineScreens")
            verify(home.beside.combined && !item("to-a").visible)
            compare(JSON.parse(home.requestedRoutes)[0].display,home.destination.route)
            click("combineScreens")
            verify(!home.beside.combined && item("to-a").visible)
            compare(item("placeChoice").currentText, "Borderless")
            compare(item("to-a").height, target.height)
            verify(!item("to-a").contentItem.truncated)
            compare(JSON.parse(home.requestedRoutes)[0].display,"idB")
            verify(!item("select-c").enabled)
            shot("screens")
            click("select-c")
            compare(home.panel, "choose")
            compare(home.beside.selected, ["a"])
            click("sourceLabel")
            verify(!item("sourceScreen").popup.visible)
            item("sourceScreen").activated(0)
            compare(home.sourceId,"b")
            compare(label.text, "Side")
            compare(JSON.parse(home.requestedRoutes)[0].display,"idB")
            click("select-a")
            click("select-c")
            compare(home.beside.selected,["c"])
            click("select-c")
            click("select-a")
            compare(home.beside.selected,["a"])
            compare(home.sourceId,"b")
            item("to-a").activated(0)
            compare(home.destination.key,"two")
            compare(JSON.parse(home.requestedRoutes)[0].display,"idA")
            click("quality-a")
            tryCompare(item("qualityBox"),"opened",true)
            waitForRendering(item("quality-fps"))
            compare(item("amount-resolution").text,"1080")
            compare(item("amount-bitrate").text,"20")
            setQuality("fps", 120)
            compare(JSON.parse(home.requestedRoutes)[0].fps,120)
            compare(home.streamQuality.fps,60)
            shot("screens-quality")
            item("qualityBox").close()
            tryCompare(item("qualityBox"),"visible",false)
            const oldDisplays = home.displays
            home.displays = [oldDisplays[1],oldDisplays[0]]
            compare(item("destination").currentText,"TV (2)")
            compare(item("to-a").currentText,"Studio monitor (1)")
            compare(item("to-a").displayText, "Studio monitor")
            compare(JSON.parse(home.requestedRoutes)[0].display,"idA")
            home.displays = [oldDisplays[1]]
            verify(!item("stream").enabled)
            home.displays = oldDisplays
            compare(item("destination").currentText,"TV (2)")
            compare(item("to-a").currentText,"Studio monitor (1)")
            compare(item("to-a").displayText, "Studio monitor")
            verify(item("stream").enabled)
            click("select-a")
            verify(!home.several)
            home.target = ""
            home.displays = [oldDisplays[0]]
            home.beside.reset()
            click("select-a")
            compare(home.beside.shown, {feature:"Multiple screens", combined:true})
            compare(item("placeChoice").count, 2)
            home.chooseForComputer("exclusive", true)
            verify(!home.openExclusive)
            home.chooseForComputer("exclusive", false)
            verify(item("stream").text.includes("one window"))
            compare(JSON.parse(home.requestedRoutes)[0].display,"idA")
            verify(!item("to-a").visible && item("select-c").enabled)
            click("select-c")
            compare(JSON.parse(home.requestedRoutes).length,2)
            shot("combined")
            setRemote(true)
            tryVerify(() => item("option-Remote").visible && item("option-Remote").mapToItem(item("placeChoice"),0,0).y < 0)
            compare(item("option-Remote").text, "Replace physical screens with virtual ones")
            click("option-Remote")
            verify(chosen(), "Remote enabled")
            verify(home.beside.shown.combined, "Combined destination retained")
            verify(item("stream").enabled, "Remote group can start")
            compare(home.sourceId,"")
            verify(JSON.parse(home.requestedRoutes).every(r => r.screen === "" && r.feature === "Remote" && r.display === "idA"))
            compare(JSON.parse(home.requestedRoutes)[0].fps,60)
            waitForRendering(item("quality-a"))
            click("quality-a")
            tryCompare(item("qualityBox"), "opened", true)
            waitForRendering(item("quality-fps"))
            setQuality("fps", 30)
            compare(JSON.parse(home.requestedRoutes)[0].fps,30)
            item("qualityBox").close()
            tryCompare(item("qualityBox"), "visible", false)
            shot("virtual-create")
            click("select-add")
            compare(home.beside.selected.length,3)
            waitForRendering(item("select-add"))
            click("select-add")
            compare(home.beside.selected.length,4)
            waitForRendering(item("select-virtual-2"))
            click("select-virtual-2")
            compare(home.beside.selected.length,3)
            shot("virtual-group")
            click("option-Remote")
            verify(!chosen() && home.several)
            compare(home.beside.selected.length,3)
            compare(JSON.parse(home.requestedRoutes).map(r => r.screen),["a","c",""])
            compare(JSON.parse(home.requestedRoutes)[0].fps,120)
            waitForRendering(item("select-virtual-3"))
            click("select-virtual-3")
            compare(home.beside.selected.length,2)
            home.beside.reset()
            waitForRendering(item("select-add"))
            click("select-add")
            compare(home.sourceId,"b")
            compare(JSON.parse(home.requestedRoutes)[0].screen,"")
            shot("mixed")
            click("select-a")
            compare(JSON.parse(home.requestedRoutes).map(r => r.screen),["a",""])
            compare(JSON.parse(home.requestedRoutes).map(r => r.feature),[undefined,"Remote"])
            home.computers = [Object.assign({},home.computers[0],{sharing:true}),peers[1]]
            verify(!item("option-Remote").visible && !item("stream").enabled)
            const beforeRestore = home.computers
            home.computers = [Object.assign({},beforeRestore[0],{screens:[], screensChanging:true}),peers[1]]
            compare(home.beside.selected, ["virtual-2"])
            home.computers = beforeRestore
            verify(!item("stream").enabled)
            home.beside.reset()
            tryVerify(() => !findChild(home,"select-add"))
            verify(item("stream").enabled && item("stream").text.includes("Share control"))
            click("quickQuality")
            tryCompare(item("qualityBox"), "opened", true)
            const sharing = home.computers
            home.computers = [Object.assign({},sharing[0], {screens:[],sharing:false,screensChanging:true}), peers[1]]
            tryCompare(item("qualityBox"), "visible", false)
            verify(!item("stream").enabled && item("stream").text.includes("Waiting"))
            home.computers = [Object.assign({},sharing[0], {screens:[{id:"new",name:"Desk"}],sharing:false}), peers[1]]
            verify(!item("stream").enabled && item("sourceScreen").visible && !item("quickQuality").visible)
            home.computers = sharing
            tryVerify(() => item("stream").enabled)
            setRemote(false)
            home.displays = oldDisplays
            home.chooseForComputer("combined", true)
            home.beside.reset()
            waitForRendering(item("select-a"))
            click("select-a")
            compare(home.beside.selected, ["a"])
            item("destination").activated(1)
            compare(home.beside.shown, {feature:"Multiple screens", combined:true})
            compare(JSON.parse(home.requestedRoutes)[0].display,"idB")
            home.displays = [oldDisplays[0]]
            verify(!item("stream").enabled && !home.destination)
            verify(item("destination").visible)
            compare(item("destination").displayText,"Choose a monitor")
            compare(JSON.parse(home.requestedRoutes),[])
            home.displays = oldDisplays
            compare(home.destination.key,"two")
            compare(JSON.parse(home.requestedRoutes)[0].display,"idB")
            home.chooseForComputer("combined", false)
            home.target = ""
            home.beside.reset()
            home.changeQuality("pc-one-a","fps",0)
            home.computers = previous
            home.features = []
            verify(!home.beside && !home.several)
            home.computers = [Object.assign({},peers[0],{screens:[{id:"a",name:"Studio"}]}),peers[1]]
            verify(!item("stream").enabled)
            item("sourceScreen").activated(0)
            compare(home.sourceId,"a")
            verify(item("stream").enabled)
            home.computers = peers
            home.hostScreen = ""
            verify(!findChild(home,"option-Remote"))
            setRemote(true)
            tryVerify(() => item("option-Remote").visible && item("option-Remote").mapToItem(item("placeChoice"),0,0).y < 0)
            compare(item("option-Remote").text, "Replace physical screens with a virtual display")
            click("option-Remote")
            verify(chosen())
            shot("remote-mode")
            // A choice in the connection window belongs to this PC. The defaults for other PCs stay put.
            click("streamShortcuts")
            compare(item("streamShortcuts").text, "Send system shortcuts to Studio PC")
            const mode = item("placeChoice")
            compare(mode.model, ["Windowed", "Borderless", "Fullscreen"])
            verify(!mode.contentItem.truncated)
            click("placeChoice")
            tryCompare(mode.popup, "opened", true)
            shot("window-mode")
            keyClick(Qt.Key_Up)
            keyClick(Qt.Key_Return)
            verify(home.openShortcuts && !home.openFullscreen)
            verify(!mode.contentItem.truncated)
            verify(!home.presets["pc-one"]?.shortcuts && home.presets["pc-one"]?.fullscreen !== false)
            mode.activated(2)
            verify(home.openExclusive && home.openFullscreen)
            compare(mode.currentText, "Fullscreen")
            verify(!mode.contentItem.truncated)
            mode.activated(1)
            verify(home.openFullscreen && !home.openExclusive)
            item("destination").activated(1)
            compare(home.destination.device,"B")
            const before = home.displays
            home.displays = [Object.assign({}, before[0], {device:"B"}),Object.assign({}, before[1], {device:"A"})]
            compare(home.destination.key, "two")
            compare(home.destination.device, "A")
            home.displays = before
            click("quickQuality")
            tryCompare(item("qualityBox"),"opened",true)
            verify(!findChild(home, "qualityScope"))
            mouseClick(home, 2, 2)
            tryCompare(item("qualityBox"), "visible", false)
            compare(home.panel, "choose")
            click("quickQuality")
            tryCompare(item("qualityBox"), "opened", true)
            shot("quick-initial")
            const bitrateEntry = item("amount-bitrate")
            mouseClick(bitrateEntry)
            tryCompare(bitrateEntry, "activeFocus", true)
            bitrateEntry.text = "21"
            mouseClick(bitrateEntry.parent, 10, 10)
            tryCompare(bitrateEntry, "activeFocus", false)
            verify(item("qualityBox").opened)
            compare(home.streamQuality.bitrate, 21000)
            const quickRate = item("quality-bitrate")
            compare(quickRate.steps[quickRate.value], 21000)
            compare(quickRate.steps[quickRate.to], 500000)
            quickRate.forceActiveFocus()
            keyClick(Qt.Key_Right)
            compare(home.streamQuality.bitrate, 22000)
            click("inherit-bitrate")
            click("amount-fps")
            const entry = item("amount-fps")
            tryCompare(entry, "selectedText", entry.text)
            keyClick(Qt.Key_7)
            keyClick(Qt.Key_5)
            keyClick(Qt.Key_Return)
            compare(home.streamQuality.fps, 75)
            click("amount-fps")
            tryCompare(entry, "selectedText", "75")
            keyClick(Qt.Key_9)
            keyClick(Qt.Key_Escape)
            compare(home.streamQuality.fps, 75)
            verify(item("qualityBox").opened)
            click("inherit-fps")
            compare(home.streamQuality.fps, home.localQuality.fps)
            setQuality("fps", 120)
            compare(home.localQuality.fps, 60)
            setQuality("bitrate", 25000)
            compare(home.streamQuality.bitrate,25000)
            compare(home.streamQuality.fps,120)
            shot("quick")
            waitForRendering(item("quality-fps"))
            setQuality("fps", 30)
            compare(home.streamQuality.fps,30)
            click("inherit-fps")
            compare(home.streamQuality.fps,60)
            keyClick(Qt.Key_Escape)
            tryCompare(item("qualityBox"),"visible",false)
            compare(home.panel,"choose")
            const monitors = home.displays
            const stream = item("stream")
            mousePress(stream, 50, 20)
            home.displays = [monitors[0]]
            mouseRelease(stream, 50, 20)
            compare(start.count, 0)
            verify(!stream.enabled)
            home.displays = monitors
            compare(home.target,"two")
            mode.activated(2)
            click("stream")
            compare(start.count, 1)
            const launched = start.signalArguments[0][0]
            compare([launched.id, launched.fullscreen, launched.exclusive, launched.desktop, launched.shortcuts, launched.shown], ["one", true, true, false, true, undefined])
            compare(launched.routes, [{screen:"", display:"idB", width:1920, height:1080, fps:60, bitrate:25000,
                                       playback:home.playbackFor(home.destination), feature:"Remote"}])
            verify(chosen())
            compare(home.connecting, true)
            const firstTip = item("streamTip").text
            verify(firstTip.length > 0)
            tryCompare(item("quitGuide"), "visible", true)
            shot("launch", 720)
            home.watching = "one"
            home.busy = false
            shot("live")
            home.openHost()
            verify(home.localPage && !item("stage").visible)
            verify(home.playing && !home.atTile)
            home.panel = ""
            verify(item("stage").visible)
            compare(stop.count,0)
            verify(!item("quitGuide").visible && !item("streamTip").visible)
            click("disconnect")
            compare(stop.count,1)
            home.watching = ""
            shot("return")
            tryCompare(home, "atTile", true)
            compare(item("stage").visible, false)
            home.settingsSection = 0
            click("settings")
            compare(home.panel,"settings")
            shot("settings")
            click("display-two")
            click("hdr")
            verify(home.presets["screen-two"].hdr && !home.presets["screen-one"])
            verify(home.playbackFor(home.destination).hdr)
            click("advanced")
            verify(item("display-two").visible && item("hdr").visible, "Advanced keeps the monitors in place")
            shot("playback-defaults")
            item("pick-codec").activated(1)
            verify(!home.playbackFor(home.destination).hdr)
            item("pick-diagnostics").activated(2)
            click("statisticsTab0")
            item("pick-statsNetwork").activated(7)
            click("statisticsTab2")
            waitForPolish(home.Window.window)
            verify(item("statisticsExample").visible)
            home.settingsSection = 1
            verify(!item("statisticsExample").visible, "The example only shows beside its settings")
            home.settingsSection = 0
            waitForPolish(home.Window.window)
            click("statisticsTab1")
            waitForPolish(home.Window.window)
            verify(item("part-values-0").visible)
            compare(home.playbackFor(home.destination).values, 15)
            verify(item("part-values-0").on && !item("part-values-9").on)
            click("part-values-9")
            click("part-values-1")
            compare(home.playbackFor(home.destination).values, 15 + 512 - 2)
            click("statisticsTab2")
            waitForPolish(home.Window.window)
            item("pick-statsSize").activated(0)
            item("pick-statsBackground").activated(4)
            item("pick-statsFont").activated(item("pick-statsFont").model.indexOf("Consolas"))
            click("statsText-5")
            click("statsAlarm-3")
            shot("statistics")
            click("customize")
            waitForPolish(home.Window.window)
            item("pick-decoder").activated(2)
            click("toggle-vsync")
            verify(!item("toggle-pacing").enabled)
            click("toggle-vsync")
            click("toggle-pacing")
            compare(home.playback.mouseMode, 0)
            item("pick-mouseMode").activated(1)
            compare(home.playback.mouseMode, 1)
            item("pick-mouseMode").activated(2)
            compare(home.playback.mouseMode, 2)
            item("pick-mouseMode").activated(0)
            click("toggle-mute")
            click("toggle-multiController")
            click("toggle-gamepadMouse")
            shot("playback")
            compare(JSON.parse(home.savedPlayback),
                    {codec:1,decoder:2,diagnostics:2,values:525,statsFont:"Consolas",statsNetwork:50,statsLoss:1,statsJitter:10,statsDelay:2,statsSize:9,statsBackground:100,statsText:0x8ef0b0,statsAlarm:0xffab5c,vsync:true,pacing:true,mouseMode:0,mute:true,multiController:false,gamepadMouse:false})
            verify(!item("hdr").enabled)
            for (const field of [...home.playbackOptions, ...home.statisticsOptions]) home.changePlayback(field.key,field.fallback)
            keyClick(Qt.Key_Escape)
            compare(home.panel, "settings")
            waitForPolish(home.Window.window)
            tryCompare(item("pick-codec"), "visible", false)
            verify(item("hdr").on)
            click("hdr")
            verify(!home.playbackFor(home.destination).hdr)
            click("display-one")
            for (let option of ["resolution","fps"]) {
                item(option + "Picker").forceActiveFocus()
                keyClick(Qt.Key_Down)
                if (option !== "resolution") keyClick(Qt.Key_Down)
                wait(40)
            }
            click("bitrateAmount")
            item("bitrateAmount").text = "40"
            keyClick(Qt.Key_Return)
            const local = home.presets["screen-one"]
            compare(local.resolution,1440)
            compare(local.fps,120)
            compare(local.bitrate,40000)
            compare(home.localQuality.resolution,1080)
            const saved = JSON.parse(home.savedPresets)
            compare(saved["pc-one-virtual"].bitrate,25000)
            verify(!saved["pc-one-main"] && !saved["pc-one-b"])
            click("fpsPicker")
            shot("dropdown")
            keyClick(Qt.Key_Escape)
            verify(!findChild(home,"fullscreen") && !findChild(home,"sendShortcuts"))
            verify(home.presets["pc-one"].fullscreen && home.presets["pc-one"].exclusive && home.presets["pc-one"].shortcuts)
            click("settingsTab1")
            home.hostOptions = {encoder:"auto", priority:"latency", formats:"all", sound:"on", render:"off"}
            shot("host-settings")
            item("host-encoder").activated(4)
            compare(host.signalArguments[0][0], {encoder:"software", priority:"latency", formats:"all", sound:"on", render:"off"})
            compare(item("host-encoder").currentText, "Automatic")
            home.hostOptions = {encoder:"software", priority:"latency", formats:"all", sound:"on", render:"off"}
            compare(item("host-encoder").currentText, "Processor")
            verify(item("host-hdr").on && item("host-sound").on)
            click("host-sound")
            compare(host.signalArguments[host.count - 1][0].sound, "off")
            verify(item("host-sound").on)
            click("host-hdr")
            compare(host.signalArguments[host.count - 1][0].hdr, "off")
            home.hostOptions = Object.assign({}, home.hostOptions, {hdr:"off", formats:"h264"})
            verify(!item("host-hdr").visible)
            home.hostOptions = Object.assign({}, home.hostOptions, {formats:"all"})
            verify(!item("host-hdr").on && !item("host-render").on)
            click("host-hdr")
            compare(host.signalArguments[host.count - 1][0].hdr, "auto")
            click("host-render")
            compare(host.signalArguments[host.count - 1][0].render, "on")
            verify(!item("host-render").on)
            verify(!item("host-renderWait").visible)
            home.hostOptions = Object.assign({}, home.hostOptions, {render:"on", renderWait:"5", renderCalm:"10", renderUse:"30", renderShare:"5", renderLate:"15"})
            verify(item("renderThresholds").visible && !item("host-renderWait").visible)
            const thresholds = item("renderThresholds"), view = item("preferences")
            // The new panel is the last item. Wait for the scroll range to include it.
            tryVerify(() => thresholds.mapToItem(view.contentItem,0,thresholds.height).y <= view.contentHeight &&
                            thresholds.mapToItem(view.contentItem,0,0).y > item("host-render").mapToItem(view.contentItem,0,0).y)
            home.reveal(view, thresholds)
            verify(thresholds.enabled && thresholds.mapToItem(view,0,thresholds.height).y <= view.height)
            click("renderThresholds")
            tryVerify(() => item("host-renderWait").visible)
            for (const [key, usual] of [["Wait", "5"], ["Calm", "10"], ["Use", "30"], ["Share", "5"], ["Late", "15"]]) compare(item("host-render" + key).text, usual)
            tryVerify(() => item("host-renderLate").mapToItem(view.contentItem,0,0).y + 39 <= view.contentHeight)
            home.reveal(view, item("host-renderLate"))
            shot("host-renders")
            // Any number, up to the highest that makes sense. An empty field means the usual one.
            const calm = item("host-renderCalm")
            mouseClick(calm, 40, 20)
            const editor = calm.Window.activeFocusItem
            compare(editor.text, "10")
            mouseClick(calm, 105, 20)
            verify(!editor.activeFocus && !editor.cursorVisible && !editor.selectedText)
            const typed = keys => { mouseClick(calm, 40, 20); for (const key of keys) keyClick(key); keyClick(Qt.Key_Return); return host.signalArguments[host.count - 1][0].renderCalm }
            const asked = host.count
            compare(typed(["4", "2"]), "42")
            compare(host.count, asked + 1)
            home.hostOptions = Object.assign({}, home.hostOptions, {renderCalm:"42"})
            compare(typed(["9", "9", "9"]), "600")
            home.hostOptions = Object.assign({}, home.hostOptions, {renderCalm:"600"})
            compare(typed([Qt.Key_Delete]), "10")
            compare(calm.text, "10")
            click("settingsTab2")
            shot("general-settings")
            click("startup")
            compare(Array.from(startup.signalArguments[0]), [true])
            compare(home.startOnSignIn, false)
            home.startOnSignIn = true
            click("startup")
            compare(Array.from(startup.signalArguments[1]), [false])
            click("animations")
            compare(home.animationsEnabled,false)
            shot("settings2")
            keyClick(Qt.Key_Escape)
            compare(home.panel,"")
            click("localTile")
            verify(home.localPage)
            home.serviceReady = false
            verify(!item("privacy").enabled && !item("hostingTimer").enabled)
            home.serviceReady = true
            shot("privacy")
            setRemote(true)
            click("privacy")
            compare(Array.from(pause.signalArguments[0]),[true])
            compare(home.paused,false)
            home.paused=true
            item("hostingTimer").forceActiveFocus()
            keyClick(Qt.Key_Down)
            compare(Array.from(timer.signalArguments[0]), [1])
            home.pauseMinutes = 60
            verify(home.paused)
            shot("paused")
            item("hostingTimer").activated(5)
            compare(Array.from(timer.signalArguments[1]), [-1])
            home.pauseMinutes = -1
            item("hostingTimer").activated(0)
            compare(Array.from(timer.signalArguments[2]), [0])
            home.pauseMinutes = 0
            verify(home.paused)
            click("privacy")
            compare(Array.from(pause.signalArguments[1]),[false])
            click("computers")
            click("play-two")
            compare(start.count, 2)
            verify(item("streamTip").text !== firstTip)
            const second = start.signalArguments[1][0]
            compare([second.id, second.fullscreen, second.shortcuts], ["two", true, false])
            compare(second.routes, [{screen:"", display:"idA", width:2560, height:1440, fps:120, bitrate:40000,
                                     playback:home.playbackFor(home.destination)}])
            verify(!chosen())
            home.busy = false
            home.errorText = "The computer isn’t responding. Check its network connection and try again."
            shot("error")
            compare(item("stage").visible, false)
            home.errorText = ""
            home.target = "two"
            home.displays = [home.displays[0]]
            compare(home.target,"")
            compare(home.destination.device,"A")
            compare(home.streamQuality.bitrate,40000)
            home.width = 900; home.height = 640  // The smallest window.
            home.computers = [peers[0]]
            shot("one")
            click("pc-one")
            compare(home.panel,"choose")
            setRemote(true)
            tryCompare(item("computerDialog"), "progress", 1)
            shot("smallest")
            const lowest = item("stream")
            verify(lowest.mapToItem(home, 0, lowest.height).y < home.height - 12)
            setRemote(false)
            home.computers = [{id:"one", name:"Living Room", online:false}]
            shot("offline")
            compare(item("offline-one").text, "Offline")
            home.computers = [{id:"one", name:"Living Room", online:false, behind:"Desk"}]
            shot("behind")
            compare(item("offline-one").text, "Only reachable from Desk")
            home.computers = [{id:"one", name:"Living Room", online:false}]
            compare(item("stream").enabled,false)
            click("stream")
            compare(start.count,2)
            home.computers=peers
            verify(item("stream").enabled)
            keyClick(Qt.Key_Escape)
            click("pc-one")
            keyClick(Qt.Key_Return)
            compare(start.count, 3)
            home.watching = "one"
            home.busy = false
            keyClick(Qt.Key_Q,Qt.ControlModifier | Qt.ShiftModifier | Qt.AltModifier)
            compare(stop.count,1)
            compare(stopAll.count,1)
            home.watching=""
            home.computers = Array.from({length:12}, (_, i) => ({id:String(i),name:"The home theater computer with a very long screen name",online:i%2===0}))
            shot("many")
            item("pc-11").forceActiveFocus(Qt.TabFocusReason)
            wait(10)
            const last = item("pc-11")
            const position = last.mapToItem(home, 0, 0)
            verify(position.y >= 0 && position.y + last.height <= home.height)
            keyClick(Qt.Key_Return)
            compare(home.panel, "choose")
            verify(!item("stream").enabled)
            keyClick(Qt.Key_Escape)
            compare(home.panel,"")
            click("pc-10")
            compare(home.panel,"choose")
            compare(home.selected.id,"10")
            home.computers=[]
            verify(!item("stream").enabled)
            verify(item("dismiss").activeFocus)
            keyClick(Qt.Key_Escape)
            compare(home.panel,"")
            home.width=1280; home.height=800
            home.computers=peers
            home.animationsEnabled=true
            shot("default")
            click("pc-one")
            wait(400)
            keyClick(Qt.Key_Return)
            compare(start.count,4)
            home.busy=false
            home.errorText="The host declined the stream."
            wait(700)
            verify(!item("stage").visible)
            keyClick(Qt.Key_Escape)
            compare(close.count,1)
        }
        function test_minimize() {
            const window = home.Window.window
            const before = stop.count
            home.busy = true
            home.connecting = true
            window.showMinimized()
            tryCompare(stop, "count", before + 1)
            home.busy = false
            window.showNormal()
            tryCompare(home, "connecting", false)
            home.watching = "one"
            window.showMinimized()
            tryCompare(home, "launcherVisible", false)
            compare(stop.count, before + 1)
            home.watching = ""
            window.showNormal()
            tryCompare(home, "launcherVisible", true)
        }
        function test_instantFrame() {
            home.panel = ""
            home.browsing = false
            home.animationsEnabled = true
            home.connecting = true
            const stage = item("stage")
            tryVerify(() => stage.progress > 0 && stage.progress < 1)
            home.presented = true
            home.watching = "one"
            verify(!stage.visible && home.atTile)
            home.watching = ""
            home.presented = false
            verify(!stage.visible && home.atTile)
            home.animationsEnabled = false
            home.connecting = true
            compare(stage.progress, 1)
            home.connecting = false
            compare(stage.progress, 0)
        }
        function test_preview() {
            const sample = createTemporaryObject(restoredHome, testWindow, {
                // A compact launcher positioned away from the edge has room for a satellite.
                visible:true, width:1024, height:800, serviceReady:true, animationsEnabled:false,
                displays:[{device:"A", key:"one", route:"idA", title:"Studio", number:1}], here:"A"
            })
            verify(sample)
            preview.target = sample
            preview.clear()
            function control(id) { return findChild(sample,id) }
            const before = preview.count
            const pc = Object.assign({},peers[0],{canPreview:true,screens:[{id:"a"},{id:"b"}]})
            sample.computers = [pc,peers[1]]
            tryCompare(preview,"count",before + 1)
            compare(Array.from(preview.signalArguments[before]), ["one",false,""])
            const bmp = "data:image/bmp;base64,Qk1CAAAAAAAAADYAAAAoAAAABAAAAAEAAAABABgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
            sample.receivePreview({id:"one",all:false,images:{a:bmp}})
            compare(control("pc-one").background.art,bmp)
            sample.addFeature("Multiple screens", read("../../features/screens/Screens.qml"))
            tryVerify(() => !!sample.beside)
            const window = sample.Window.window
            const oldX = window.x
            window.x = 350
            waitForPolish(window)
            const tile = control("pc-one")
            mouseClick(tile,tile.width/2,tile.height/2)
            compare(sample.panel,"choose")
            tryCompare(preview,"count",before + 2)
            compare(Array.from(preview.signalArguments[before + 1]),["one",true,""])
            const main = control("primaryPreview")
            const center = main.mapToItem(sample,main.width/2,main.height/2)
            verify(Math.abs(center.x - sample.tileRect.x - sample.tileRect.width/2) < 1)
            verify(Math.abs(center.y - sample.tileRect.y - sample.tileRect.height/2) < 1)
            compare(main.art,bmp)
            const side = control("sideWindow-0")
            tryCompare(side,"visible",true)
            verify(side.x < window.x)
            const second = findChild(side.contentItem, "select-b")
            verify(!!second && second.visible)
            tryVerify(() => control("stream").activeFocus)
            const place = control("placeChoice")
            mouseClick(place)
            tryCompare(place.popup, "opened", true)
            mouseClick(second,second.width/2,second.height/2)
            tryCompare(place.popup, "visible", false)
            verify(!sample.several)
            mouseClick(second,second.width/2,second.height/2)
            tryVerify(() => sample.several)
            sample.beside.reset()
            sample.snapshots = {one:{screen:"a",image:bmp}}
            sample.computers = [Object.assign({},pc,{blurred:true})]
            verify(!sample.snapshots.one)
            verify(main.art !== bmp && control("pc-one").background.art !== bmp)
            sample.receivePreview({id:"one",all:true,images:{a:bmp,b:bmp}})
            tryCompare(preview,"count",before + 3)
            sample.computers = [Object.assign({},pc,{canPreview:false})]
            sample.receivePreview({id:"one",all:true,images:{a:bmp,b:bmp}})
            verify(main.art !== bmp && control("pc-one").background.art !== bmp)
            compare(Object.keys(sample.previews).length,0)
            sample.panel = ""
            tryCompare(side,"visible",false)
            sample.computers = [pc]
            tryCompare(preview,"count",before + 4)
            sample.serviceReady = false
            sample.serviceReady = true
            tryCompare(preview,"count",before + 5)
            sample.busy = true
            sample.presented = true
            sample.receivePreview({id:"one",all:false,images:{a:bmp}})
            compare(Object.keys(sample.previews).length,0)
            sample.presented = false
            sample.busy = false
            window.x = oldX
            window.requestActivate()
            tryCompare(window,"active",true)
            preview.target = null
        }
        // The reported order was picture, black, mountains, black, desktop. The clicked picture has to last instead.
        // What a person reads and sees while a stream opens.
        // The bar with the shortcut, the tip and the step doesn't vanish. It stays as it was and fades over the stream.
        function test_barFades_data() { return [{tag:"stream", presented:true}, {tag:"cancelled", presented:false}] }
        function test_barFades(data) {
            const sample = createTemporaryObject(restoredHome, testWindow, {visible:true, width:1280, height:800, serviceReady:true, localName:"Desk",
                displays:home.displays, here:"A", computers:[{id:"one",name:"Studio PC",online:true,canPreview:true,screens:[{id:"a",name:"Left"}]}]})
            findChild(sample, "ribbon").flags = Qt.ToolTip
            const stage = findChild(sample, "stage"), legend = findChild(sample, "legend")
            sample.connectRequested.connect(() => sample.busy = true)
            sample.openComputer(findChild(sample, "pc-one"), true)
            tryCompare(stage, "progress", 1)
            sample.streams = [{session:"s", peer:"one", playing:false, step:"picture"}]
            tryCompare(legend, "opacity", 1)
            verify(legend.shown && !legend.leaving)
            const said = legend.line
            verify(said.includes("first picture"))
            // What lies behind the opening picture can't be clicked.
            const card = findChild(sample, "localTile")
            const at = card.mapToItem(sample, card.width / 2, card.height / 2)
            mouseClick(sample, at.x, at.y)
            compare(sample.panel, "")
            if (data.presented) {
                sample.streams = [{session:"s", peer:"one", playing:true, step:""}]
                sample.presented = true
                sample.watching = "one"
            }
            sample.busy = false
            if (!data.presented) sample.streams = []
            tryVerify(() => legend.leaving)
            verify(legend.shown && legend.opening)
            tryVerify(() => legend.opacity > 0 && legend.opacity < 0.9)
            compare(legend.line, said)
            tryCompare(legend, "shown", false)
            verify(!legend.leaving)
            // Without animations it goes at once.
            sample.animationsEnabled = false
            sample.presented = false
            sample.watching = ""
            sample.streams = []
            sample.openComputer(findChild(sample, "pc-one"), true)
            verify(legend.shown)
            sample.presented = true
            verify(!legend.shown)
        }
        function test_opening() {
            const bmp = "data:image/bmp;base64,Qk1CAAAAAAAAADYAAAAoAAAABAAAAAEAAAABABgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
            const sample = createTemporaryObject(restoredHome, testWindow, {visible:true, width:1280, height:800, serviceReady:true,
                displays:[{device:"A", key:"one", route:"idA", title:"Studio", number:1}], here:"A"})
            const pc = Object.assign({}, peers[0], {canPreview:true, screens:[{id:"a"}]})
            sample.computers = [pc]
            tryVerify(() => !!sample.pendingPreview)
            sample.receivePreview({id:"one", all:false, images:{a:bmp}})
            sample.connectRequested.connect(() => sample.busy = true)
            preview.target = sample
            preview.clear()
            sample.openComputer(findChild(sample, "pc-one"), true)
            compare(Array.from(preview.signalArguments[0]), ["one",false,"a"])
            const stage = findChild(sample, "stage"), line = findChild(sample, "progressText"), spinner = findChild(sample, "spinner")
            tryVerify(() => spinner.visible)
            const turned = spinner.rotation
            tryVerify(() => spinner.rotation !== turned)
            compare(line.text, "Connecting to Studio PC…")
            const step = name => sample.streams = [{session:"s", peer:"one", playing:false, step:name}]
            const seen = new Set()
            for (const name of ["ask","prepare","host","screens","connect","picture","again"]) {
                step(name)
                verify(line.text.includes("Studio PC"))
                seen.add(line.text)
            }
            compare(seen.size, 7)
            // It becomes sharp with the last step, not before.
            step("ask")
            sample.receiveOpening({id:"one", images:{a:bmp}})
            compare(stage.detail, bmp)
            tryVerify(() => stage.progress === 1)
            compare([stage.clarity < 0.5, stage.soft > 0.1], [true, true], stage.clarity + " " + stage.soft)
            step("picture")
            tryCompare(stage, "clarity", 1)
            verify(stage.soft < 0.01)
            sample.receiveOpening({id:"two", images:{a:"nothing"}})
            compare(stage.detail, bmp)
            // Access ends while it is still opening.
            sample.computers = [Object.assign({}, pc, {canPreview:false})]
            verify(!stage.detail && stage.art !== bmp)
            sample.receiveOpening({id:"one", images:{a:bmp}})
            verify(!stage.detail)
            sample.computers = [Object.assign({}, pc, {blurred:true})]
            sample.receiveOpening({id:"one", images:{a:bmp}})
            verify(!stage.detail && stage.art !== bmp)
            sample.computers = [pc]
            const tip = findChild(sample, "streamTip"), first = tip.text
            tryVerify(() => tip.text !== first, 7000)
            step("connect")
            const cancel = findChild(sample, "disconnect")
            const tips = findChild(sample, "streamTip").parent
            for (const width of [420, 800, 1280, 1920]) {
                sample.width = width
                tryCompare(line.parent.parent, "width", width)
                tryVerify(() => spinner.x + spinner.width + 12 === line.x)
                verify(line.parent.x >= 0 && !line.truncated)
                compare(line.x + line.width + 12, cancel.x)
                verify(Math.abs(line.width - line.contentWidth) < 1)
                verify(!tips.visible || tips.x + tips.width + 24 <= line.parent.x)
                compare(tips.visible, width >= 1280)
            }
            sample.width = 1280
            preview.target = null
        }
        // The other PC ended the stream, or its network did.
        function test_comingBack() {
            const sample = createTemporaryObject(restoredHome, testWindow, {visible:true, width:1280, height:800, serviceReady:true,
                displays:[{device:"A", key:"one", route:"idA", title:"Studio", number:1}], here:"A", computers:[peers[0]]})
            const stage = findChild(sample, "stage")
            sample.land("one")
            verify(stage.progress > 0.9 && stage.visible)
            tryVerify(() => stage.progress > 0 && stage.progress < 0.9)
            tryCompare(sample, "atTile", true)
            sample.animationsEnabled = false
            sample.land("one")
            verify(sample.atTile)
        }
        function test_pictureSettings() {
            const bmp = "data:image/bmp;base64,Qk1CAAAAAAAAADYAAAAoAAAABAAAAAEAAAABABgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
            const sample = createTemporaryObject(restoredHome, testWindow, {visible:true, width:1280, height:800, serviceReady:true, previewRefresh:1})
            const pc = Object.assign({}, peers[0], {canPreview:true, screens:[{id:"a"}]})
            sample.computers = [pc]
            tryVerify(() => !!sample.pendingPreview)
            sample.receivePreview({id:"one", all:false, images:{a:bmp}})
            verify(!sample.pendingPreview)
            let own = 0
            sample.ownPictureRequested.connect(() => ++own)
            // A refresh keeps the picture until the next one is there, also if that one fails.
            tryVerify(() => !!sample.pendingPreview, 3000)
            verify(own > 0, "This PC's own picture is refreshed too")
            const tile = findChild(sample, "pc-one").background
            compare(tile.art, bmp)
            sample.receivePreview({id:"one", all:false, images:{}})
            compare(tile.art, bmp)
            compare(tile.soft, 0)
            sample.previewBlur = 3
            verify(tile.soft > 0.5)
            sample.previewRefresh = 0
        }
        function test_picture() {
            const bmp = "data:image/bmp;base64,Qk1CAAAAAAAAADYAAAAoAAAABAAAAAEAAAABABgAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAAA"
            const area = Qt.rect(0, 0, 1920, 1080)
            const sample = createTemporaryObject(restoredHome, testWindow, {
                visible:true, width:1280, height:800, serviceReady:true,
                displays:[{device:"A", key:"one", route:"idA", title:"Studio", number:1, area, bounds:area}], here:"A"
            })
            const pc = Object.assign({}, peers[0], {canPreview:true, screens:[{id:"a"},{id:"b"}]})
            const stage = findChild(sample, "stage"), curtain = findChild(sample, "curtain")
            sample.computers = [pc]
            tryVerify(() => !!sample.pendingPreview)
            sample.receivePreview({id:"one", all:false, images:{a:bmp}})
            sample.connectRequested.connect(() => sample.busy = true)
            sample.openComputer(findChild(sample, "pc-one"), true)
            verify(stage.display && sample.connecting)
            tryCompare(curtain, "visible", true)
            compare(stage.art, bmp)
            // The host starts sharing. Its new layout drops ordinary previews, not the picture in motion.
            sample.computers = [Object.assign({}, pc, {sharing:true, screens:[{id:"a"}]})]
            compare(Object.keys(sample.previews).length, 0)
            compare(stage.art, bmp)
            tryVerify(() => stage.progress === 1)
            compare([stage.width, stage.height], [1920, 1080])
            sample.presented = true
            sample.watching = "one"
            sample.busy = false
            verify(!stage.visible && !curtain.visible && sample.atTile)

            sample.cover("one", "A")
            verify(stage.visible && curtain.visible)
            compare([stage.progress, stage.width, stage.art], [1, 1920, bmp])
            // Exclusive fullscreen can restore a different resolution at close.
            const desktop = Qt.rect(0, 0, 1600, 900)
            sample.displays = [Object.assign({}, sample.displays[0], {area:desktop, bounds:desktop})]
            compare(stage.display.area, desktop)
            tryCompare(stage, "width", 1600)
            compare(stage.height, 900)
            sample.uncover()
            verify(stage.visible && stage.progress === 1)
            verify(!!(curtain.flags & Qt.WindowTransparentForInput))
            tryVerify(() => stage.progress > 0 && stage.progress < 1)
            compare(stage.art, bmp)
            tryCompare(sample, "atTile", true)
            verify(!curtain.visible)
            compare(findChild(sample, "pc-one").background.art, bmp)

            // The last picture of the stream comes back and stays in its tile.
            const last = "data:image/bmp;base64,Qk1CAAAAAAAAADYAAAAoAAAABAAAAAEAAAABABgAAAAAAAAAAAAAAAAAAAAAAAAAAAAA////////////////////////"
            sample.cover("one", "A", last)
            compare(stage.art, last)
            sample.uncover()
            tryVerify(() => stage.progress > 0 && stage.progress < 0.2)
            compare(stage.opacity, 1)
            tryCompare(sample, "atTile", true)
            compare(findChild(sample, "pc-one").background.art, last)
            // The next preview replaces it for good, also when the other PC then reports its screens anew.
            tryVerify(() => !!sample.pendingPreview)
            sample.receivePreview({id:"one", all:false, images:{a:bmp}})
            sample.computers = [Object.assign({}, pc, {screens:[{id:"a"},{id:"c"}]})]
            compare(findChild(sample, "pc-one").background.art, bmp)
            sample.computers = [pc]
            // Neither a hidden nor a blurred preview may use the last full frame, even during the transition.
            for (const mode of [{canPreview:false}, {blurred:true}]) {
                sample.computers = [Object.assign({}, pc, mode)]
                sample.cover("one", "A", last)
                verify(stage.art !== last && stage.art !== bmp)
                verify(findChild(sample, "pc-one").background.art !== last && !sample.snapshots.one)
                sample.uncover()
                tryCompare(sample, "atTile", true)
                compare(stage.picture, "")
            }
            sample.computers = [pc]

            // Privacy, a lock or a removed permission takes the picture away at once.
            sample.cover("one", "")
            verify(stage.visible && !stage.display)
            sample.computers = [Object.assign({}, pc, {canPreview:false})]
            verify(stage.art !== bmp && !sample.snapshots.one)
            sample.computers = [pc]
            verify(stage.art !== bmp)
            sample.uncover()
            tryCompare(sample, "atTile", true)
            sample.animationsEnabled = false
            sample.cover("one", "A")
            verify(!stage.visible && !curtain.visible)
        }
        function test_missedPreview() {
            const sample = createTemporaryObject(restoredHome, testWindow, {visible:true, width:1280, height:800, serviceReady:true,
                displays:home.displays, here:"A"})
            preview.target = sample
            const before = preview.count
            sample.computers = peers.map(p => Object.assign({}, p, {canPreview:true, screens:[{id:"a"}]}))
            tryCompare(preview, "count", before + 1)
            // The host refuses a second request within two seconds. That must not leave artwork up for good,
            // nor hold up the other PCs.
            sample.receivePreview({id:"one", all:false, images:{}})
            tryCompare(preview, "count", before + 2, 500)
            compare(preview.signalArguments[before + 1][0], "two")
            sample.receivePreview({id:"two", all:false, images:{a:Qt.resolvedUrl("../../client/ui/art/home.png") + ""}})
            tryCompare(preview, "count", before + 3, 4000)
            compare(preview.signalArguments[before + 2][0], "one")
            preview.target = null
        }
        function test_failure() {
            home.computers = peers
            home.errorText = ""
            home.panel = ""
            home.failure = {peer:"one", session:"s1", text:"Couldn’t connect."}
            compare(home.notice, "Couldn’t connect.")
            home.selected = peers[0]
            home.panel = "choose"
            compare(home.notice, "Couldn’t connect.")
            home.panel = "settings"
            compare(home.notice, "")
            home.panel = ""
            compare(home.notice, "")
            home.failure = {peer:"one", session:"s2", text:"Again."}
            compare(home.notice, "Again.")
            wait(200)
            click("dismissNotice")
            compare(home.notice, "")
            home.failure = {peer:"one", session:"s3", text:"Third."}
            home.selected = peers[1]
            home.panel = "choose"
            compare(home.notice, "")
            home.panel = ""
            home.errorText = "Offline."
            compare(home.notice, "Offline.")
            click("dismissNotice")
            compare(home.notice, "")
            home.errorText = ""
            home.errorText = "Offline."
            compare(home.notice, "Offline.")
            home.errorText = ""
            home.failure = null
        }
        function test_monitorMap() {
            home.settingsSection = 0
            home.panel = "settings"
            const before = home.displays
            const make = (key, number, x, y, w, h) => ({device:key, key, route:key, title:key, number, bounds:Qt.rect(x, y, w, h)})
            // Two desktops side by side and a small one touching only at the corner, as in Windows.
            home.displays = [make("m1", 1, 0, 0, 1920, 1080), make("m2", 2, 1920, 0, 1920, 1080), make("m3", 3, 3840, 1080, 800, 600)]
            waitForPolish(home.Window.window)
            const [a, b, c] = ["m1", "m2", "m3"].map(k => item("display-" + k))
            compare([a.y, a.width], [b.y, b.width])
            verify(Math.abs(b.x - a.x - a.width) <= 4 && Math.abs(c.x - b.x - b.width) <= 4 && Math.abs(c.y - a.y - a.height) <= 4)
            verify(Math.abs(c.width / a.width - 800 / 1920) < 0.03)
            shot("monitors")
            click("display-m3")
            click("hdr")
            verify(home.presets["screen-m3"].hdr)
            // The selection follows the monitor through a new order, negative positions and portrait.
            home.displays = [make("m3", 1, -600, -200, 600, 800), make("m1", 2, 0, 0, 1920, 1080)]
            waitForPolish(home.Window.window)
            verify(item("display-m3").Accessible.checked && item("display-m3").x < item("display-m1").x)
            verify(item("display-m3").height > item("display-m3").width)
            home.displays = [make("m1", 1, 0, 0, 1920, 1080)]
            waitForPolish(home.Window.window)
            verify(item("display-m1").width <= 240)
            shot("one-monitor")
            home.displays = before
            home.panel = ""
        }
        function test_trayExit() {
            home.computers = peers
            for (const animate of [true, false]) {
                home.animationsEnabled = animate
                home.watching = "one"
                tryCompare(item("stage"), "progress", 1)
                home.openHost()
                home.returnToTile()
                verify(!home.playing && !home.panel)
                if (animate) verify(item("stage").visible)
                else verify(home.atTile)
                tryCompare(home, "atTile", true)
                verify(!item("stage").visible)
                // Restart from the tray while the stream is in the background.
                home.presented = home.browsing = true
                home.watching = "one"
                tryVerify(() => home.atTile)
                home.returnToTile("one")
                compare(item("stage").visible, animate)
                tryCompare(home, "atTile", true)
            }
        }
        function test_retryChangedSource() {
            setRemote(true)
            home.animationsEnabled = false
            const desk = Object.assign({}, peers[0], {screens:[{id:"a", name:"Desk"}], screenMaker:"Remote"})
            const empty = Object.assign({}, desk, {screens:[]})
            for (const [before, after] of [[desk, empty], [empty, desk]]) {
                home.computers = [before]
                click("pc-one")
                tryCompare(home, "panel", "choose")
                click("stream")
                const launches = start.count
                verify(home.busy)
                home.busy = false
                tryCompare(home, "connecting", false)
                home.interrupted = true
                home.computers = [after]
                tryCompare(item("retryStream"), "text", "Choose monitor")
                click("retryStream")
                compare(start.count, launches)
                compare(home.panel, "choose")
                compare(home.sourceId, after === desk ? "a" : "")
                compare(!!home.replacement, after === empty)
                click("dismiss")
            }
        }
        function test_networkChange() {
            home.errorText = ""
            home.animationsEnabled = false
            home.panel = ""
            home.computers = peers
            home.displays = [{device:"A", key:"one", route:"idA", title:"Studio", number:1},
                             {device:"B", key:"two", route:"idB", title:"TV", number:2}]
            home.selected = peers[0]
            home.lastMonitor = "two"
            setRemote(true)
            home.features[0].chosen = true
            home.lastSource = home.primaryKey
            home.watching = "one"
            const count = start.count
            home.openHost()
            home.interrupted = true
            home.watching = ""
            compare(home.panel, "")
            home.computers = [{id:"other",name:"Studio PC",online:true}]
            tryCompare(item("outage"), "visible", true)
            verify(!item("retryStream").enabled)
            shot("outage")
            item("outage").seconds = 30
            click("retryStream")
            compare(item("outage").seconds,0)
            compare(start.count,count)
            home.computers = peers
            home.desktopInactive = true
            compare(item("outageReason").text, "Sign in or unlock the other PC, then retry.")
            shot("unlock")
            home.desktopInactive = false
            verify(item("retryStream").enabled)
            compare(start.count,count)
            click("retryStream")
            compare(start.count,count+1)
            const again = start.signalArguments[count][0].routes[0]
            compare([again.display, again.screen, again.feature], ["idB", "", "Remote"])
            verify(chosen())
            home.busy = false
            tryCompare(home,"connecting",false)
            home.interrupted = true
            home.computers = [Object.assign({},peers[0],{sharing:true,screens:[{id:"v",name:"Virtual display 1"}]}),peers[1]]
            tryCompare(item("retryStream"),"text","Choose monitor")
            click("retryStream")
            compare(start.count,count+1)
            compare(home.panel,"choose")
            verify(!chosen() && home.sourceId === "v")
            home.panel = ""
            home.computers = peers
            home.hostScreen = ""
            setRemote(false)
            home.lastSource = home.primaryKey
            home.busy = false
            tryCompare(home,"connecting",false)
            home.interrupted = true
            const both = home.displays
            home.displays = [both[0]]
            const retry = item("retryStream")
            mousePress(retry, 20, 20)
            home.displays = both
            mouseRelease(retry, 20, 20)
            compare(start.count,count+1)
            verify(home.interrupted)
            home.displays = [both[0]]
            click("retryStream")
            compare(start.count,count+1)
            compare(home.panel,"choose")
            home.panel = ""
            home.interrupted = true
            const prior = stop.count
            keyClick(Qt.Key_Escape)
            compare(stop.count,prior+1)
            home.interrupted = false
            home.animationsEnabled = true
        }
        function test_pinnedSettings() {
            home.animationsEnabled = false
            home.computers = peers
            setRemote(true)
            home.settingsSection = 0
            home.panel = "settings"
            waitForPolish(home.Window.window)
            click("advanced")
            tryCompare(item("defaultClose"), "visible", true)
            waitForPolish(home.Window.window)
            verify(home.pinned("shortcuts") && home.pinned("option-Remote") && !home.pinned("keepStreaming"))
            click("pin-keepStreaming")
            click("pin-vsync")
            click("pin-shortcuts")
            verify(home.pinned("keepStreaming") && home.pinned("vsync") && !home.pinned("shortcuts"), home.savedPresets)
            verify(home.playback.vsync && !home.keepStreaming && !home.openShortcuts)
            click("defaultShortcuts")
            verify(home.openShortcuts)
            const close = item("defaultClose")
            compare(close.Accessible.role, Accessible.CheckBox)
            verify(!close.on)
            click("defaultClose")
            verify(close.on && home.keepStreaming)
            click("defaultClose")
            verify(!close.on && !home.keepStreaming)
            click("toggle-vsync")
            verify(!item("toggle-pacing").enabled && item("pin-pacing").enabled)
            click("toggle-vsync")
            home.reveal(item("preferences"), item("pin-keepStreaming"))
            shot("client-pins")
            home.panel = ""
            click("pc-one")
            tryCompare(item("streamClose"), "visible", true)
            verify(!item("streamShortcuts").visible)
            compare(item("streamClose").Accessible.role, Accessible.CheckBox)
            compare(item("streamClose").text, close.Accessible.name)
            verify(!item("streamClose").on)
            waitForRendering(item("streamClose"))
            click("streamClose")
            compare(item("streamClose").on, true)
            compare(close.on, false)
            waitForRendering(item("quickToggle-vsync"))
            click("quickToggle-vsync")
            verify(!home.streamPlayback.vsync && home.playback.vsync && home.keepStreaming)
            click("dismiss")
            tryCompare(item("computerDialog"), "visible", false)
            click("pc-one")
            tryCompare(item("streamClose"), "on", false)
            verify(home.streamPlayback.vsync)
            waitForRendering(item("streamClose"))
            click("streamClose")
            compare(item("streamClose").on, true)
            compare(close.on, false)
            waitForRendering(item("quickToggle-vsync"))
            click("quickToggle-vsync")
            shot("stream-pins")
            click("stream")
            compare(start.count, 1)
            const request = start.signalArguments[0][0]
            verify(request.keepStreaming && request.shortcuts && !request.routes[0].playback.vsync)
            const saved = createTemporaryObject(restoredHome, testWindow, {selected:{id:"one"}, presets:JSON.parse(home.savedPresets)})
            verify(saved.pinned("keepStreaming") && !saved.pinned("shortcuts") && saved.keepStreaming && !saved.streamPlayback.vsync)
            saved.selected = {id:"two"}
            verify(!saved.keepStreaming && saved.streamPlayback.vsync && saved.openShortcuts)
        }
        function test_manyPins() {
            home.animationsEnabled = false
            home.computers = peers
            home.width = 900; home.height = 640
            for (const field of home.quickPlayback) home.togglePin(field.key)
            home.togglePin("keepStreaming")
            click("pc-one")
            const list = item("streamOptions")
            tryVerify(() => list.contentHeight > list.height)
            const last = item("quickPick-diagnostics")
            last.forceActiveFocus(Qt.TabFocusReason)
            tryVerify(() => list.contentY > 0 && last.mapToItem(list,0,last.height).y <= list.height)
            last.activated(2)
            compare(home.streamPlayback.diagnostics, 2)
            shot("many-pins")
            click("stream")
            compare(start.signalArguments[0][0].routes[0].playback.diagnostics, 2)
        }
        function test_playbackKeyboard() {
            home.animationsEnabled = false
            home.settingsSection = 0
            home.panel = "settings"
            tryCompare(item("settingsTab0"), "visible", true)
            home.width = 900; home.height = 640  // The smallest window.
            const screens = home.displays
            home.displays = [1,2,3,4].map(n => ({device:"D"+n,key:"s"+n,route:"id"+n,title:"Monitor "+n, number:n}))
            waitForPolish(home.Window.window)
            click("settingsTab0")
            waitForPolish(home.Window.window)
            function checkTab(previous, next) {
                item(previous).forceActiveFocus(Qt.TabFocusReason)
                keyClick(Qt.Key_Tab)
                const target = item(next)
                const actual = home.Window.window.activeFocusItem
                verify(target.activeFocus, next + ", not " + actual?.objectName + " " + actual)
                const pos = target.mapToItem(home, 0, 0)
                verify(pos.y >= 0 && pos.y + target.height <= home.height, next + " in view")
            }
            checkTab("display-s4","hdr")
            checkTab("bitrateAmount","advanced")
            keyClick(Qt.Key_Return)
            waitForPolish(home.Window.window)
            checkTab("pick-mouseMode","pin-mute")
            checkTab("pin-mute","toggle-mute")
            keyClick(Qt.Key_Escape)
            compare(home.panel,"settings")
            home.displays = screens
            home.width = 1280; home.height = 800
            home.panel = ""
            home.animationsEnabled = true
        }
        function test_finishNumberEdit() {
            home.animationsEnabled = false
            home.panel = "settings"
            waitForPolish(home.Window.window)
            const amount = item("bitrateAmount"), picker = item("fpsPicker")
            const outside = () => mouseClick(amount.parent, 80, amount.height / 2)
            mouseClick(amount)
            tryCompare(amount, "selectedText", amount.text)
            mouseClick(amount, 12, amount.height / 2)
            verify(amount.activeFocus)
            amount.text = "21.5"
            outside()
            tryCompare(amount, "activeFocus", false)
            verify(!amount.cursorVisible && !amount.selectedText)
            compare(home.localQuality.bitrate, 21500)
            mouseClick(amount)
            amount.text = ""
            outside()
            compare(amount.text, "21.5")
            compare(home.localQuality.bitrate, 21500)
            mouseClick(amount)
            amount.text = "25"
            mouseClick(picker)
            tryCompare(picker.popup, "opened", true)
            compare(home.localQuality.bitrate, 25000)
            keyClick(Qt.Key_End)
            keyClick(Qt.Key_Return)
            const custom = item("custom-fps")
            tryCompare(custom, "activeFocus", true)
            custom.text = "77"
            outside()
            tryCompare(custom, "visible", false)
            compare(home.localQuality.fps, 77)
            mouseClick(amount)
            amount.text = "35"
            const slider = item("bitrateSlider")
            mouseClick(slider, slider.width / 2, slider.height / 2)
            verify(!amount.activeFocus && home.localQuality.bitrate !== 35000)
            compare(Number(amount.text) * 1000, home.localQuality.bitrate)
        }

        function test_localStreamSize() {
            home.animationsEnabled = false
            home.displays = [Object.assign({}, home.displays[0], {nativeWidth:1920,nativeHeight:1080,primary:true,refreshHz:100,maxHz:240}),
                             Object.assign({}, home.displays[1], {nativeWidth:2560,nativeHeight:1080,refreshHz:165,maxHz:165})]
            home.panel = "settings"
            waitForPolish(home.Window.window)
            const pick = item("resolutionPicker")
            compare(pick.currentText, "1920 x 1080 (native)")
            compare(pick.model.filter(s => s.includes("(native)")).length, 1)
            verify(!pick.contentItem.truncated)
            verify(!findChild(home, "bitratePicker") && !findChild(home, "customWidth"))
            for (const key of ["resolution","fps"]) {
                verify(!item("custom-" + key).visible)
                compare(item(key + "Picker").width, pick.width)
            }
            function edit(key, value) {
                const picker = item(key + "Picker")
                mouseClick(picker)
                tryCompare(picker.popup, "opened", true)
                keyClick(Qt.Key_End)
                keyClick(Qt.Key_Return)
                const input = item("custom-" + key)
                tryCompare(input, "activeFocus", true)
                verify(!picker.visible)
                input.text = value
                return input
            }
            const rate = item("bitrateSlider"), amount = item("bitrateAmount")
            rate.forceActiveFocus()
            keyClick(Qt.Key_Right)
            compare(home.localQuality.bitrate, 21000)
            compare(amount.text, "21")
            const fps = item("fpsPicker")
            compare(fps.model.filter(v => v.indexOf("100 FPS") === 0).length, 1)
            verify(fps.model.includes("100 FPS (display)") && fps.model.includes("240 FPS (max Hz)"))
            fps.activated(fps.model.indexOf("240 FPS (max Hz)"))
            compare(home.localQuality.fps, 240)
            verify(!fps.contentItem.truncated)
            home.displays = [Object.assign({},home.displays[0], {refreshHz:240}), home.displays[1]]
            compare(fps.currentText, "240 FPS (max Hz)")
            verify(!fps.model.includes("100 FPS (display)"))
            home.displays = [Object.assign({},home.displays[0], {refreshHz:100}), home.displays[1]]
            compare(fps.currentText, "240 FPS (max Hz)")
            mouseClick(fps)
            tryCompare(fps.popup, "opened", true)
            shot("refresh-rates",100)
            keyClick(Qt.Key_Escape)
            shot("native-settings",100)
            mouseClick(pick)
            tryCompare(pick.popup, "opened", true)
            const selected = pick.popup.contentItem.itemAtIndex(pick.currentIndex)
            verify(!selected.contentItem.truncated, selected.text)
            shot("resolution-menu",100)
            keyClick(Qt.Key_Escape)
            edit("resolution", "2048 x 1120")
            keyClick(Qt.Key_Return)
            compare(home.localQuality.pixelWidth, 2048)
            compare(home.localQuality.resolution, 1120)
            compare(pick.currentText, "2048 x 1120")
            verify(!edit("resolution", "2047 x 1120").valid)
            keyClick(Qt.Key_Return)
            verify(item("custom-resolution").activeFocus)
            keyClick(Qt.Key_Escape)
            compare(home.localQuality.pixelWidth, 2048)
            amount.forceActiveFocus()
            amount.text = "42.5"
            keyClick(Qt.Key_Escape)
            compare(home.localQuality.bitrate, 21000)
            const restored = createTemporaryObject(restoredHome, testWindow, {
                displays:home.displays, here:"A", presets:JSON.parse(home.savedPresets)})
            compare(restored.localQuality.pixelWidth, 2048)
            compare(restored.localQuality.resolution, 1120)
            home.changeQuality("pc-one-a", "resolution", 720)
            verify(!home.qualityFor(home.displays[0],"pc-one-a").pixelWidth)
            home.changeQuality("pc-one-a", "resolution", null)
            compare(home.qualityFor(home.displays[0],"pc-one-a").pixelWidth, 2048)
            click("display-two")
            compare(fps.model.filter(v => v.indexOf("165 FPS") === 0), ["165 FPS (max Hz)"])
            verify(!fps.model.includes("240 FPS (max Hz)"))
            verify(!fps.model.includes("100 FPS (display)"))
            compare(amount.text, "20")
            compare(pick.currentText, "1920 x 1080")
            compare(pick.model.filter(s => s.includes("(native)")).length, 1)
            const n = pick.model.indexOf("2560 x 1080 (native)")
            verify(n >= 0)
            pick.activated(n)
            compare(home.localQualityFor(home.displays[1]).pixelWidth, 2560)
            compare(pick.currentText, "2560 x 1080 (native)")
            compare(pick.model.filter(s => s === pick.currentText).length, 1)
            verify(!pick.contentItem.truncated)
            pick.activated(pick.model.indexOf("1920 x 1080"))
            verify(!home.localQualityFor(home.displays[1]).pixelWidth)
            click("display-one")
            compare(pick.currentText, "2048 x 1120")
            click("bitrateAmount")
            tryCompare(amount, "activeFocus", true)
            amount.text = "19,5"
            keyClick(Qt.Key_Return)
            compare(amount.text, "19.5")
            compare(home.localQuality.bitrate, 19500)
            click("bitrateAmount")
            amount.text = "21"
            keyClick(Qt.Key_Return)
            home.panel = ""
            home.computers = peers
            home.selected = peers[0]
            home.launch(Qt.rect(0,0,200,120))
            compare(start.count, 1)
            const request = start.signalArguments[0][0].routes[0]
            compare([request.width,request.height,request.bitrate], [2048,1120,21000])
        }
        function test_tabWheels() {
            home.animationsEnabled = false
            home.panel = "settings"
            waitForPolish(home.Window.window)
            const page = item("preferences")
            mouseWheel(page, 50, 50, 0, -120)
            tryVerify(() => page.contentY > 90, 1000, "Wheel should move through at least one row")
            const step = page.contentY
            for (const tab of [1,0]) {
                click("settingsTab" + tab)
                waitForPolish(home.Window.window)
                compare(page.contentY, 0)
            }
            mouseWheel(item("settingsTab0"), 40, 22, 0, -120)
            fuzzyCompare(page.contentY, step, 1)
        }
        function test_monitorDefaults() {
            home.selected = peers[0]
            home.changeQuality("screen-one", "resolution", 1000)
            home.changeQuality("screen-one", "bitrate", 12500)
            home.changeQuality("screen-two", "fps", 75)
            home.animationsEnabled = false
            click("settings")
            tryCompare(item("display-two"), "visible", true)
            waitForPolish(home.Window.window)
            compare(item("resolutionPicker").currentText, "1778 x 1000")
            verify(!item("resolutionPicker").model.some(s => s.includes("native")))
            compare(item("bitrateAmount").text, "12.5")
            click("display-two")
            compare(item("fpsPicker").currentText, "75 FPS")
            home.panel = ""
            compare(home.streamWidth(home.streamQuality.resolution), 1778)
            verify(!home.validQuality(home.qualityFields[0], 1001))
            home.selected = peers[1]
            compare(home.streamQuality.bitrate, 12500)
            home.target = "two"
            compare(home.streamQuality.bitrate, 20000)
            compare(home.streamQuality.fps, 75)
            const restored = createTemporaryObject(restoredHome, testWindow, {
                displays:home.displays, here:"A", presets:JSON.parse(home.savedPresets), selected:peers[0]})
            compare(restored.streamQuality.bitrate, 12500)
            compare(restored.qualityFor(home.displays[1], "pc-one-b").fps, 75)
        }
        function test_profiles() {
            const values = {"screen-two": {fps:144, resolution:720, hdr:true}, "pc-one": {fps:120, bitrate:80000, fullscreen:false, shortcuts:"yes"},
                            "pc-one-main": {fps:0, bitrate:15000}, "screen-session-old":{fps:60}}
            const restored = createTemporaryObject(restoredHome, testWindow, {
                displays:[{device:"A",key:"two",route:"idB",title:"TV",number:2}],
                playback:{codec:3,decoder:17,diagnostics:1.5,values:1024,statsFont:"No such font",statsSize:3,statsBackground:-1,statsText:"red",statsAlarm:1,vsync:"false",mute:true,unknown:true},
                presets:JSON.parse(JSON.stringify(values)), selected:{id:"one"}, bitrate:-1
            })
            verify(restored)
            compare(restored.playbackFor(restored.destination),
                    {codec:3,decoder:0,diagnostics:1,values:15,statsFont:"Bahnschrift",statsNetwork:25,statsLoss:1,statsJitter:10,statsDelay:2,statsSize:12,statsBackground:90,statsText:0xf6f5fc,statsAlarm:0xff6b6b,vsync:true,pacing:false,mouseMode:0,mute:true,hdr:true,multiController:true,gamepadMouse:true})
            compare(restored.localQuality.fps,144)
            compare(restored.localQuality.bitrate,20000)
            // Legacy PC quality must not override the selected monitor.
            compare(restored.streamQuality.resolution,720)
            compare(restored.streamQuality.fps,144)
            compare(restored.streamQuality.bitrate,15000)
            verify(!restored.savedPresets.includes("session-old"))
            // Fullscreen survives a restart for this PC alone. Anything but yes or no falls back to the default.
            verify(!restored.openFullscreen && !restored.openShortcuts)
            compare(JSON.parse(restored.savedPresets)["pc-one"].fullscreen, false)
            restored.selected = {id:"two"}
            verify(restored.openFullscreen)
            restored.selected = {id:"one"}
            restored.changeQuality("pc-one-main", "bitrate", 0)
            compare(restored.streamQuality.bitrate,20000)
            restored.displays = []
            restored.launch(Qt.rect(0,0,200,120))
            verify(!restored.connecting)
        }
        function test_sessionAccess() {
            home.animationsEnabled = false
            home.errorText = ""
            home.computers = peers
            home.paused = false
            stop.clear()
            home.settingsSection = 1
            click("settings")
            const defaults = item("defaultRulePicker")
            const override = item("rule-twoPicker")
            const field = item("credential")
            const submit = item("submit")
            compare(defaults.currentText, "Connect instantly")
            compare(override.currentText, "Use default")
            defaults.forceActiveFocus()
            keyClick(Qt.Key_Down)
            compare(Array.from(rule.signalArguments[0]), ["","ask",""])
            compare(defaults.currentText, "Connect instantly")
            home.defaultRule = "ask"
            compare(defaults.currentText, "Ask each time")
            defaults.activated(2)
            compare(Array.from(rule.signalArguments[1]), ["","pin",""])
            click("defaultRulePicker")
            tryCompare(defaults.popup, "visible", true)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Down)
            keyClick(Qt.Key_Return)
            tryCompare(field, "activeFocus", true)
            verify(!submit.enabled)
            compare(field.echoMode, TextInput.Password)
            field.text = "sample"
            keyClick(Qt.Key_Escape)
            compare(field.text, "")
            compare(rule.count, 2)
            defaults.activated(3)
            tryCompare(field, "activeFocus", true)
            field.text = "sample"
            home.serviceReady = false
            verify(!defaults.enabled && !override.enabled)
            compare(field.text, "")
            compare(rule.count, 2)
            home.serviceReady = true
            defaults.activated(3)
            tryCompare(field, "activeFocus", true)
            field.text = "sample"
            keyClick(Qt.Key_Return)
            compare(Array.from(rule.signalArguments[2]), ["","password","sample"])
            compare(field.text, "")
            home.defaultRule = "password"
            click("defaultRulePassword")
            tryCompare(field, "activeFocus", true)
            click("decline")
            click("deviceRules")
            tryCompare(override, "visible", true)
            override.activated(5)
            compare(Array.from(rule.signalArguments[3]), ["two","block",""])
            home.computers = [peers[0], {id:"two",name:"Laptop",online:false,rule:"block"}]
            compare(override.currentText, "Block")
            override.activated(0)
            compare(Array.from(rule.signalArguments[4]), ["two","default",""])
            override.activated(4)
            tryCompare(field, "activeFocus", true)
            field.text = "sample"
            home.computers = [peers[0]]
            compare(field.text, "")
            compare(rule.count, 5)
            click("computers")

            const first = { id:"one", name:"<b>Studio</b>", certificate:"A", rule:"ask" }
            const second = { id:"two", name:"Laptop", certificate:"B", rule:"pin", pin:"02345678" }
            home.incoming = [first, second]
            tryCompare(item("decline"), "activeFocus", true)
            compare(item("promptTitle").textFormat, Text.PlainText)
            verify(item("promptTitle").text.includes(first.name))
            compare(item("promptDetails").text, "Allow control of this desktop?")
            // What Remote needs from the person here is in its own words.
            setRemote(true)
            home.incoming = [Object.assign({}, first, {feature:"Remote", beside:false})]
            verify(item("promptDetails").text.includes("screens will turn off"))
            verify(home.requestText(home.incoming[0]).includes("turn off your screens"))
            shot("remote-consent")
            home.incoming = [Object.assign({}, first, {feature:"Remote", beside:true})]
            verify(item("promptDetails").text.includes("screens will stay on"))
            compare(home.requestText(first), "<b>Studio</b> is asking to see your desktop.")
            compare(home.requestText({joining:true}), "A PC wants to join your Hive.")
            setRemote(false)
            waitForRendering(submit)
            mousePress(submit, submit.width/2, submit.height/2)
            verify(submit.pressed)
            home.incoming = [{ id:"two", name:"Laptop", certificate:"C", rule:"ask" }]
            mouseRelease(submit, submit.width/2, submit.height/2)
            compare(answer.count, 0)
            const declineAction = item("decline")
            mousePress(declineAction, declineAction.width/2, declineAction.height/2)
            verify(declineAction.pressed)
            home.incoming = [first]
            mouseRelease(declineAction, declineAction.width/2, declineAction.height/2)
            compare(answer.count, 0)
            click("submit")
            compare(Array.from(answer.signalArguments[0]), ["one","A",true,false,""])
            home.incoming = [second]
            compare(item("sessionPin").text, second.pin)
            verify(!submit.visible)
            keyClick(Qt.Key_Escape)
            compare(Array.from(answer.signalArguments[1]), ["two","B",false,false,""])
            home.incoming = [Object.assign({}, first, {joining:true, certificate:"D"})]
            waitForRendering(submit)
            click("submit")
            compare(Array.from(answer.signalArguments[2]), ["one","D",true,true,""])
            home.incoming = []
            compare(item("sessionPin").text, "")

            click("play-one")
            home.challenge = "ask"
            tryCompare(item("decline"), "activeFocus", true)
            verify(!field.visible && !submit.visible)
            click("decline")
            compare(stop.count, 1)
            home.challenge = "pin"
            tryCompare(field, "activeFocus", true)
            field.text = "123"
            verify(!submit.enabled)
            field.text = second.pin
            keyClick(Qt.Key_Return)
            compare(credential.signalArguments[0][0], second.pin)
            compare(field.text, "")
            home.credentialRejected = true
            verify(item("credentialError").visible)
            field.text = "123"
            home.incoming = [first]
            compare(field.text, "")
            verify(!field.visible && !item("credentialError").visible)
            verify(item("decline").activeFocus)
            field.accepted()
            compare(answer.count, 3)
            compare(credential.count, 1)
            home.incoming = []
            tryCompare(field, "activeFocus", true)
            compare(field.text, "")
            home.challenge = "password"
            compare(field.text, "")
            field.text = "sample"
            verify(submit.enabled)
            waitForRendering(submit)
            click("submit")
            compare(credential.signalArguments[1][0], "sample")
            compare(field.text, "")
            field.text = "unsent"
            home.watching = "one"
            home.busy = false
            compare(field.text, "")
            verify(!item("accessPrompt").visible)
            home.Window.window.hide()
            tryCompare(home, "launcherVisible", false)
            home.incoming = [first]
            verify(!item("accessPrompt").visible)
            home.Window.window.showNormal()
            tryCompare(item("accessPrompt"), "visible", true)
            verify(!field.visible)
            home.incoming = []
            home.watching = ""
        }
        function test_userHive() {
            home.animationsEnabled = false
            home.errorText = ""
            home.computers = peers
            home.width = 1360; home.height = 850
            const open = {self:"here", mode:"open", password:false, join:"instant", admins:[], choices:[], conflict:false, canManage:true}
            const locked = Object.assign({}, open, { mode:"restricted", admins:["here","one"], password:true, join:"password"})
            verify(!item("myHive").visible)
            home.hive = open
            waitForPolish(home.Window.window)
            click("myHive")
            compare(home.panel, "hive")
            shot("hive")
            const box = item("hiveDialog")
            const method = item("hiveMethod")
            const password = item("currentHivePassword")
            const replacement = item("newHivePassword")
            const confirm = item("confirmHive")
            function show(id) {
                click(id)
                tryCompare(box, "opened", true)
                waitForPolish(home.Window.window)
                verify(item("cancelHive").activeFocus)
            }
            function submit(expected) {
                verify(confirm.enabled, expected.op + " from " + box.operation + ", open: " + box.opened + ", available: " + box.available)
                waitForRendering(confirm)
                click("confirmHive")
                tryCompare(box, "visible", false)
                compare(hiveCommand.count, 1)
                compare(hiveCommand.signalArguments[0][0], expected)
                hiveCommand.clear()
                compare(password.text, "")
                compare(replacement.text, "")
            }
            show("copyHive")
            submit({op:"copy", password:""})
            show("replaceHive")
            keyClick(Qt.Key_Escape)
            compare(hiveCommand.count, 0)
            show("replaceHive")
            submit({op:"replace", password:""})
            verify(!item("remove-here").visible)
            click("remove-one")
            verify(item("confirmRemove-one").visible && !box.visible)
            click("remove-one")
            verify(!item("confirmRemove-one").visible)
            click("remove-one")
            home.computers = [peers[1]]
            verify(!item("confirmRemove-two").visible)
            compare(hiveCommand.count, 0)
            home.computers = peers
            waitForRendering(home)
            home.hive = Object.assign({}, open, {revision:"r1"})
            click("remove-two")
            home.hive = Object.assign({}, open, {revision:"r2"})
            verify(!item("confirmRemove-two").visible)
            click("remove-two")
            shot("hive-remove")
            click("confirmRemove-two")
            compare(hiveCommand.count, 1)
            compare(hiveCommand.signalArguments[0][0], {op:"remove", id:"two", password:"", revision:"r2"})
            hiveCommand.clear()
            home.hive = open
            show("management")
            mouseClick(method)
            tryCompare(method.popup, "opened", true)
            mouseClick(home, 5, 5)
            tryCompare(method.popup, "visible", false)
            verify(box.opened)
            mouseClick(method)
            tryCompare(method.popup, "opened", true)
            keyClick(Qt.Key_Escape)
            tryCompare(method.popup, "visible", false)
            verify(box.opened)
            method.currentIndex = 1
            verify(!confirm.enabled && !password.visible)
            compare(replacement.echoMode, TextInput.Password)
            replacement.text = "new"
            submit({op:"configure",management:"protected", admins:[],managementPassword:"new",
                    join:"instant",joinPassword:null,password:""})
            show("management")
            method.currentIndex = 2
            waitForRendering(method)
            grabImage(home.Window.window.contentItem).save("hiveAdmins.png")
            verify(item("admin-here").on && !item("admin-here").enabled)
            click("admin-one")
            click("requireHivePassword")
            verify(!confirm.enabled)
            replacement.text = "new"
            submit({op:"configure",management:"restricted",admins:["here","one"],managementPassword:"new",
                    join:"instant",joinPassword:null,password:""})
            home.hive = locked
            show("remove-two")
            verify(!confirm.enabled && password.visible)
            password.text = "current"
            submit({op:"remove", id:"two", password:"current"})
            show("management")
            verify(!confirm.enabled)
            compare(password.echoMode, TextInput.Password)
            password.text = "current"
            click("admin-two")
            submit({op:"configure",management:"restricted",admins:["here","one","two"],managementPassword:null,
                    join:"password",joinPassword:null,password:"current"})
            show("management")
            method.currentIndex = 0
            password.text = "current"
            submit({op:"configure",management:"open",admins:[],managementPassword:"",
                    join:"password",joinPassword:null,password:"current"})
            item("joining").activated(2)
            tryCompare(box, "opened", true)
            password.text = "current"
            replacement.text = "changed"
            submit({op:"configure",management:"restricted",admins:["here","one"],managementPassword:null,
                    join:"password",joinPassword:"changed",password:"current"})
            item("joining").activated(1)
            tryCompare(box, "opened", true)
            method.currentIndex = 3
            password.text = "current"
            submit({op:"configure",management:"restricted",admins:["here","one"],managementPassword:null,
                    join:"ask",joinPassword:"",password:"current"})
            show("copyHive")
            password.text = "pending"
            home.incoming = [{id:"one", name:"Studio PC", certificate:"x", rule:"ask"}]
            tryCompare(box, "visible", false)
            compare(password.text, "")
            tryCompare(item("decline"), "activeFocus", true)
            home.incoming = []
            show("copyHive")
            password.text = "pending"
            home.hive = Object.assign({}, locked, {canManage:false,admins:["one"]})
            tryCompare(box, "visible", false)
            verify(!item("copyHive").enabled && !item("management").enabled)
            compare(password.text, "")
            compare(hiveCommand.count, 0)

            const left = {id:"left",mode:"restricted",admins:["here"],password:true,join:"block"}
            const right = {id:"right",mode:"restricted",admins:["one"],password:false,join:"ask"}
            home.hive = Object.assign({}, open, {conflict:true,canManage:false,choices:[left,right]})
            shot("hive-conflict")
            show("choose-right")
            compare(method.count, 1)
            verify(!confirm.enabled)
            password.text = "current"
            submit({op:"endorse",branch:"left",target:"right",password:"current"})
            home.hive = Object.assign({}, open, {conflict:true,canManage:false,choices:[right]})
            verify(!item("choose-right").enabled)
            home.hive = Object.assign({}, open, {conflict:true,canManage:false,root:"old",revision:"rev"})
            show("freshHive")
            shot("leave-hive")
            submit({op:"startFresh",root:"old",revision:"rev",password:""})
            home.hive = null
            compare(home.panel, "")
        }
    }
}
