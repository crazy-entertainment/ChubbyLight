import QtQuick
import QtQuick.Controls.Basic as C
import QtMultimedia as Media

// The launcher's part of the feature "Messenger": a page with one conversation for each PC. The feature's own program keeps the messages
// and brings them over, see Messenger.cpp.
QtObject {
    id: messenger
    property var home
    readonly property string name: "Messenger"
    readonly property string title: qsTr("Messages")
    readonly property string icon: "\ue8bd"
    readonly property var permission: home?.channels?.permissions?.[name] ?? ({refused:[], stopped:false})

    // Phones as well. Nobody can call them, so they fetch what waits, see Guest::fetch in Messenger.cpp.
    readonly property var others: home?.computers || []
    property var all
    property var refused: ({})  // Why a PC took nothing the last time.
    property string peer
    function messagesOf(id) { return all?.[id] || [] }
    function unseen(id) { return messagesOf(id).filter(m => !m.mine && !m.seen) }
    function waits(id) { return messagesOf(id).some(m => (m.mine && m.state === "waiting") || (m.pendingRead && m.receipts === "push")) }
    readonly property int news: others.reduce((sum, pc) => sum + unseen(pc.id).length, 0)
    // Whoever wrote something new comes first, then whoever was in touch last.
    readonly property var entries: others.map(pc => ({id:pc.id, text:pc.name, active:pc.online, count:unseen(pc.id).length, last:messagesOf(pc.id).slice(-1)[0]?.time || 0}))
        .sort((a, b) => !!b.count - !!a.count || b.last - a.last || !!b.active - !!a.active || a.text.localeCompare(b.text))
    readonly property string chosen: peer
    function choose(id) { peer = id }
    // The other PC is there, so it should have gone by now.
    readonly property bool overdue: others.some(pc => pc.online && waits(pc.id))
    readonly property bool shown: home?.ownPage === messenger
    readonly property bool open: shown && !!home?.launcherVisible
    // The next time it begins with whoever is on top then, unless the bubble leads to someone.
    onShownChanged: if (!shown) peer = ""

    function act(wish) { home.featureRequested(name, JSON.stringify(wish)) }
    property string recordingFor: ""
    property string ending: ""
    property int recorded: 0
    property var levels: []
    readonly property bool recording: !!recordingFor && !ending
    function record() {
        if (!open || !peer || recordingFor) return
        playing = ""
        recorded = 0
        levels = []
        recordingFor = peer
        home.featureSession(name, peer, false)
    }
    function interrupt() { finishRecording(false) }
    function finishRecording(send) {
        if (!recording) return
        const keep = send && open && peer === recordingFor && recorded >= 500
        ending = keep ? "send" : "cancel"
        home.featureSession(name, "", keep)
    }
    function sessionEvent(line) {
        if (!line) {
            if (ending !== "cancel" && ending !== "saved")
                home.errorText = ending === "send" ? qsTr("Could not save the voice note.") : qsTr("Microphone unavailable. Check your input device and microphone permissions.")
            recordingFor = ""
            ending = ""
            return
        }
        const event = JSON.parse(line)
        if (event.saved) {
            ending = "saved"
            look()
            deliver()
        } else if (recording) {
            recorded = event.ms
            levels = levels.slice(-255).concat(event.peak)
        }
    }
    function look() { home.featureRequested(name, "--show") }
    function deliver() { home.featureRequested(name, "--deliver") }
    property string fileRequest: ""
    function chooseFiles() {
        if (!peer || fileRequest) return
        fileRequest = JSON.stringify({to:peer, pick:true})
        home.featureRequested(name, fileRequest)
    }
    function done(text, request) {
        if (fileRequest && request === fileRequest) fileRequest = ""
        let answer
        try { answer = JSON.parse(text) } catch (error) { return }
        if (answer.wave) {
            if (waveQueue[0]?.wave === answer.wave && waveQueue[0].to === answer.to) finishWave(answer.audio)
            return
        }
        if (answer.ticket !== undefined) {
            if (answer.ticket === ticket) finishPreview(answer.card)
            return
        }
        if (answer.poster) {
            if (answer.to === peer) poster = answer
            if (answer.to === speaker?.id && answer.poster === previewFile?.id) popupPoster = answer
            return
        }
        if (answer.refused) refused = answer.refused
        const before = all
        all = answer.messages
        if (talks.length && !unseen(talks[0].id).length && !lines.some(m => m.mine)) dismiss()  // Read elsewhere.
        for (const pc of others) {
            if (open && peer === pc.id) continue
            const unread = unseen(pc.id)
            if (!unread.length) continue
            // A burst of new messages must not rescan the history for every unread item.
            const known = new Set((before?.[pc.id] || []).map(m => m.id))
            const first = unread.find(m => !known.has(m.id))
            if (first) announce(pc.id, first.id)
        }
        read()
        // The program itself takes care that each PC has only one delivery at a time.
        if (answer.after === "wish" && overdue) deliver()
    }
    function stateOf(message, pc) {
        if (message.state === "sent") return message.read ? qsTr("Read") : qsTr("Delivered")
        if (message.state === "partly") return qsTr("Arrived, but some files couldn’t be read")
        if (message.state === "blocked") return qsTr("Blocked by %1").arg(pc?.name || qsTr("the recipient"))
        if (message.state === "gone") return qsTr("The file is no longer there")
        if (message.state === "failed") return qsTr("Couldn’t be sent")
        if (message.transferred !== undefined) {
            if (message.total > 0) return qsTr("Sending · %1%").arg(Math.min(100, Math.floor(100 * message.transferred / message.total)))
            return qsTr("Sending · %1").arg(Qt.locale().formattedDataSize(message.transferred))
        }
        if (pc?.phone) return !receiveMode(pc.id) ? qsTr("Blocked here for %1").arg(pc.name) : qsTr("Waiting for ChubbyLight to open on %1").arg(pc.name)
        if (!pc?.online) return qsTr("Waiting for %1").arg(pc?.name || "")
        const reason = refused[pc.id]
        return reason === "permission" || reason === "stopped" ? qsTr("Blocked by %1").arg(pc.name)
            : reason === "missing" ? qsTr("Messenger isn’t installed on %1").arg(pc.name) : message.file ? qsTr("Queued") : qsTr("Sending…")
    }
    // The way of a file from the page to the program. Windows limits how much goes at once.
    function sendFiles(urls) {
        sendPaths(peer, urls.map(url => {
            const text = url.toString()
            return decodeURIComponent(text.startsWith("file:///") ? text.slice(8) : text.replace(/^file:/, ""))
        }))
    }
    function sendPaths(to, paths) {
        let some = [], size = 0
        for (const path of paths) {
            if (some.length && size + path.length > 8000) { act({to, files:some}); some = []; size = 0 }
            some.push(path)
            size += path.length + 4
        }
        if (some.length) act({to, files:some})
    }
    readonly property string fileMenuKey: "sendFromExplorer"
    // The temporary choice never replaces a saved preference.
    readonly property var notifications: {
        try { return JSON.parse(home?.choices.messageNotifications || "{}") || {} }
        catch (error) { return {} }
    }
    readonly property bool autoWebPreviews: !!home?.choice("autoWebPreviews")
    readonly property var savedChoices: ({autoWebPreviews, [fileMenuKey]:!!home?.choice(fileMenuKey), messageNotifications:JSON.stringify(notifications)})
    property var quiet: ({})
    function setting(id) { return quiet[id] ? "session" : notifications[id] || (id ? "global" : "on") }
    function enabledFor(id) {
        const mode = setting(id)
        return mode === "on" || (mode === "global" && setting("") === "on")
    }
    function change(id, mode) {
        quiet = Object.assign({}, quiet, {[id]:mode === "session"})
        if (mode !== "session") {
            const next = Object.assign({}, notifications, {[id]:mode})
            if (mode === "global") delete next[id]
            home.choices = Object.assign({}, home.choices, {messageNotifications:JSON.stringify(next)})
        }
        if (talks.length && !enabledFor(talks[0].id)) dismiss()
    }
    readonly property var styles: [qsTr("Classic"), qsTr("Modern"), qsTr("Windows XP")]
    function styleOf(id) { return notifications["style-" + id] ?? notifications["style-"] ?? 0 }
    function setStyle(id, value) {
        const next = Object.assign({}, notifications)
        if (value < 0) delete next["style-" + id]
        else next["style-" + id] = value
        home.choices = Object.assign({}, home.choices, {messageNotifications:JSON.stringify(next)})
    }
    readonly property string fileAction: home?.choice(fileMenuKey) ? qsTr("Send through ChubbyLight") : ""
    function fileRecipientName(pc) {
        const name = pc.name || qsTr("Unnamed device")
        return others.some(other => other.id !== pc.id && other.name === pc.name)
            ? qsTr("%1 · %2").arg(name).arg(pc.id.slice(0,8)) : name
    }
    readonly property var fileRecipients: others.filter(pc => !!pc.id).map(pc => ({id:pc.id, name:fileRecipientName(pc), online:!!pc.online}))
        .sort((a,b) => a.name.localeCompare(b.name) || a.id.localeCompare(b.id))
    property var pendingFiles: ({})
    function offer(paths, to) {
        if (!fileAction || !to || !paths.length || !others.some(pc => pc.id === to)) return false
        // Explorer starts a process per selected item. Keep simultaneous sends separate.
        pendingFiles[to] = Array.from(new Set((pendingFiles[to] || []).concat(Array.from(paths))))
        if (!settle.running) settle.start()
        return true
    }
    onFileActionChanged: if (!fileAction && settle) {
        settle.stop()
        pendingFiles = {}
    }
    property Timer settle: Timer {
        interval: 180
        onTriggered: {
            const pending = messenger.pendingFiles
            messenger.pendingFiles = {}
            for (const to of Object.keys(pending))
                if (messenger.fileAction && messenger.others.some(pc => pc.id === to)) messenger.sendPaths(to, pending[to])
        }
    }
    // Keep message text plain. Never contact a website simply because a message arrived.
    function webLinks(text) {
        return (text || "").match(/\bhttps?:\/\/[a-z0-9.-]+(?::\d+)?(?:[/?#][^\s<>"\\]*)?(?=\s|$)/gi) || []
    }
    function linkedText(text, links) {
        function escape(s) {
            return s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;").replace(/\n/g, "<br>")
        }
        let out = "", start = 0
        links.forEach((link, i) => {
            const pos = text.indexOf(link, start)
            out += escape(text.slice(start, pos)) + '<a href="' + i + '">' + escape(link) + '</a>'
            start = pos + link.length
        })
        return out + escape(text.slice(start))
    }

    function previewFor(link) {
        const id = videoId(link)
        return id ? videos["v-" + id] : pages[link]
    }

    // Only the open conversation requests previews. One helper at a time, no URLs on the command line.
    property var pages: ({})
    property var queue: []
    property int ticket: 0
    property Timer deadline: Timer { interval: 13000; onTriggered: messenger.finishPreview(null) }
    function clearPreviews() {
        ++ticket
        deadline.stop()
        queue = []
        pages = ({})
    }
    function loadPage(message, link) {
        if (!open || !peer || !message.id || pages[link] !== undefined || queue.some(item => item.link === link)) return
        if (queue.length >= 12) return
        queue.push({link, to:peer, web:message.id, start:message.text.indexOf(link), length:link.length})
        pages = Object.assign({}, pages, {[link]:false})
        if (queue.length === 1) nextPreview()
    }
    function nextPreview() {
        if (!queue.length) return
        const {to, web, start, length} = queue[0]
        deadline.restart()
        act({to, web, start, length, ticket:++ticket})
    }
    function finishPreview(card) {
        deadline.stop()
        if (!queue.length) return
        const link = queue.shift().link
        const updated = Object.assign({}, pages, {[link]:card || null})
        const images = Object.keys(updated).filter(key => updated[key]?.image)
        if (images.length > 16) updated[images[0]] = null
        pages = updated
        nextPreview()
    }
    function videoId(link) {
        const match = /^https?:\/\/(?:youtu\.be\/|(?:(?:www|m|music)\.)?youtube\.com\/(?:watch\?(?:[^&#]*&)*v=|(?:shorts|live|embed)\/))([a-z0-9_-]{11})(?:[?&#/]|$)/i.exec(link)
        return match?.[1] || ""
    }
    // Only send the video ID to YouTube. Ignore the supplied HTML and remote image URLs.
    property var videos: ({})
    function loadVideo(id) {
        if (!id || !open || videos["v-" + id] !== undefined) return
        const key = "v-" + id
        if (Object.keys(videos).length >= 100) videos = ({})
        videos[key] = null
        const request = new XMLHttpRequest()
        request.open("GET", "https://www.youtube.com/oembed?format=json&url=https%3A%2F%2Fwww.youtube.com%2Fwatch%3Fv%3D" + id)
        request.onreadystatechange = function() {
            if (request.readyState !== XMLHttpRequest.DONE || request.status !== 200 || !messenger.open) return
            try {
                const data = JSON.parse(request.responseText)
                if (typeof data.title !== "string" || !data.title) return
                const preview = {title:data.title.slice(0, 300), author:String(data.author_name || "").slice(0, 100),
                                 image:"https://i.ytimg.com/vi/" + id + "/hqdefault.jpg"}
                messenger.videos = Object.assign({}, messenger.videos, {[key]:preview})
            } catch (error) {} // The original link still works.
        }
        request.send()
    }
    function localFile(message, pattern) {
        const path = (message.path || "").replace(/\\/g, "/")
        if (!message.file || message.folder || !pattern.test(path)) return ""
        return "file:///" + path.slice(0,3) + path.slice(3).split("/").map(encodeURIComponent).join("/")
    }
    function localPhoto(message) { return localFile(message, /^[a-z]:\/[^:]+\.(png|jpe?g|webp)$/i) }
    function read() {
        if (!open || !peer) return
        const ids = unseen(peer).map(m => m.id)
        if (ids.length) act({to:peer, seen:ids})
    }
    onOpenChanged: {
        if (!open) { finishRecording(false); clearWaves(); clearPreviews(); videos = ({}); playing = "" }
        read()
    }
    property var poster: null
    onPeerChanged: { finishRecording(false); clearWaves(); clearPreviews(); poster = null; playing = ""; read() }
    property string playing: ""
    property real voiceRate: 1
    property var popupPoster: null
    // The helper decodes one visible local attachment at a time. Never send file paths to it.
    property var waves: ({})
    property var waveQueue: []
    property Timer waveTimeout: Timer { interval: 11500; onTriggered: messenger.finishWave(null) }
    function requestWave(message) {
        if (!open || !peer || !message.id || waves[message.id] !== undefined || waveQueue.some(w => w.wave === message.id)) return
        waveQueue.push({to:peer, wave:message.id})
        if (waveQueue.length === 1) nextWave()
    }
    function nextWave() {
        waveTimeout.restart()
        act(waveQueue[0])
    }
    function finishWave(data) {
        waveTimeout.stop()
        const next = waveQueue.shift()
        if (!next) return
        waves = Object.assign({}, waves, {[next.wave]: data || {}})
        if (waveQueue.length) nextWave()
    }
    function clearWaves() {
        waveTimeout.stop()
        waveQueue = []
        waves = ({})
    }
    function rows(messages) {
        const result = []
        for (let i = 0; i < messages.length;) {
            const start = messages[i], count = start.tiles?.length || 0
            if (count > 1 && count <= 5 && i + count <= messages.length) {
                const photos = messages.slice(i, i + count)
                if (photos.every(m => localPhoto(m) && m.batch === start.batch && m.mine === start.mine)) {
                    result.push(Object.assign({}, photos[count-1], {photos, tiles:start.tiles}))
                    i += count
                    continue
                }
            }
            result.push(start)
            ++i
        }
        return result
    }
    function mediaSource(message) {
        return localFile(message, /^[a-z]:\/[^:]+\.(mp4|mov|webm|mkv|avi|m4v|mp3|wav|m4a|aac|flac|ogg|opus)$/i)
    }
    function durationText(ms) {
        const seconds = Math.max(0, Math.floor(ms / 1000))
        return Math.floor(seconds / 60) + ":" + String(seconds % 60).padStart(2,"0")
    }
    readonly property var previewFile: lines.slice().reverse().find(m => !m.mine && (localPhoto(m) || (mediaSource(m) && /\.(mp4|mov|webm|mkv|avi)$/i.test(m.file))))
    readonly property var bubblePreview: {
        const m = previewFile
        if (!m) return null
        const picture = localPhoto(m)
        if (picture) return {id:m.id,source:picture}
        return popupPoster?.to === speaker?.id && popupPoster?.poster === m.id && popupPoster.image ?
            {id:m.id,source:popupPoster.image,video:true} : null
    }

    // A speech bubble over the icon in the taskbar, as Windows XP had them. It takes no keyboard away until someone clicks into it.
    // One conversation at a time, so nobody gets an answer meant for someone else: the PC, and the message the bubble begins with.
    property var talks: []
    readonly property var speaker: others.find(pc => pc.id === talks[0]?.id)
    readonly property var lines: {
        const messages = messagesOf(speaker?.id)
        return messages.slice(Math.max(0, messages.findIndex(m => m.id === talks[0]?.from))).slice(-4)
    }
    function announce(id, from) {
        if (!enabledFor(id)) return
        if (!talks.some(talk => talk.id === id)) talks = talks.concat([{id, from}])
        if (talks[0].id === id) appear()
    }
    function appear() {
        home.lookAround()
        // It comes back after the game, the film or the presentation, and when the PC is unlocked.
        if (home.undisturbed) {
            bubble.visible = false
            leave.stop()
            return later.restart()
        }
        if (!bubble.visible) bubble.contentItem.opacity = 0
        bubble.place()
        bubble.visible = true
        bubble.fadeTo(1)
        if (previewFile && !localPhoto(previewFile) && popupPoster?.poster !== previewFile.id)
            act({to:speaker.id, poster:previewFile.id})
        later.stop()
        leave.restart()
    }
    function dismiss() {
        if (bubble.fade.running && bubble.fade.to === 0) return
        leave.stop()
        later.stop()
        if (bubble.visible && home.animationsEnabled && bubble.contentItem.opacity > 0) bubble.fadeTo(0)
        else nextTalk()
    }
    function nextTalk() {
        bubble.visible = false
        bubble.draft.clear()
        leave.stop()
        talks = talks.slice(1).filter(talk => enabledFor(talk.id) && unseen(talk.id).length)
        if (talks.length) appear()
    }
    function answer(text) {
        if (!speaker || !text) return false
        // What didn't fit into the bubble stays new.
        const wish = {to:speaker.id, text}
        const ids = lines.filter(m => !m.mine && !m.seen).map(m => m.id)
        if (ids.length) wish.seen = ids
        act(wish)
        leave.restart()
        return true
    }
    property Timer later: Timer { interval: 5000; onTriggered: if (messenger.talks.length) messenger.appear() }
    property Timer leave: Timer {
        interval: 15000
        onTriggered: {
            messenger.home.lookAround()
            if (bubble.busy) restart()
            // What nobody has answered stays for whoever comes back to the PC.
            else if (messenger.unseen(messenger.talks[0]?.id).length && (messenger.home.undisturbed || messenger.home.idle >= interval)) messenger.appear()
            else messenger.dismiss()
        }
    }
    property Window bubble: Balloon {
        objectName: "bubble"
        sourcePage: messenger
        home: messenger.home
        theme: messenger.styleOf(messenger.speaker?.id || "")
        sender: messenger.speaker?.name || ""
        messages: messenger.lines
        onDismissed: messenger.dismiss()
        onOpened: messenger.openTalk()
        onFaded: messenger.nextTalk()
    }
    signal showChatSettings(string id)
    function openTalk(settings = false, attachment = "") {
        if (!talks.length) return
        peer = talks[0].id
        home.panel = "page " + name
        home.revealRequested()
        if (settings) Qt.callLater(showChatSettings, peer)
        if (attachment && bubblePreview?.video && attachment === previewFile?.id) {
            poster = popupPoster
            playing = attachment
        }
        dismiss()
    }

    // The log of this PC says when something has arrived.
    readonly property string latest: JSON.stringify((home?.channels?.entries || []).filter(e => e.feature === name).pop()?.time || 0)
    onLatestChanged: if (home) look()
    onHomeChanged: if (home) look()
    property Timer again: Timer { interval: 10000; repeat: true; running: messenger.overdue; onTriggered: messenger.deliver() }
    // A large file takes a while, and others may follow it.
    property Timer watch: Timer { interval: 1000; repeat: true; running: messenger.open && messenger.waits(messenger.peer); onTriggered: messenger.look() }

    readonly property Component page: Component {
        Item {
            id: page
            readonly property var pcs: messenger.others
            readonly property var pc: pcs.find(pc => pc.id === messenger.peer)
            readonly property var messages: messenger.rows(messenger.messagesOf(messenger.peer))
            TextEdit {
                id: linkCopy
                visible: false
                textFormat: TextEdit.PlainText
                function copyUrl(url) { text = url; selectAll(); copy(); clear() }
            }
            C.Menu {
                id: linkMenu
                property string url
                implicitWidth: Math.max(132, copyItem.implicitWidth + leftPadding + rightPadding)
                background: Rectangle { color: "#282936"; border.color: "#474858"; radius: 8 }
                C.MenuItem {
                    id: copyItem
                    objectName: "copyLink"
                    text: qsTr("Copy link")
                    implicitHeight: Math.max(36, contentItem.implicitHeight + verticalPadding * 2)
                    contentItem: Label { text: copyItem.text; leftPadding: 8 }
                    background: Rectangle { radius: 8; color: parent.highlighted ? "#453a65" : "transparent" }
                    onTriggered: linkCopy.copyUrl(linkMenu.url)
                }
            }
            // Never carry an unsent reply over to a different recipient.
            property string recipient: messenger.peer
            onPcChanged: if (!pc) { chatSettings.close(); messenger.finishRecording(false) }
            Component.onDestruction: messenger.finishRecording(false)
            onRecipientChanged: { chatSettings.close(); enlarged.close(); field.clear(); list.resetChat() }
            Component.onCompleted: if (!pc && messenger.entries.length) messenger.peer = messenger.entries[0].id
            function send() {
                if (!pc || !field.text.trim()) return
                messenger.act({to:pc.id, text:field.text.trim()})
                field.clear()
            }
            Dialog {
                id: enlarged
                objectName: "photoPreview"
                parent: messenger.home
                width: parent.width - 80; height: parent.height - 80
                property var photos: []
                property int current: 0
                function show(files, selected) {
                    photos = files
                    current = selected
                    open()
                }
                function step(delta) { current = (current + delta + photos.length) % photos.length }
                onClosed: photos = []
                contentItem: Image {
                    id: fullPhoto
                    source: enlarged.photos[enlarged.current] ? messenger.localPhoto(enlarged.photos[enlarged.current]) : ""
                    focus: true
                    Keys.onLeftPressed: if (enlarged.photos.length) enlarged.step(-1)
                    Keys.onRightPressed: if (enlarged.photos.length) enlarged.step(1)
                    Label { anchors.centerIn: parent; visible: fullPhoto.status === Image.Error; text: qsTr("Photo unavailable.") }
                    Row {
                        visible: enlarged.photos.length > 1
                        anchors.horizontalCenter: parent.horizontalCenter; anchors.bottom: parent.bottom
                        spacing: 8
                        Action { text: "‹"; Accessible.name: qsTr("Previous photo"); width: 44; onClicked: enlarged.step(-1) }
                        Rectangle {
                            width: 78; height: 44; radius: 12; color: "#da1b1c25"
                            Label { anchors.centerIn: parent; text: qsTr("%1 of %2").arg(enlarged.current+1).arg(enlarged.photos.length) }
                        }
                        Action { text: "›"; objectName: "nextPhoto"; Accessible.name: qsTr("Next photo"); width: 44; onClicked: enlarged.step(1) }
                    }
                    asynchronous: true; autoTransform: true
                    sourceSize: Qt.size(enlarged.width, enlarged.height)
                    fillMode: Image.PreserveAspectFit
                    TapHandler { onTapped: point => { if (point.position.y < fullPhoto.height - 56) enlarged.close() } }
                    Action {
                        anchors.right: parent.right
                        text: qsTr("Close")
                        onClicked: enlarged.close()
                    }
                }
            }
            Press {
                id: settingsButton
                objectName: "chatSettings"
                visible: !!page.pc
                anchors.right: parent.right
                y: 54; width: 42; height: 42
                text: qsTr("Chat settings")
                C.ToolTip.visible: hovered || visualFocus
                C.ToolTip.delay: 450; C.ToolTip.text: text
                onClicked: chatSettings.visible ? chatSettings.close() : chatSettings.open()
                background: Rectangle {
                    radius: 12
                    color: settingsButton.hovered ? "#303140" : "#1b1c25"
                    border.color: settingsButton.hovered ? "#59566c" : "#30313d"
                }
                contentItem: Label {
                    text: "\ue713"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 19
                    color: settingsButton.hovered ? "#d5caff" : "#c4c4d4"
                    horizontalAlignment: Text.AlignHCenter
                }
            }
            Connections {
                target: messenger
                function onShowChatSettings(id) { if (page.pc?.id === id) chatSettings.open() }
            }
            component ChatChoice: Item {
                id: choice
                required property string title
                required property var options
                required property int current
                signal picked(int index)
                implicitWidth: caption.implicitWidth + 12 + optionsRow.implicitWidth + 6
                width: parent.width; height: 38
                Label { id: caption; text: choice.title; height: parent.height; font.weight: 600; font.pixelSize: 14 }
                Rectangle {
                    anchors.right: parent.right
                    width: optionsRow.implicitWidth + 6; height: 38; radius: 10; color: "#14151e"
                    Row {
                        id: optionsRow
                        x: 3; y: 3; height: 32
                        Repeater {
                            model: choice.options
                            Press {
                                id: option
                                required property string modelData
                                required property int index
                                objectName: choice.objectName + "-" + index
                                width: Math.ceil(contentItem.implicitWidth) + 16; height: parent.height
                                text: modelData
                                Accessible.name: choice.title + " · " + text
                                Accessible.role: Accessible.RadioButton
                                Accessible.checked: choice.current === index
                                onClicked: choice.picked(index)
                                background: Rectangle {
                                    radius: 9
                                    color: option.Accessible.checked ? "#42395f" : option.hovered ? "#282936" : "transparent"
                                }
                                contentItem: Label {
                                    text: option.text; font.pixelSize: 13; font.weight: 550
                                    horizontalAlignment: Text.AlignHCenter
                                    color: option.Accessible.checked ? "#e4dcff" : "#c2c3d2"
                                }
                            }
                        }
                    }
                }
            }
            C.Popup {
                id: chatSettings
                objectName: "chatSettingsDialog"
                parent: settingsButton
                width: Math.ceil(Math.max(notificationRow.implicitWidth, styleRow.implicitWidth)) + leftPadding + rightPadding
                x: settingsButton.width - width; y: settingsButton.height + 8
                padding: 12; margins: 8
                focus: true; modal: false
                closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnPressOutsideParent
                background: Rectangle { color: "#20212c"; radius: 16; border.color: "#484956" }
                enter: Transition {
                    NumberAnimation { property: "opacity"; from: 0; to: 1; duration: Look.speed }
                    NumberAnimation { property: "scale"; from: 0.96; to: 1; duration: Look.speed; easing.type: Easing.OutCubic }
                }
                transformOrigin: C.Popup.TopRight
                contentItem: Column {
                    spacing: 10
                    Item {
                        width: parent.width; height: 36
                        Label { width: parent.width - 46; height: 36; text: page.pc?.name || ""; font.pixelSize: 18; font.weight: 650 }
                        Action {
                            objectName: "closeChatSettings"
                            anchors.right: parent.right
                            width: 36; height: 36
                            text: "×"; Accessible.name: qsTr("Close")
                            onClicked: chatSettings.close()
                        }
                    }
                    ChatChoice {
                        id: notificationRow
                        objectName: "chatNotifications"
                        title: qsTr("Notifications")
                        readonly property var modes: ["global","on","session","off"]
                        options: [qsTr("Default (%1)").arg(messenger.setting("") === "on" ? qsTr("On") : qsTr("Muted")),
                                  qsTr("On"), qsTr("Mute till exit"), qsTr("Off")]
                        current: modes.indexOf(messenger.setting(page.recipient))
                        onPicked: i => { if (page.pc) messenger.change(page.pc.id, modes[i]) }
                    }
                    ChatChoice {
                        id: styleRow
                        objectName: "chatStyle"
                        title: qsTr("Style")
                        options: [qsTr("Default")].concat(messenger.styles)
                        current: (messenger.notifications["style-" + page.recipient] ?? -1) + 1
                        onPicked: i => { if (page.pc) messenger.setStyle(page.pc.id, i - 1) }
                    }
                    Item {
                        width: parent.width; height: sample.height
                        Loader {
                            id: sample
                            active: chatSettings.visible
                            anchors.centerIn: parent
                            readonly property int styleIndex: messenger.styleOf(page.recipient)
                            sourceComponent: Notice {
                                objectName: "chatPreview"
                                enabled: false; Accessible.ignored: true
                                preview: true; theme: sample.styleIndex
                                stackWidth: chatSettings.availableWidth
                                sender: page.pc?.name || ""
                                messages: [{text:qsTr("Look at this photo.")},{file:"Sunset.jpg"}]
                            }
                        }
                    }
                }
            }
            Label { y: 42; width: page.pc ? settingsButton.x - 16 : page.width; height: 43; text: page.pc?.name || messenger.title; font.bold: true; font.pixelSize: 32; font.letterSpacing: -1 }
            Label { visible: !!page.pc; width: page.pc ? settingsButton.x - 16 : page.width; y: 88; text: page.pc?.phone ? qsTr("Phone") : page.pc?.online ? qsTr("Online") : qsTr("Offline · Messages will send automatically when online"); color: "#b9bbcc" }
            Label {
                visible: !page.pcs.length
                y: 110; color: "#b9bbcc"
                text: qsTr("Choose “Add device” on “My Hive” to write to another PC or your phone.")
            }
            Rectangle {
                visible: !!page.pc
                y: 122
                width: page.width; height: page.height - y - 32
                color: "#1b1c25"; radius: 16; border.color: drop.containsDrag ? "#bbabff" : "#30313d"
                Label {
                    anchors.centerIn: parent
                    visible: !page.messages.length
                    width: parent.width - 60; horizontalAlignment: Text.AlignHCenter; wrapMode: Text.Wrap; color: "#87899f"
                    text: (page.pc?.phone ? qsTr("Write something, or drop files here. They arrive in the downloads of %1.")
                        : qsTr("Write something, or drop files here. They arrive on the desktop of %1.")).arg(page.pc?.name || "")
                    textFormat: Text.PlainText
                }
                ListView {
                    id: list
                    objectName: "messages"
                    x: 20; y: 14; width: parent.width - 40; height: parent.height - 92
                    clip: true; spacing: 4; boundsBehavior: Flickable.StopAtBounds
                    // Position delegates only after their sender and width are known.
                    // Animate one arrival per append, never a delivery receipt or a chat switch.
                    property int previousCount: 0
                    property bool following: true
                    property bool switching: true
                    property real lift: 0
                    function resetChat() {
                        arrival.stop()
                        lift = 0
                        switching = following = true
                        Qt.callLater(settle)
                    }
                    function settle() {
                        const appended = count > previousCount && !switching
                        const outgoing = !!page.messages[count - 1]?.mine
                        const start = contentY
                        if (switching || following || (appended && outgoing)) {
                            forceLayout()
                            positionViewAtEnd()
                            if (Look.animations && appended && count) {
                                arrival.stop()
                                lift = Math.max(14, Math.min(78, contentY - start))
                                arrival.start()
                            }
                            following = true
                        }
                        previousCount = count
                        switching = false
                    }
                    NumberAnimation { id: arrival; target: list; property: "lift"; to: 0; duration: 185; easing.type: Easing.OutCubic }
                    model: page.messages.length
                    Component.onCompleted: resetChat()
                    onCountChanged: Qt.callLater(settle)
                    onHeightChanged: Qt.callLater(settle)
                    onMovementStarted: { arrival.stop(); lift = 0 }
                    onContentYChanged: if (moving || scroll.pressed) following = atYEnd
                    onMovementEnded: following = atYEnd
                    onContentHeightChanged: if (following && !moving) Qt.callLater(settle)
                    C.ScrollBar.vertical: C.ScrollBar { id: scroll }
                    delegate: Item {
                        id: line
                        required property int index
                        readonly property var message: page.messages[index] || ({})
                        readonly property bool mine: !!message.mine
                        readonly property var next: page.messages[index + 1]
                        readonly property string day: Qt.formatDate(new Date(message.time || 0), "ddd, d MMM yyyy")
                        readonly property bool startsDay: !index || day !== Qt.formatDate(new Date(page.messages[index-1]?.time || 0), "ddd, d MMM yyyy")
                        readonly property bool failed: ["gone", "partly", "failed", "blocked"].includes(message.state)
                        readonly property bool grouped: !!next && next.mine === mine && !failed
                            && Math.abs(next.time - message.time) < 300000 && day === Qt.formatDate(new Date(next.time), "ddd, d MMM yyyy")
                        readonly property var links: message.file ? [] : messenger.webLinks(message.text)
                        readonly property bool video: !message.folder && /\.(mp4|mov|webm|mkv|avi|m4v)$/i.test(message.file || "")
                        readonly property string media: messenger.mediaSource(message)
                        readonly property bool voice: !!media && !video
                        readonly property bool playing: !!media && messenger.playing === message.id
                        readonly property string fileType: /\.([a-z0-9]{1,4})$/i.exec(message.file || "")?.[1].toUpperCase() || "FILE"
                        readonly property bool archive: /^(ZIP|RAR|7Z|GZ|TAR|BZ2|XZ|ZST)$/.test(fileType)
                        readonly property bool document: !!message.file && !message.photos && !video && !media && !photo.height
                        readonly property var poster: video && messenger.poster?.poster === message.id ? messenger.poster : null
                        width: Math.max(0, list.width - 10); height: bubble.y + bubble.height + (grouped ? 0 : 24)
                        visible: width > 0 && message.mine !== undefined
                        transform: Translate { y: list.lift }
                        Label {
                            visible: line.startsDay; width: parent.width; height: 40; horizontalAlignment: Text.AlignHCenter
                            font.pixelSize: 12; font.weight: 600; color: "#abaac2"; text: line.day
                        }
                        Rectangle {
                            id: bubble
                            objectName: "messageBubble-" + line.index
                            anchors.right: line.mine ? parent.right : undefined
                            anchors.left: line.mine ? undefined : parent.left
                            y: line.startsDay ? 40 : 0
                            readonly property bool file: !!line.message.file
                            readonly property real fileWidth: line.message.photos ? Math.min(388, line.width * 0.92) : photo.width && !line.playing ? Math.max(152, photo.width) : line.media ? Math.min(364, line.width * 0.8) : Math.min(line.document ? 364 : 248, line.width * 0.8)
                            width: file ? fileWidth : Math.max(words.width, cards.width) + 28
                            readonly property real fileHeight: line.document ? 64 : filename.y + filename.height + 6
                            height: file ? fileHeight + (transfer.visible ? transfer.height + 6 : 0)
                                         : words.y + words.height + 10 + (cards.height ? cards.height + 8 : 0)
                            radius: 15; color: photo.width && !line.playing ? "transparent" : surface
                            readonly property color surface: line.mine ? "#483c6a" : "#2a2b37"
                            Rectangle {
                                visible: photo.width > 0 && !line.playing
                                y: photo.height - radius
                                width: parent.width; height: parent.height - y
                                color: bubble.surface; radius: 12
                            }
                            Item {
                                id: document
                                objectName: "document-" + line.index
                                x: 10; y: 10; width: 44; height: 44; scale: 0.86
                                visible: line.document
                                Canvas {
                                    width: 44; height: 44; anchors.centerIn: parent
                                    property bool directory: !!line.message.folder
                                    onDirectoryChanged: requestPaint()
                                    onPaint: {
                                        const p = getContext("2d")
                                        p.reset()
                                        if (line.message.folder) {
                                            p.fillStyle = "#e2a237"; p.roundedRect(1,7,20,15,3,3); p.fill()
                                            p.fillStyle = "#ffcf63"; p.beginPath(); p.roundedRect(1,12,42,26,4,4); p.fill()
                                            return
                                        }
                                        p.fillStyle = "#f1f0fa"
                                        p.beginPath(); p.moveTo(9,0); p.lineTo(27,0); p.lineTo(39,12); p.lineTo(39,40)
                                        p.quadraticCurveTo(39,44,35,44); p.lineTo(9,44); p.quadraticCurveTo(5,44,5,40)
                                        p.lineTo(5,4); p.quadraticCurveTo(5,0,9,0); p.fill()
                                        p.fillStyle = "#b8b5ce"
                                        p.beginPath(); p.moveTo(27,0); p.lineTo(27,9); p.quadraticCurveTo(27,12,30,12)
                                        p.lineTo(39,12); p.fill()
                                    }
                                }
                                Rectangle {
                                    anchors.centerIn: parent; anchors.verticalCenterOffset: 7
                                    visible: !line.message.folder
                                    width: badge.implicitWidth + 12; height: 18; radius: 4
                                    color: line.fileType === "PDF" ? "#d93e51" : line.archive ? "#986318" : "#6653b0"
                                    Label {
                                        id: badge
                                        anchors.centerIn: parent; text: line.document ? line.fileType : ""
                                        font.pixelSize: 11; font.bold: true; color: "white"
                                    }
                                }
                            }
                            Item {
                                id: album
                                objectName: "album-" + line.index
                                visible: !!line.message.photos
                                width: parent.width
                                readonly property var tiles: line.message.photos ? line.message.tiles : []
                                readonly property var last: tiles[tiles.length - 1]
                                height: last ? Math.round(width * (last[1] + last[3])) : 0
                                Repeater {
                                    model: album.tiles.length
                                    Item {
                                        id: tile
                                        required property int index
                                        readonly property var cell: album.tiles[index] || [0,0,0,0]
                                        readonly property var file: line.message.photos?.[index]
                                        x: Math.round(album.width * cell[0]) + (cell[0] > 0 ? 3 : 0)
                                        y: Math.round(album.width * cell[1]) + (cell[1] > 0 ? 3 : 0)
                                        width: Math.round(album.width * (cell[0]+cell[2])) - x
                                        height: Math.round(album.width * (cell[1]+cell[3])) - y
                                        clip: true
                                        Image {
                                            id: thumb
                                            anchors.fill: parent
                                            asynchronous: true; autoTransform: true
                                            sourceSize: Qt.size(640,640)
                                            fillMode: Image.PreserveAspectCrop
                                            source: tile.file ? messenger.localPhoto(tile.file) : ""
                                        }
                                        Press {
                                            objectName: "tile-" + line.index + "-" + tile.index
                                            anchors.fill: parent
                                            Accessible.name: tile.file?.file || ""
                                            background: Rectangle { color: parent.hovered ? "#20ffffff" : "transparent" }
                                            contentItem: Label {
                                                visible: thumb.status === Image.Error
                                                text: qsTr("Unavailable"); horizontalAlignment: Text.AlignHCenter
                                            }
                                            onClicked: enlarged.show(line.message.photos, tile.index)
                                        }
                                    }
                                }
                            }
                            Image {
                                id: photo
                                objectName: "photo-" + line.index
                                x: (bubble.width - width) / 2
                                visible: !line.playing
                                asynchronous: true; autoTransform: true
                                source: line.message.photos ? "" : line.poster?.image || messenger.localPhoto(line.message)
                                sourceSize: Qt.size(640, 640)
                                readonly property real ratio: implicitHeight > 0 ? implicitWidth / implicitHeight : 0
                                width: status === Image.Ready ? Math.min(308, line.width * 0.75, 320 * ratio) : 0
                                height: width ? width / ratio : 0
                                fillMode: Image.PreserveAspectFit
                                TapHandler {
                                    enabled: !line.video && photo.status === Image.Ready
                                    onTapped: enlarged.show([line.message], 0)
                                }
                                HoverHandler { enabled: !line.video; cursorShape: Qt.PointingHandCursor }
                            }
                            Action {
                                id: previewVideo
                                objectName: "poster-" + line.index
                                visible: line.video && !line.playing && !photo.height
                                x: 12; y: 12; width: parent.width - 24; height: 44
                                text: line.poster && !line.poster.image ? qsTr("Preview unavailable") : qsTr("Show video preview")
                                onClicked: messenger.act({to:messenger.peer, poster:line.message.id})
                            }
                            Press {
                                id: play
                                objectName: "play-" + line.index
                                visible: line.video && !!line.media && !line.playing
                                width: parent.width - 24; height: 40; x: 12
                                y: photo.height ? (photo.height - height) / 2 : line.video ? 62 : 10
                                Accessible.name: qsTr("Play %1").arg(line.message.file || "")
                                background: Rectangle {
                                    anchors.horizontalCenter: parent.horizontalCenter
                                    width: photo.height ? 40 : parent.width
                                    radius: 20; color: play.hovered ? "#8774c9" : "#bf17151f"
                                }
                                contentItem: Label { text: photo.height ? "▶" : qsTr("▶  Play"); horizontalAlignment: Text.AlignHCenter }
                                onClicked: messenger.playing = line.message.id
                            }
                            Loader {
                                id: voice
                                active: line.voice
                                width: parent.width; height: active ? 56 : 0
                                sourceComponent: Item {
                                    id: note
                                    readonly property string noteId: line.message.id || ""
                                    readonly property var wave: messenger.waves[noteId]
                                    readonly property var bars: wave?.peaks || []
                                    readonly property int duration: engine.item?.duration || wave?.duration || 0
                                    readonly property bool running: line.playing && engine.item?.playbackState === Media.MediaPlayer.PlayingState
                                    property int startAt: 0
                                    function load() { if (messenger.open && line.voice) messenger.requestWave(line.message) }
                                    Component.onCompleted: load()
                                    onNoteIdChanged: { startAt = 0; Qt.callLater(load) }
                                    Connections {
                                        target: messenger
                                        function onOpenChanged() { if (messenger.open) Qt.callLater(note.load) }
                                    }
                                    Loader {
                                        id: engine
                                        active: line.playing
                                        sourceComponent: Media.MediaPlayer {
                                            source: line.media
                                            playbackRate: messenger.voiceRate
                                            audioOutput: Media.AudioOutput {}
                                            onMediaStatusChanged: {
                                                if (mediaStatus === Media.MediaPlayer.LoadedMedia) {
                                                    if (note.startAt > 0) position = note.startAt
                                                    play()
                                                } else if (mediaStatus === Media.MediaPlayer.EndOfMedia) {
                                                    note.startAt = 0
                                                    messenger.playing = ""
                                                }
                                            }
                                        }
                                    }
                                    Press {
                                        id: listen
                                        objectName: "listen-" + line.index
                                        x: 13; y: 11; width: 40; height: 40
                                        Accessible.name: note.running ? qsTr("Pause") : qsTr("Play")
                                        background: Rectangle { radius: 20; color: listen.hovered ? "#dbd1ff" : "#c3b5ff" }
                                        contentItem: Label {
                                            font.family: "Segoe MDL2 Assets"; font.pixelSize: 17
                                            text: note.running ? "\ue769" : "\ue768"; leftPadding: note.running ? 0 : 2
                                            horizontalAlignment: Text.AlignHCenter; color: "#211b34"
                                        }
                                        onClicked: {
                                            if (!line.playing) messenger.playing = note.noteId
                                            else if (note.running) engine.item.pause()
                                            else engine.item.play()
                                        }
                                    }
                                    Label {
                                        id: clock
                                        objectName: "audioTime-" + line.index
                                        anchors.right: parent.right; anchors.rightMargin: 14
                                        y: 11; height: 40; font.pixelSize: 13; color: "#ded9f0"
                                        text: note.duration ? messenger.durationText(slider.value || (note.running ? 0 : note.duration)) : "–:––"
                                    }
                                    Label {
                                        id: unavailable
                                        visible: !!engine.item && engine.item.error !== Media.MediaPlayer.NoError
                                        x: 66; y: 11; height: 40
                                        text: qsTr("Playback unavailable."); font.pixelSize: 12
                                    }
                                    Press {
                                        id: speed
                                        objectName: "voiceSpeed-" + line.index
                                        x: clock.x - width - 10; y: 15; height: 32; width: 48
                                        text: messenger.voiceRate + "×"
                                        Accessible.name: qsTr("Playback speed %1").arg(text)
                                        onClicked: messenger.voiceRate = messenger.voiceRate >= 2 ? 1 : messenger.voiceRate + 0.5
                                        background: Rectangle { radius: 10; color: speed.hovered ? "#716394" : "#252438" }
                                        contentItem: Label { text: speed.text; font.pixelSize: 13; font.weight: 650; horizontalAlignment: Text.AlignHCenter }
                                    }
                                    C.Slider {
                                        id: slider
                                        objectName: "waveform-" + line.index
                                        x: 65; y: 9; width: Math.max(18, speed.x - x - 8); height: 44; padding: 4
                                        visible: !unavailable.visible
                                        enabled: note.duration > 0
                                        Accessible.name: qsTr("Playback position")
                                        from: 0; to: Math.max(1, note.duration)
                                        value: line.playing && engine.item ? engine.item.position : note.startAt
                                        onMoved: {
                                            note.startAt = Math.round(value)
                                            if (engine.item) engine.item.position = note.startAt
                                        }
                                        background: Item {
                                            x: 4; width: slider.availableWidth; height: slider.height
                                            readonly property int count: Math.max(1, Math.min(note.bars.length, Math.floor(width/4.7)))
                                            readonly property real peak: Math.max(1,...note.bars)
                                            Rectangle {
                                                visible: !note.bars.length
                                                width: parent.width; height: 3; y: 21; radius: 2; color: "#85839b"
                                                Rectangle { width: parent.width * slider.position; height: 3; radius: 2; color: "#c1b3ff" }
                                            }
                                            Repeater {
                                                model: note.bars.length ? parent.count : 0
                                                Rectangle {
                                                    required property int index
                                                    readonly property real step: note.bars.length / slider.background.count
                                                    readonly property real level: Math.max(0,...note.bars.slice(Math.floor(index*step), Math.floor((index+1)*step)))
                                                    width: 3; radius: 1.5
                                                    height: 3 + Math.round(30 * Math.sqrt(level / slider.background.peak))
                                                    x: Math.round((index+.5) * slider.availableWidth / slider.background.count - 1.5)
                                                    y: Math.round((44-height)/2)
                                                    color: x <= slider.position * slider.availableWidth ? "#c1b3ff" : "#918fa8"
                                                }
                                            }
                                        }
                                        handle: Rectangle {
                                            visible: slider.enabled
                                            width: 8; height: 8; radius: 4
                                            x: slider.visualPosition * slider.availableWidth; y: 18; color: "#e1d9ff"
                                        }
                                    }
                                }
                            }
                            Loader {
                                id: player
                                active: line.video && line.playing
                                width: parent.width
                                height: active ? Math.round(width * 9/16) : 0
                                sourceComponent: Rectangle {
                                    id: movie
                                    objectName: "player-" + line.index
                                    color: "#07080d"
                                    readonly property bool running: engine.playbackState === Media.MediaPlayer.PlayingState
                                    readonly property bool failed: engine.error !== Media.MediaPlayer.NoError
                                    Media.MediaPlayer {
                                        id: engine
                                        source: line.media
                                        audioOutput: Media.AudioOutput { id: audio }
                                        videoOutput: videoSurface
                                        Component.onCompleted: engine.play()
                                    }
                                    Media.VideoOutput {
                                        id: videoSurface
                                        anchors.fill: parent
                                        TapHandler { enabled: !movie.failed; onTapped: toggle.click() }
                                    }
                                    HoverHandler { id: watching }
                                    component MediaButton: Press {
                                        width: 32; height: 32
                                        required property string glyph
                                        background: Rectangle {
                                            radius: 16
                                            color: parent.hovered ? "#55ffffff" : "transparent"
                                        }
                                        contentItem: Label {
                                            text: parent.glyph; color: "white"
                                            font.family: "Segoe MDL2 Assets"; font.pixelSize: 15
                                            horizontalAlignment: Text.AlignHCenter
                                        }
                                    }
                                    Item {
                                        id: controls
                                        anchors.fill: parent
                                        opacity: !movie.running || watching.hovered || seek.pressed || activeFocus ? 1 : 0
                                        Behavior on opacity { NumberAnimation { duration: Look.speed } }
                                        Rectangle {
                                            width: parent.width; height: 86
                                            anchors.bottom: parent.bottom
                                            gradient: Gradient {
                                                GradientStop { position: 0; color: "#00080a11" }
                                                GradientStop { position: 1; color: "#ed080a11" }
                                            }
                                        }
                                        MediaButton {
                                            x: parent.width - width - 9; y: 9
                                            glyph: "\ue711"
                                            background: Rectangle { radius: 16; color: parent.hovered ? "#df292935" : "#a6111119" }
                                            Accessible.name: qsTr("Close player")
                                            onClicked: messenger.playing = ""
                                        }
                                        Label {
                                            visible: movie.failed
                                            anchors.centerIn: parent
                                            text: qsTr("Playback unavailable.")
                                        }
                                        MediaButton {
                                            id: toggle
                                            objectName: "togglePlayback"; visible: !movie.failed
                                            x: 9; y: parent.height - 53
                                            glyph: movie.running ? "\ue769" : "\ue768"
                                            Accessible.name: movie.running ? qsTr("Pause") : qsTr("Play")
                                            onClicked: movie.running ? engine.pause() : engine.play()
                                        }
                                        Label {
                                            x: 48; y: toggle.y; height: 32
                                            color: "#ffffff"; font.pixelSize: 12; font.weight: 600
                                            visible: !movie.failed
                                            text: messenger.durationText(seek.value) + "  /  " + messenger.durationText(engine.duration)
                                        }
                                        MediaButton {
                                            x: parent.width - 42; y: toggle.y
                                            visible: !movie.failed
                                            glyph: audio.muted ? "\ue74f" : "\ue767"
                                            Accessible.name: audio.muted ? qsTr("Unmute") : qsTr("Mute")
                                            onClicked: audio.muted = !audio.muted
                                        }
                                        C.Slider {
                                            id: seek
                                            objectName: "playbackPosition"; visible: !movie.failed
                                            x: 10; y: parent.height - 24; width: parent.width - 20; height: 22
                                            from: 0; to: Math.max(1, engine.duration)
                                            value: engine.position; enabled: engine.seekable
                                            Accessible.name: qsTr("Playback position")
                                            onMoved: engine.position = Math.round(value)
                                            padding: 5
                                            background: Rectangle {
                                                x: 5; y: 9; height: 4; width: seek.availableWidth
                                                radius: 2; color: "#66ffffff"
                                                Rectangle { width: parent.width * seek.visualPosition; height: 4; radius: 2; color: "#c2aeff" }
                                            }
                                            handle: Rectangle {
                                                width: seek.hovered || seek.pressed ? 12 : 8
                                                height: width; radius: width / 2; color: "white"
                                                x: 5 + seek.visualPosition * seek.availableWidth - radius; y: 11 - radius
                                            }
                                        }
                                    }
                                }
                            }
                            Canvas {
                                visible: player.active || album.visible || photo.height > 0
                                width: album.visible || player.active ? parent.width : photo.width
                                height: 15; x: (bubble.width - width) / 2
                                onWidthChanged: requestPaint()
                                onVisibleChanged: if (visible) requestPaint()
                                onPaint: {
                                    const p = getContext("2d")
                                    p.reset()
                                    p.fillStyle = "#1b1c25"
                                    for (let i = 0; i < 2; ++i) {
                                        p.beginPath(); p.moveTo(0,0); p.lineTo(15,0)
                                        p.arc(15,15,15,-Math.PI/2,-Math.PI,true)
                                        p.closePath(); p.fill()
                                        p.translate(width,0); p.scale(-1,1)
                                    }
                                }
                            }
                            Label {
                                id: words
                                objectName: "message-" + line.index
                                readonly property string singleLink: line.links.length === 1 && line.message.text.trim() === line.links[0] ? line.links[0] : ""
                                readonly property bool compact: !!singleLink && !!messenger.previewFor(singleLink)
                                visible: !bubble.file
                                x: 14; y: 9
                                width: compact ? cards.previewWidth : Math.min(implicitWidth, line.width * 0.75)
                                textFormat: line.links.length ? Text.StyledText : Text.PlainText
                                text: line.links.length ? messenger.linkedText(compact ? singleLink : line.message.text, line.links) : line.message.text || ""
                                linkColor: "#85d2ff"
                                wrapMode: compact ? Text.NoWrap : Text.Wrap
                                activeFocusOnTab: !!singleLink
                                Keys.onShortcutOverride: event => { if (singleLink && event.matches(StandardKey.Copy)) event.accepted = true }
                                Keys.onPressed: event => {
                                    if (singleLink && event.matches(StandardKey.Copy)) {
                                        linkCopy.copyUrl(singleLink)
                                        event.accepted = true
                                    }
                                }
                                C.ToolTip.visible: compact && truncated && (hoveredLink !== "" || activeFocus)
                                C.ToolTip.text: singleLink
                                MouseArea {
                                    anchors.fill: parent
                                    enabled: !!words.singleLink
                                    acceptedButtons: Qt.RightButton
                                    onClicked: mouse => {
                                        linkMenu.url = words.singleLink
                                        const point = mapToItem(page, mouse.x, mouse.y)
                                        linkMenu.popup(point.x, point.y)
                                    }
                                }
                                onLinkActivated: index => { if (line.links[index]) Qt.openUrlExternally(line.links[index]) }
                                HoverHandler { enabled: words.hoveredLink !== ""; cursorShape: Qt.PointingHandCursor }
                            }
                            Label {
                                id: filename
                                objectName: "filename-" + line.index
                                visible: bubble.file
                                x: line.document ? 62 : 16
                                y: album.visible ? album.height + 2 : voice.active ? voice.height : line.playing ? player.height + 6 : line.document ? (fileSize.visible ? 11 : 21) : photo.height ? photo.height + 6 : play.visible ? play.y + play.height + 4 : previewVideo.visible ? 60 : 6
                                width: bubble.fileWidth - x - (folder.visible ? 50 : 16); height: line.document ? 22 : 30
                                text: album.visible ? qsTr("%1 photos").arg(line.message.photos?.length || 0) : line.message.file || ""
                                color: line.document ? "#f1f0fa" : "#dedee9"
                                font.pixelSize: line.document ? 14 : 13; elide: Text.ElideMiddle
                                HoverHandler { id: nameHover }
                                C.ToolTip.visible: bubble.file && truncated && nameHover.hovered
                                C.ToolTip.text: text
                            }
                            Label {
                                id: fileSize
                                objectName: "fileSize-" + line.index
                                visible: line.document && (!!line.message.folder || line.message.bytes !== undefined)
                                x: filename.x; y: 34; height: 18
                                color: "#abaac2"; font.pixelSize: 12
                                text: line.message.folder ? qsTr("Folder") : visible ? Qt.locale().formattedDataSize(line.message.bytes, 2, Locale.DataSizeSIFormat) : ""
                            }
                            FolderButton {
                                id: folder
                                objectName: "openFolder-" + line.index
                                visible: bubble.file && !!line.message.path
                                x: parent.width - width - 10
                                y: line.document ? 16 : filename.y + (filename.height - height) / 2
                                onClicked: messenger.act({to:messenger.peer, reveal:line.message.id})
                            }
                            Column {
                                id: transfer
                                objectName: "transfer-" + line.index
                                visible: line.mine && !!line.message.file && line.message.state === "waiting"
                                x: 14; y: bubble.fileHeight; spacing: 6
                                width: bubble.width - 28
                                Label {
                                    width: parent.width; wrapMode: Text.Wrap
                                    font.pixelSize: 12; color: "#ded7ff"
                                    text: transfer.visible ? messenger.stateOf(line.message, page.pc) : ""
                                }
                                Rectangle {
                                    visible: !!line.message.total
                                    width: parent.width; height: 4; radius: 2; color: "#352b50"
                                    Rectangle {
                                        height: parent.height; radius: 2; color: "#c8baff"
                                        width: parent.visible ? parent.width * Math.min(1, line.message.transferred / line.message.total) : 0
                                    }
                                }
                            }
                            Column {
                                id: cards
                                readonly property real previewWidth: Math.min(402, line.width * 0.7)
                                x: 14; y: words.y + words.height + 8; spacing: 6
                                Repeater {
                                    model: line.links.filter((link, i, all) => all.indexOf(link) === i).slice(0, 3)
                                    Press {
                                        id: card
                                        required property string modelData
                                        objectName: "link-" + line.index
                                        readonly property string videoId: messenger.videoId(modelData)
                                        readonly property var preview: messenger.previewFor(modelData)
                                        readonly property bool eligible: !videoId && /^https:\/\/[a-z0-9.-]+\.[a-z][a-z0-9-]+(?:[/?#]|$)/i.test(modelData)
                                        readonly property bool manual: eligible && preview === undefined && !messenger.autoWebPreviews
                                        readonly property string wanted: messenger.open && page.pc?.id === messenger.peer && line.visible
                                            && line.y + line.height > list.contentY && line.y < list.contentY + list.height
                                            && (videoId || (eligible && messenger.autoWebPreviews)) ? modelData : ""
                                        onWantedChanged: if (wanted) {
                                            if (videoId) messenger.loadVideo(videoId)
                                            else Qt.callLater(function() { if (card.wanted) messenger.loadPage(line.message, card.modelData) })
                                        }
                                        visible: !!preview || manual || preview === false
                                        width: preview ? cards.previewWidth : Math.min(hint.implicitWidth + 16, line.width * 0.7)
                                        height: preview ? details.height + 22 : 26
                                        text: preview ? preview.title || modelData : hint.text
                                        Accessible.description: modelData
                                        C.ToolTip.visible: hovered || visualFocus
                                        C.ToolTip.text: modelData
                                        enabled: preview !== false
                                        onClicked: if (manual) messenger.loadPage(line.message, modelData)
                                                   else Qt.openUrlExternally(modelData)
                                        Label {
                                            id: hint
                                            visible: !card.preview
                                            anchors.centerIn: parent
                                            width: parent.width - 16
                                            text: card.manual ? (line.links.length > 1 ? qsTr("Preview %1").arg(card.modelData.split("/")[2]) : qsTr("Preview")) : qsTr("Loading…")
                                            color: "#cebeff"; font.pixelSize: 13; font.weight: 600
                                        }
                                        background: Rectangle {
                                            radius: 8; color: card.hovered ? "#303340" : "#20212b"
                                            Rectangle {
                                                width: 4; height: parent.height; radius: 2
                                                visible: !!card.preview
                                                color: card.videoId ? "#ff454f" : "#bbabff"
                                            }
                                        }
                                        Column {
                                            id: details
                                            visible: !!card.preview
                                            x: 14; y: 11; width: parent.width - 26; spacing: 7
                                            Label {
                                                width: parent.width; font.pixelSize: 12; color: "#c5c6d8"
                                                text: card.videoId ? "YouTube" : card.modelData.split(/[/?#]/)[2]
                                            }
                                            Label {
                                                visible: !!text
                                                width: parent.width; font.pixelSize: 13; font.weight: 600
                                                text: card.preview?.author || ""
                                            }
                                            Label {
                                                width: parent.width; font.weight: 600; color: "#73c6ff"
                                                wrapMode: Text.Wrap; maximumLineCount: 3
                                                visible: !!text
                                                text: card.preview?.title || ""
                                            }
                                            Label {
                                                visible: !!text
                                                width: parent.width; font.pixelSize: 13; color: "#d1d1df"
                                                wrapMode: Text.Wrap; maximumLineCount: 3
                                                text: card.preview?.description || ""
                                            }
                                            Image {
                                                objectName: "thumbnail-" + line.index
                                                source: messenger.open ? card.preview?.image || "" : ""
                                                asynchronous: true
                                                visible: status === Image.Ready
                                                width: parent.width; height: width * 9 / 16
                                                fillMode: Image.PreserveAspectCrop; clip: true
                                                Rectangle {
                                                    anchors.centerIn: parent
                                                    visible: !!card.videoId
                                                    width: 50; height: 34; radius: 9; color: "#c8111219"
                                                    Label { anchors.centerIn: parent; text: "▶"; font.pixelSize: 18 }
                                                }
                                            }
                                        }
                                    }
                                }
                            }
                        }
                        Row {
                            id: stamp
                            visible: !line.grouped
                            x: line.mine ? parent.width - width - 14 : 14; y: bubble.y + bubble.height + 4
                            spacing: 5
                            readonly property string state: messenger.stateOf(line.message, page.pc)
                            Label {
                                font.pixelSize: 12; color: line.failed ? "#ffd78e" : "#abaac2"
                                text: Qt.formatTime(new Date(line.message.time || 0), "hh:mm") + (line.failed ? " · " + stamp.state : "")
                            }
                            Canvas {
                                objectName: "receipt-" + line.index
                                visible: line.mine && !line.failed
                                width: 19; height: 16
                                readonly property bool delivered: line.message.state === "sent"
                                readonly property bool read: delivered && !!line.message.read
                                Accessible.role: Accessible.StaticText
                                Accessible.name: stamp.state
                                C.ToolTip.visible: hover.hovered
                                C.ToolTip.text: stamp.state
                                HoverHandler { id: hover }
                                onDeliveredChanged: requestPaint()
                                onReadChanged: requestPaint()
                                onPaint: {
                                    const pen = getContext("2d")
                                    pen.reset()
                                    pen.strokeStyle = read ? "#5ecaff" : "#abaac2"
                                    pen.lineWidth = 1.7
                                    pen.lineJoin = pen.lineCap = "round"
                                    pen.moveTo(1, 8); pen.lineTo(5, 12); pen.lineTo(12, 4)
                                    if (delivered) { pen.moveTo(9, 10); pen.lineTo(11, 12); pen.lineTo(18, 4) }
                                    pen.stroke()
                                }
                            }
                        }
                        // What doesn't arrive can be taken back.
                        Press {
                            objectName: "takeBack-" + line.index
                            visible: line.mine && (line.message.state === "waiting" || line.message.state === "failed" || line.message.state === "blocked" || line.message.state === "gone")
                            x: bubble.x - width - 6; y: bubble.y + (bubble.height - height) / 2; width: 28; height: 28
                            Accessible.name: qsTr("Remove this message")
                            onClicked: messenger.act({to:messenger.peer, remove:line.message.id})
                            contentItem: Label { text: "\ue711"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 12; color: parent.hovered ? "#f6f5fc" : "#87899f"; horizontalAlignment: Text.AlignHCenter }
                        }
                    }
                }
                DropArea {
                    id: drop
                    anchors.fill: parent
                    onDropped: drop => { if (drop.hasUrls) messenger.sendFiles(drop.urls) }
                }
                Rectangle {
                    id: meter
                    objectName: "voiceMeter"
                    readonly property bool full: messenger.recorded >= 900000
                    visible: messenger.recording
                    x: field.x; y: field.y; width: field.width; height: field.height
                    radius: 11; color: "#242531"; border.color: "#524862"
                    Rectangle {
                        x: 14; anchors.verticalCenter: parent.verticalCenter
                        width: 8; height: 8; radius: 4; color: meter.full ? "#c3b5ff" : "#fc818d"
                    }
                    Label {
                        id: elapsed
                        objectName: "recordedTime"
                        x: 31; height: parent.height
                        text: messenger.durationText(messenger.recorded)
                        font.pixelSize: 14
                    }
                    Label {
                        visible: meter.full
                        x: 84; height: parent.height
                        text: qsTr("Recording limit reached")
                    }
                    Canvas {
                        id: trace
                        visible: !meter.full
                        x: 84; width: Math.max(0, parent.width - x - 14); height: parent.height
                        readonly property var samples: messenger.levels
                        onSamplesChanged: requestPaint()
                        onWidthChanged: requestPaint()
                        onPaint: {
                            const p = getContext("2d")
                            p.reset()
                            p.lineWidth = 3
                            p.lineCap = "round"
                            // Map the recent voice range to the full meter, leaving quiet rooms flat.
                            const count = Math.max(1, Math.floor(width / 5))
                            const recent = samples.slice(-count)
                            const top = Math.max(1800, ...recent)
                            for (let i = 0; i < count; ++i) {
                                const peak = recent[recent.length - 1 - i] || 0
                                const level = Math.sqrt(Math.max(0, peak - 120) / top)
                                const h = Math.max(0.3, (height / 2 - 4) * level)
                                const x = width - 2 - i * 5
                                p.strokeStyle = level ? "#c3b5ff" : "#63627a"
                                p.beginPath()
                                p.moveTo(x, height / 2 - h)
                                p.lineTo(x, height / 2 + h)
                                p.stroke()
                            }
                        }
                    }
                }
                C.TextField {
                    id: field
                    visible: !messenger.recording
                    objectName: "write"
                    x: 20; y: parent.height - 62
                    width: files.x - 30; height: 43
                    leftPadding: 13; maximumLength: 1300
                    placeholderText: qsTr("Message to %1").arg(page.pc?.name || "")
                    placeholderTextColor: "#87899f"; color: "#f6f5fc"
                    Accessible.name: placeholderText
                    font.family: "Segoe UI Variable"; font.pixelSize: 14
                    background: Rectangle { radius: 10; color: "#242531"; border.color: field.activeFocus ? "#bbabff" : "#30313d" }
                    Keys.onReturnPressed: page.send()
                    Keys.onEnterPressed: page.send()
                }
                Action {
                    id: files
                    objectName: "sendFiles"
                    x: parent.width - 20 - go.width - 10 - width; y: parent.height - 62
                    enabled: messenger.recording || !messenger.fileRequest
                    text: messenger.recording ? qsTr("Cancel") : messenger.fileRequest ? qsTr("Choosing…") : qsTr("Files")
                    onClicked: messenger.recording ? messenger.finishRecording(false) : messenger.chooseFiles()
                }
                Action {
                    id: go
                    objectName: "send"
                    primary: true
                    x: parent.width - 20 - width; y: parent.height - 62
                    readonly property bool mic: !field.text.trim() && !messenger.recording
                    enabled: !!page.pc && !messenger.ending && (!messenger.recording || messenger.recorded >= 500)
                    text: mic ? "\ue720" : qsTr("Send")
                    Accessible.name: mic ? qsTr("Record voice note") : messenger.recording ? qsTr("Send voice note") : text
                    C.ToolTip.visible: hovered && mic
                    C.ToolTip.text: Accessible.name
                    width: 65
                    contentItem: Label {
                        text: go.text
                        font.family: go.mic ? "Segoe MDL2 Assets" : "Segoe UI Variable"
                        font.pixelSize: go.mic ? 18 : 14
                        font.weight: go.mic ? 400 : 600
                        horizontalAlignment: Text.AlignHCenter
                        color: "#1b1236"
                    }
                    onClicked: {
                        if (messenger.recording) messenger.finishRecording(true)
                        else if (mic) messenger.record()
                        else page.send()
                    }
                }
            }
        }
    }

    readonly property Component generalPanel: Component {
        Column {
            spacing: 16
            Label { text: messenger.name; topPadding: 8; font.bold: true; font.pixelSize: 21 }
            HivePanel {
                HiveRow {
                    title: qsTr("Automatically preview other websites")
                    detail: qsTr("YouTube previews load automatically. Other sites can see your IP when previews load.")
                    Toggle {
                        objectName: "autoWebPreviews"; Accessible.name: qsTr("Automatically preview other websites")
                        on: messenger.autoWebPreviews
                        onClicked: messenger.home.choices = Object.assign({}, messenger.home.choices, {autoWebPreviews:!on})
                    }
                }
                HiveRow {
                    title: qsTr("Message notifications")
                    detail: qsTr("Applies to chats that use the global setting.")
                    Picker {
                        objectName: "globalNotifications"
                        Accessible.name: qsTr("Message notifications")
                        readonly property var modes: ["on","session","off"]
                        model: [qsTr("On"), qsTr("Mute for this session"), qsTr("Muted")]
                        currentIndex: modes.indexOf(messenger.setting(""))
                        displayText: currentIndex === 1 ? qsTr("Muted this session") : currentText
                        onActivated: i => messenger.change("", modes[i])
                    }
                }
                Row {
                    objectName: "styleSamples"
                    width: parent.width; spacing: 10
                    Repeater {
                        model: messenger.styles
                        Press {
                            id: sample
                            required property int index
                            required property string modelData
                            objectName: "style-" + index
                            width: (parent.width - 20) / 3; height: Math.ceil(207 * Math.min(1, (width - 18) / 320)) + 54
                            text: modelData
                            Accessible.role: Accessible.RadioButton
                            Accessible.checked: messenger.styleOf("") === index
                            onClicked: messenger.setStyle("", index)
                            background: Rectangle {
                                radius: 12; color: sample.hovered ? "#303140" : "#16171e"
                                border.width: 2; border.color: sample.Accessible.checked ? "#bbabff" : "#30313d"
                            }
                            Notice {
                                id: preview
                                x: (parent.width - width) / 2; y: Math.round((parent.height - 34 - height * scale) / 2)
                                transformOrigin: Item.Top
                                scale: Math.min(1, (parent.width - 18) / width)
                                enabled: false; Accessible.ignored: true
                                preview: true; theme: sample.index; sender: qsTr("Studio PC")
                                messages: [{text:qsTr("Look at this photo.")},{file:"Sunset.jpg"}]
                            }
                            Label {
                                anchors.horizontalCenter: parent.horizontalCenter; y: parent.height - 32
                                text: sample.text; font.weight: 600
                                color: sample.Accessible.checked ? "#c9bbff" : "#f6f5fc"
                            }
                        }
                    }
                }
            }
        }
    }

    // The two bits describe incoming chat text and attachments. A device can only narrow the PC setting.
    function rule(id) {
        if (id ? permission.refused?.includes(id) : permission.stopped) return 0
        return permission.limits?.[id] ?? 3
    }
    function receiveMode(id) { return rule("") & rule(id) }
    readonly property var descriptions: [
        qsTr("Incoming Messenger connections are blocked. Clipboard sharing is separate."),
        qsTr("Text messages only. Photos, voice notes and other files are blocked."),
        qsTr("Files, photos and voice notes go to your desktop. Text messages are blocked."),
        qsTr("Receive messages anytime. Files, photos and voice notes go to your desktop.")
    ]
    component ReceiveChoice: Picker {
        id: choice
        property string member: ""
        onMemberChanged: if (popup?.visible) popup.close()
        enabled: messenger.home.serviceReady
        model: [member ? qsTr("Block") : qsTr("Off"), qsTr("Messages only"), qsTr("Files only"),
                member ? qsTr("Use default") : qsTr("Messages and files")]
        currentIndex: messenger.rule(member)
        onActivated: index => {
            currentIndex = Qt.binding(() => messenger.rule(choice.member))
            if (index !== currentIndex) messenger.home.featureReceive(member, messenger.name, index)
        }
    }
    readonly property Component hostPanel: Component {
        Column {
            spacing: 16
            Label { text: messenger.name; topPadding: 8; font.bold: true; font.pixelSize: 21 }
            HivePanel {
                HiveRow {
                    title: qsTr("Receive by default")
                    detail: messenger.descriptions[messenger.rule("")]
                    ReceiveChoice {
                        objectName: "messages"
                        Accessible.name: qsTr("Receive by default in Messenger")
                    }
                }
                HiveRow {
                    title: qsTr("Show “Send through ChubbyLight” in File Explorer")
                    detail: qsTr("Send files through Messenger without opening a chat.")
                    Toggle {
                        objectName: "sendFromExplorer"; Accessible.name: qsTr("Send through ChubbyLight")
                        on: !!messenger.fileAction
                        onClicked: messenger.home.choices = Object.assign({}, messenger.home.choices, {[messenger.fileMenuKey]:!on})
                    }
                }
                PeerSwitches {
                    home: messenger.home; prefix: "messages-"; shown: !messenger.permission.stopped; purpose: qsTr("Let %1 write to this PC")
                    allowed: pc => !!messenger.receiveMode(pc)
                    detail: (allowed, pc) => {
                        const mode = messenger.receiveMode(pc)
                        if (!mode && messenger.rule(pc)) return qsTr("Blocked by this PC’s receiving limit.")
                        return [qsTr("Blocked on this PC."), qsTr("Can send text messages only."),
                                qsTr("Can send files, photos and voice notes only."), qsTr("Can send messages and files.")][mode]
                    }
                    selector: Component {
                        ReceiveChoice {
                            member: parent?.peerId || ""
                            enabled: !!member && messenger.home.serviceReady
                            objectName: "receive-" + member
                            Accessible.name: qsTr("What to receive from %1").arg(parent?.peerName || "")
                        }
                    }
                }
            }
        }
    }
}
