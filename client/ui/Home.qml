pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects

Rectangle {
    id: root
    implicitWidth: 1280
    implicitHeight: 800
    color: Look.background
    focus: true

    property string localName
    property string speaker
    property var speakers: []
    property bool loadingSpeakers
    signal listSpeakers()
    signal chooseSpeaker(string name)
    property var computers: []
    readonly property var pcs: computers.filter(pc => !pc.phone)
    // Those that can share their screen. A PC doesn't need "Host" to be in the Hive.
    readonly property var streamable: pcs.filter(pc => pc.hosts !== false)
    // Whether this PC can share its own screen and watch others.
    property bool hosts: true
    property bool views: true
    // Everything this version has to offer, from features.json.
    property var catalog: []
    property url licenses
    property bool preparing
    signal featuresRequested(var change)
    signal featuresExported()
    // These features of a version, from our releases or from a file that someone picks. Then "components" has a "file", or says what is still "missing"
    // and whether nothing answered at all, see Components.h.
    signal componentsRequested(string list, int features, bool choose)
    property var components: ({})
    property var hive: null
    property var version  // Of ChubbyLight on this PC, see core/household.h.
    property bool exporting
    // Adding a device: what to show for it, and whether someone has come with the PIN.
    property var welcome: ({})
    property string welcomed
    property var knocking: []
    property string defaultRule: "instant"
    property var incoming: []
    property string joining
    property bool retryJoin
    property string challenge
    property bool credentialRejected: false
    property bool serviceReady
    property bool paused
    property int pauseMinutes
    property string previewMode: "normal"
    signal previewModeRequested(string mode)
    property int viewers
    property string watching
    property var streams: []
    property bool browsing
    property bool presented
    property bool busy
    property string errorText
    property bool publicNetwork
    // Why the Hive refused the last change: "password", "rights" or "changed".
    property string refusal
    // A failed stream belongs to one PC. Show it there, once.
    property var failure: null
    property string seenFailure
    property string seenError
    onErrorTextChanged: if (errorText !== seenError) seenError = ""
    readonly property bool failureHere: !!failure && failure.session !== seenFailure && showsFailure()
    function showsFailure() { return !panel || (panel === "choose" && selected.id === failure.peer) }
    readonly property string notice: errorText && errorText !== seenError ? errorText : failureHere ? failure.text : ""
    function dismissNotice() {
        if (errorText && errorText !== seenError) seenError = errorText
        else if (failure) seenFailure = failure.session
    }
    property bool animationsEnabled: true
    // The page of each installed feature, from the feature's own file. It brings words and choices, and this window shows
    // them in its own style: "option" with "chosen" in the connection window, "replacement" for
    // the monitors of the other PC, "addTitle" for one more screen, and its own words for requests and failures.
    // One that works between PCs can add "hostPanel" to the settings of this PC, "hivePanel" to "My Hive", "state" for its tile and "stopTitle" to the
    // tray menu. "page" with "title", "icon" and "news" gets a place in the sidebar. "entries" with "id", "text", "active" and "count" unfold
    // below it, with "chosen" and "choose". Whatever it lacks simply isn't there.
    property var features: []
    function addFeature(name, page) {
        const feature = Qt.createQmlObject(page, root, Qt.resolvedUrl(name + ".qml"))
        feature.home = root
        features = [...features, feature]
    }
    function featurePage(name) { return features.find(f => f.name === name) }
    readonly property var fileHandler: features.find(f => f.fileAction)
    readonly property string fileMenu: fileHandler?.fileAction || ""
    readonly property string fileRecipients: JSON.stringify(fileHandler?.fileRecipients || [])
    function offerFiles(paths, to) { return fileHandler?.offer(paths, to || "") ?? false }
    function featureFailure(name, reason) {
        return (reason !== "missing" && featurePage(name)?.failure?.(reason))
            || qsTr("%1 isn’t available on the other PC. Install ChubbyLight there again.").arg(name)
    }
    function requestText(request) {
        const name = request.name || qsTr("A PC")
        return request.joining ? qsTr("A PC wants to join your Hive.")
            : featurePage(request.feature)?.ask?.(request, "tray", name) || qsTr("%1 is asking to see your desktop.").arg(name)
    }
    // What other PCs may do and are doing here through features, and what these wrote down, see service/channels.h.
    property var channels: ({})
    signal featureAllowed(string id, string feature, bool enabled)
    signal featureStopped(string feature, bool stopped)
    signal featureReceive(string id, string feature, int mask)
    // Runs the feature's own program once. It answers with a line for "done".
    signal featureRequested(string feature, string argument)
    signal featureSession(string feature, string start, bool sendResult)
    function interruptFeatures() { for (const feature of features) feature.interrupt?.() }
    function featureEvent(name, line) { featurePage(name)?.sessionEvent?.(line) }
    // Brings this window to the front, wherever it is.
    signal revealRequested()
    // For a feature that tells the user something while this window is closed. After "lookAround" these say where the icon in the taskbar
    // is, empty if Windows doesn't show it, the part of the screen a window next to it may use, whether nobody should be disturbed
    // because of a game, a film, a presentation or a locked PC, and for how many milliseconds nobody touched mouse or keyboard.
    signal lookAround()
    property rect trayIcon
    property rect trayArea
    property bool undisturbed
    property int idle
    readonly property var stoppable: features.filter(f => f.stopTitle).map(f => ({feature:f.name, title:f.stopTitle}))
    readonly property string featureState: features.map(f => f.state).find(s => s) || ""
    function arrivalText(work) {
        const computer = computers.find(pc => pc.id === work.peer)
        return featurePage(work.feature)?.arrived?.(computer?.name || "", work) || ""
    }
    function featureDone(name, text, request) { featurePage(name)?.done?.(text, request) }
    // Screens a feature streams in place of the monitors, and the feature that can add another one.
    readonly property var replacement: features.map(f => f.replacement).find(r => r) || null
    readonly property var maker: features.find(f => f.addTitle && f.offered) || null
    function resetSource() {
        for (const page of features) page.reset?.()
        beside?.reset()
    }
    property bool startOnSignIn
    // Keep edits local to the dialog until the user actually launches a stream.
    property var pendingOptions: ({})
    readonly property var streamOptions: Object.assign({}, presets[computerKey], pendingOptions)
    readonly property bool openFullscreen: streamOptions.fullscreen ?? true
    readonly property bool openExclusive: openFullscreen && !(several && !!beside?.combined) && !!streamOptions.exclusive
    readonly property bool openShortcuts: streamOptions.shortcuts ?? !!presets.defaults?.shortcuts
    readonly property string keepStreamingTitle: qsTr("Keep streaming when I close the viewer")
    readonly property bool keepStreaming: streamOptions.keepStreaming ?? !!presets.defaults?.keepStreaming
    function pinned(key) {
        return presets.pins?.[key] ?? (key === "shortcuts" || key.startsWith("option-"))
    }
    function togglePin(key) {
        presets = Object.assign({}, presets, {pins:Object.assign({}, presets.pins, {[key]:!pinned(key)})})
    }
    function setDefault(key, value) {
        presets = Object.assign({}, presets, {defaults:Object.assign({}, presets.defaults, {[key]:value})})
    }
    function chooseForComputer(field, value) {
        pendingOptions = Object.assign({}, pendingOptions, {[field]:value})
    }
    property var hostOptions: ({})
    signal hostOptionsRequested(var options)
    property int resolution: 1080
    property int fps: 60
    property int bitrate: 20000
    property var displays: []
    readonly property var displayOptions: displays.map(d => Object.assign({}, d, {label:qsTr("%1 (%2)").arg(d.title).arg(d.number)}))
    property string here
    property string target
    // Both bitrate sliders use 1 Mbps steps up to 150, then 5 Mbps steps.
    function bitrateSteps() {
        const rates = [500]
        for (let n = 1000; n <= 500000; n += n < 150000 ? 1000 : 5000) rates.push(n)
        return rates
    }
    readonly property var qualityFields: [
        {key:"resolution", title:qsTr("Resolution"), values:[720,1080,1440,2160], fallback:1080, unit:"p", min:360, max:4320, hint:qsTr("Even height from 360 to 4320")},
        {key:"fps", title:qsTr("Frame rate"), values:[24,30,60,90,120,144,165,240,360], fallback:60, unit:" FPS", min:10, max:480, hint:qsTr("10 to 480 FPS")},
        {key:"bitrate", scale:1000, title:qsTr("Bitrate"), values:bitrateSteps(), fallback:20000, unit:" Mbps", min:500, max:500000, hint:qsTr("0.5 to 500 Mbps")}
    ]
    property var playback: ({})
    readonly property var playbackOptions: [
        {key:"codec", title:qsTr("Preferred video codec"), detail:qsTr("The stream can switch formats if your choice is unavailable."),
         choices:[qsTr("Automatic"),"H.264","HEVC","AV1"], fallback:0},
        {key:"decoder", title:qsTr("Decoder"), detail:qsTr("Choose how this PC decodes the picture."),
         choices:[qsTr("Automatic"),qsTr("Hardware"),qsTr("Software")], fallback:0},
        {key:"vsync", title:qsTr("V-Sync"), detail:qsTr("Reduce tearing by matching the display refresh."), fallback:true},
        {key:"pacing", title:qsTr("Frame pacing"), detail:qsTr("Smooth uneven motion with V-Sync. May add delay."), fallback:false},
        {key:"mouseMode", title:qsTr("Mouse mode"), detail:qsTr("Automatic switches to game controls when a game captures the pointer. Desktop keeps the pointer aligned with the screen."),
         choices:[qsTr("Automatic"), qsTr("Desktop"), qsTr("Game only")], fallback:0},
        {key:"mute", title:qsTr("Mute this stream in the background"), detail:qsTr("Mute audio on this PC when you switch away. Sound on the host stays unchanged."), fallback:false},
        {key:"multiController", title:qsTr("Multiple controllers"), detail:qsTr("Give each connected controller its own player slot."), fallback:true},
        {key:"gamepadMouse", title:qsTr("Controller mouse mode"), detail:qsTr("Hold Start to switch between the controller and mouse pointer."), fallback:true}
    ]
    readonly property var colors: [[0xf6f5fc,qsTr("White")],[0xb9bbcc,qsTr("Grey")],[0xff6b6b,qsTr("Red")],[0xffab5c,qsTr("Orange")],[0xffe08a,qsTr("Yellow")],
        [0x8ef0b0,qsTr("Green")],[0x8fd0ff,qsTr("Blue")],[0xcabfff,qsTr("Purple")],[0xff9ae0,qsTr("Pink")]]
    readonly property var statisticsOptions: [
        {key:"diagnostics", title:qsTr("Stream statistics"), choices:[qsTr("Off"),qsTr("Warnings only"),qsTr("Always")], fallback:1},
        // The bits of the number follow this order, see client/Statistics.h.
        {key:"values", title:qsTr("Metrics shown in Always mode or with Ctrl+Alt+Shift+S"),
         parts:[qsTr("Total latency"),qsTr("FPS"),qsTr("Frame loss"),qsTr("Network latency"),qsTr("Network jitter"),
                qsTr("Host latency"),qsTr("Decode latency"),qsTr("Render latency"),qsTr("Bitrate"),qsTr("Graphs")], fallback:15},
        {key:"statsDelay", title:qsTr("Warning delay"), values:Array.from({length:10}, (_,i) => i + 1), fallback:2},
        {key:"statsFont", look:true, title:qsTr("Font"), search:qsTr("Search fonts"), values:Qt.fontFamilies(), fallback:"Bahnschrift"},
        {key:"statsNetwork", threshold:true, title:qsTr("Network latency"), unit:" ms", values:[5,10,15,20,25,30,40,50,75,100,150,200], fallback:25},
        {key:"statsLoss", threshold:true, title:qsTr("Frame loss"), unit:"%", values:[0,1,2,3,5,10,20], fallback:1},
        {key:"statsJitter", threshold:true, title:qsTr("Network jitter"), unit:" ms", values:[2,5,10,15,20,30,50,100], fallback:10},
        {key:"statsSize", look:true, title:qsTr("Text size"), unit:" px", values:[9,10,11,12,13,14,16,18,20,24,28], fallback:12},
        {key:"statsBackground", look:true, title:qsTr("Background opacity"), unit:"%", values:[0,30,60,90,100], fallback:90},
        {key:"statsText", look:true, title:qsTr("Text color"), colors:colors, fallback:0xf6f5fc},
        {key:"statsAlarm", look:true, title:qsTr("Warning color"), colors:colors, fallback:0xff6b6b}
    ]
    property string statisticsPictures  // Where the program paints an example of them, second by second.
    readonly property var hostSettings: [
        {key:"encoder", title:qsTr("Video encoder"), detail:qsTr("Automatic uses the graphics card each screen is connected to. Falls back if a choice can’t run."),
         choices:[["auto",qsTr("Automatic")],["nvenc","NVIDIA NVENC"],["quicksync","Intel Quick Sync"],["amdvce","AMD AMF"],["software",qsTr("Processor")]]},
        {key:"priority", title:qsTr("Encoding speed vs. quality"), detail:qsTr("A sharper picture at the same bitrate can add delay."),
         choices:[["latency",qsTr("Fastest response")],["balanced",qsTr("Balanced")],["quality",qsTr("Best picture")]]},
        {key:"formats", title:qsTr("Allowed video codecs"), detail:qsTr("Try H.264 for compatibility. HDR requires HEVC or AV1."),
         choices:[["all",qsTr("All this PC supports")],["hevc",qsTr("H.264 and HEVC")],["h264",qsTr("H.264 only")]]},
        {key:"hdr", title:qsTr("Offer HDR when supported"), detail:qsTr("Turn off to stream in standard dynamic range (SDR)."),
         enabledValue:"auto", fallback:"auto"},
        {key:"sound", title:qsTr("Include PC audio in streams"), detail:qsTr("Local speakers stay on either way."),
         enabledValue:"on", fallback:"on"},
        {key:"render", title:qsTr("Switch to CPU when the GPU encoder is busy"), detail:qsTr("Switch back automatically when the render finishes."),
         enabledValue:"on", fallback:"off"}
    ]
    readonly property var renderSettings: [
        {key:"renderWait", usual:5, most:600, unit:qsTr("seconds"), title:qsTr("Switch to CPU after"), detail:qsTr("Ignore shorter bursts of stutter.")},
        {key:"renderCalm", usual:10, most:600, unit:qsTr("seconds"), title:qsTr("Switch back after"), detail:qsTr("Wait this long after GPU usage drops.")},
        {key:"renderUse", usual:30, most:100, unit:qsTr("%"), title:qsTr("GPU encoder usage"), detail:qsTr("Minimum usage by other apps.")},
        {key:"renderShare", usual:5, most:100, unit:qsTr("%"), title:qsTr("Late frames"), detail:qsTr("Minimum share of frames that arrive late.")},
        {key:"renderLate", usual:15, most:500, unit:qsTr("ms"), title:qsTr("Late frame threshold"), detail:qsTr("Count a frame as late if encoding takes longer than this.")}
    ]
    readonly property string savedPlayback: JSON.stringify(playback)
    readonly property var quickPlayback: [...playbackOptions, statisticsOptions[0]]
    readonly property var streamPlayback: {
        const options = Object.assign({}, playback)
        for (const field of quickPlayback) {
            if (field.key in streamOptions) options[field.key] = streamOptions[field.key]
        }
        // Multiple pictures share one desktop pointer. Keep the single-screen preference intact.
        if (several) options.mouseMode = 1
        return options
    }
    function playbackFor(local) {
        return Object.assign({}, streamPlayback, {hdr: !!presets["screen-" + local?.key]?.hdr && streamPlayback.codec !== 1})
    }
    // Only installed features write their preferences.
    property var choices: ({})
    readonly property var savedChoices: features.reduce((all, f) => Object.assign(all, f.savedChoices || {}), {})
    function choice(key) { return String(choices[key]) === "true" }
    // Further screens that a feature lets the user choose beside the first one.
    readonly property var beside: shade.extra.item
    readonly property bool several: !!beside?.selected.length
    readonly property string requestedRoutes: JSON.stringify(beside?.routes || [])
    function changePlayback(field, value) {
        playback = Object.assign({}, playback, {[field]:value})
    }
    property var presets: ({})
    readonly property string savedPresets: JSON.stringify(presets, (key, value) =>
        key.startsWith("screen-session-") ? undefined : value)
    function validQuality(field, value) {
        return Number.isInteger(value) && value >= field.min && value <= field.max &&
               (field.key !== "resolution" || value % 2 === 0)
    }
    // Encoder dimensions must be even, including for a typed height like 1000p.
    function streamWidth(height) { return 2 * Math.round(height * 8 / 9) }
    function validSize(w,h) {
        return Number.isInteger(w) && w >= 64 && w <= 8192 && w % 2 === 0 && validQuality(qualityFields[0], h)
    }
    function resolutionLabel(w, h, display) {
        return (display?.nativeWidth === w && display.nativeHeight === h
                ? qsTr("%1 x %2 (native)") : qsTr("%1 x %2")).arg(w).arg(h)
    }
    function qualityLabel(q) {
        const size = q.pixelWidth ? resolutionLabel(q.pixelWidth, q.resolution) : q.resolution + "p"
        return qsTr("%1 · %2 FPS · %3 Mbps").arg(size).arg(q.fps).arg(q.bitrate / 1000)
    }
    function streamRoute(screen, local, q, extra) {
        return Object.assign({screen, display:local.route, width:q.pixelWidth || streamWidth(q.resolution),
                              height:q.resolution, fps:q.fps, bitrate:q.bitrate, playback:playbackFor(local)}, extra)
    }
    function validOption(field, value) {
        const most = field.choices ? field.choices.length : field.parts ? 1 << field.parts.length : 0
        return most ? Number.isInteger(value) && value >= 0 && value < most : field.values ? field.values.includes(value)
             : field.colors ? field.colors.some(color => color[0] === value) : typeof value === "boolean"
    }
    function savedOption(source, key) {
        if (key === "mouseMode" && source?.mouseMode === undefined && typeof source?.absolute === "boolean")
            return source.absolute ? 0 : 2
        return source?.[key]
    }
    Component.onCompleted: {
        const clean = {}
        if (typeof presets.pins?.absolute === "boolean") clean.pins = {mouseMode:presets.pins.absolute}
        for (const group of ["pins","defaults"]) {
            for (const [key,value] of Object.entries(presets[group] || {})) {
                if (typeof value === "boolean" && (key.startsWith("option-") || key === "shortcuts" || key === "keepStreaming"
                        || (group === "pins" && quickPlayback.some(f => f.key === key))))
                    clean[group] = Object.assign({}, clean[group], {[key]:value})
            }
        }
        for (const option of qualityFields) {
            if (!option.values.includes(root[option.key])) root[option.key] = option.fallback
            for (const scope of Object.keys(presets)) {
                if (!scope.startsWith("screen-") && !scope.startsWith("pc-")) continue
                const v = presets[scope]?.[option.key]
                if (validQuality(option, v)) {
                    if (!clean[scope]) clean[scope] = {}
                    clean[scope][option.key] = v
                }
            }
        }
        for (const scope of Object.keys(presets)) {
            const width = presets[scope]?.pixelWidth
            if (clean[scope]?.resolution && validSize(width, clean[scope].resolution))
                clean[scope].pixelWidth = width
            if (scope.startsWith("screen-") && presets[scope]?.hdr === true)
                clean[scope] = Object.assign({}, clean[scope], {hdr:true})
            if (!scope.startsWith("pc-")) continue
            for (const key of ["fullscreen", "exclusive", "shortcuts", "combined", "keepStreaming"])
                if (typeof presets[scope]?.[key] === "boolean")
                    clean[scope] = Object.assign({}, clean[scope], {[key]:presets[scope][key]})
            for (const field of quickPlayback) {
                const value = savedOption(presets[scope], field.key)
                if (validOption(field, value)) clean[scope] = Object.assign({}, clean[scope], {[field.key]:value})
            }
        }
        presets = clean
        const options = {}
        for (const field of [...playbackOptions, ...statisticsOptions]) {
            const value = savedOption(playback, field.key)
            options[field.key] = validOption(field, value) ? value : field.fallback
        }
        playback = options
    }
    readonly property var destination: target ? displays.find(d => d.key === target)
        : displays.find(d => d.device === here) || displays[0]
    readonly property string computerKey: "pc-" + (selected.id || "")
    property string hostScreen: ""
    readonly property string layoutKey: peer ? previewLayout(peer) : ""
    onLayoutKeyChanged: if (panel === "choose") beside?.checkScreens()
    // Unrelated peer status updates must not reset an open source picker.
    readonly property string screenList: JSON.stringify(peer?.screens || [])
    readonly property var sources: {
        const screens = JSON.parse(screenList)
        return screens.map((s,i) => ({
            id: s.id,
            name: !s.name ? qsTr("Monitor %1").arg(i + 1)
                : screens.some(other => other.id !== s.id && other.name === s.name)
                    ? qsTr("%1 · %2").arg(s.name).arg(i + 1) : s.name
        }))
    }
    onSourcesChanged: if (panel === "choose" && !hostScreen && sources.length) hostScreen = sources[0].id
    readonly property string sourceId: replacement ? "" : hostScreen
    readonly property int sourceIndex: sourceId ? sources.findIndex(s => s.id === sourceId) : 0
    readonly property bool needsDisplay: !!peer?.screenMaker && !sources.length
    readonly property bool validSource: !peer?.screensChanging && sourceIndex >= 0 && (!beside || beside.valid)
                                        && (replacement ? replacement.valid : !needsDisplay)
    readonly property string sourceName: replacement ? replacement.name
        : needsDisplay ? qsTr("No monitor connected")
        : sourceIndex < 0 ? qsTr("Screen unavailable") : sources[sourceIndex]?.name || qsTr("Main monitor")
    readonly property string primaryKey: computerKey + "-" + (sourceId || replacement?.key || "main")
    readonly property var base: ({resolution, fps, bitrate})
    function localQualityFor(local) {
        return Object.assign({}, base, presets["screen-" + (local?.key || "")])
    }
    readonly property var localQuality: localQualityFor(destination)
    function qualityFor(local, key) {
        const q = localQualityFor(local)
        if (presets[key]?.resolution) delete q.pixelWidth
        return Object.assign(q, presets[key])
    }
    readonly property var streamQuality: qualityFor(destination, primaryKey)
    // Keep an explicit choice through hotplug until the user selects a different monitor.
    onDisplaysChanged: if (panel !== "choose" && !displays.some(d => d.key === target)) target = ""
    function changeQuality(scope, field, value, pixelWidth) {
        const next = Object.assign({}, presets)
        const changes = Object.assign({}, next[scope])
        if (field === "resolution") {
            if (value && !validSize(pixelWidth ?? streamWidth(value), value)) return
            if (value && pixelWidth && pixelWidth !== streamWidth(value)) changes.pixelWidth = pixelWidth
            else delete changes.pixelWidth
        }
        if (value) changes[field] = value
        else delete changes[field]
        if (Object.keys(changes).length) next[scope] = changes
        else delete next[scope]
        presets = next
    }
    signal connectRequested(var request)
    signal previewRequested(string peer, bool all, string screen)
    signal startupRequested(bool enabled)
    signal wakeRequested(string id)
    signal networkRequested()
    signal disconnectRequested()
    signal showViewer(string session)
    signal disconnectViewer(string session)
    signal stopAllRequested()
    signal stopSharingRequested()
    signal pauseRequested(bool enabled)
    signal hostingRequested(int hours)
    signal ruleRequested(string id, string rule, string password)
    signal answerRequested(string id, string certificate, bool allow, bool joining, string password)
    signal credentialSubmitted(string value)
    signal joinRequested(bool retry)
    signal hiveRequested(var command)
    signal welcomeRequested(var request)
    signal guestAnswered(string id, bool yes)
    signal closeRequested()

    property string panel
    property int settingsSection
    readonly property bool localPage: settingsPage && settingsSection === 1
    function openHost() {
        settingsSection = 1
        panel = "settings"
    }
    readonly property bool hivePage: panel === "hive"
    readonly property bool settingsPage: panel === "settings"
    readonly property var ownPage: features.find(f => f.page && panel === "page " + f.name) || null
    readonly property bool dialog: panel && !hivePage && !settingsPage && !ownPage
    onHiveChanged: if (!hive?.self && hivePage && views) panel = ""
    // Without "Viewer" there are no computers to open, so something else comes first.
    readonly property string firstPage: views ? "" : features.some(f => f.page) ? "page " + features.find(f => f.page).name : "hive"
    onFirstPageChanged: if (!panel || (hivePage && !views)) panel = firstPage
    readonly property bool launcherVisible: Window.visibility !== Window.Hidden && Window.visibility !== Window.Minimized
    property var selected: ({})
    readonly property var peer: computers.find(pc => pc.id === selected.id)
    readonly property string peerName: peer?.name || selected.name || ""
    property string picture: "art/night.png"
    property rect tileRect
    property bool connecting
    property bool leaving
    property bool warming
    property bool desktopInactive
    property bool interrupted
    property string lastMonitor
    property string lastSource
    readonly property bool playing: (!presented && (connecting || (watching !== "" && !browsing))) || interrupted
    readonly property bool available: !!peer?.online
    readonly property bool compact: width <= 1050
    // For the pages of the features.
    readonly property int speed: Look.speed
    readonly property string quality: qualityLabel(streamQuality)

    readonly property bool atTile: stage.progress === 0
    onAtTileChanged: if (atTile && !connecting) stage.picture = stage.detail = ""
    // What the moving picture shows besides the snapshots above.
    readonly property var stagePictures: [stage.picture, stage.detail]

    // One picture per tile and one per opened chooser. More often only if the user wants it, and only while they can see it.
    property int previewRefresh: 0
    property int previewBlur: 0
    readonly property real softness: [0, 0.15, 0.4, 0.9][previewBlur] ?? 0
    property var previews: ({})
    property var stale: ({})
    Timer {
        interval: root.previewRefresh * 1000; repeat: true
        running: interval > 0 && root.previewReady && !root.panel
        onTriggered: {
            for (const pc of root.computers) root.stale[pc.id] = true
            root.nextPreview()
            root.ownPictureRequested()
        }
    }
    property var pendingPreview: null
    property bool wantScreens
    readonly property bool showPreviews: serviceReady && launcherVisible && (!presented || browsing)
    readonly property bool previewReady: showPreviews && !busy && !playing && !leaving && atTile
    // The picture a stream opened from. It bridges opening and closing, and goes as soon as access to it does.
    property var snapshots: ({})
    function canKeepFrame(id) {
        return computers.some(p => p.id === id && p.online && p.canPreview && !p.blurred)
    }
    property var misses: ({})
    property string resting
    Timer { id: retryPreview; interval: 2500; onTriggered: { root.resting = ""; root.nextPreview() } }
    function previewLayout(pc) { return JSON.stringify([pc.blurred, pc.screenMaker, pc.screensChanging, pc.sharing, pc.screens]) }
    function previewFor(pc, screen, fallback) {
        if (!pc?.online || !pc.canPreview) return fallback
        const kept = snapshots[pc.id]
        // The last picture of a stream stays until the next one arrives, so nothing jumps when it lands.
        return previews[pc.id]?.images[screen] || (kept?.screen === screen && kept.image) || fallback
    }
    function nextPreview() {
        if (pendingPreview || !previewReady) return
        const all = panel === "choose"
        if (panel && !(all && wantScreens)) return
        const pc = all ? peer : computers.find(p => p.online && p.canPreview && (!previews[p.id] || stale[p.id]) && p.id !== resting)
        if (!pc?.online || !pc.canPreview || pc.id === resting) return
        if (all) wantScreens = false
        delete stale[pc.id]
        pendingPreview = {id:pc.id, all, layout:previewLayout(pc)}
        previewRequested(pc.id, all, "")
    }
    function receivePreview(result) {
        const job = pendingPreview
        pendingPreview = null
        if (showPreviews && job && !job.discard && job.id === result.id && job.all === result.all &&
                (!job.all || (panel === "choose" && peer?.id === job.id)) &&
                computers.some(p => p.id === job.id && p.online && p.canPreview)) {
            // The other PC may be busy or still changing its screens. Ask a few more times before settling for artwork.
            const missed = Object.keys(result.images).length ? 0 : (misses[job.id] || 0) + 1
            misses[job.id] = missed
            if (missed && previews[job.id]) misses[job.id] = 0  // A refresh that failed keeps what is there.
            else if (missed && missed < 4) {
                if (job.all) wantScreens = true
                resting = job.id
                retryPreview.restart()
            } else {
                previews = Object.assign({}, previews, {[job.id]:{images:result.images,layout:job.layout}})
                // If the other PC then changes its screens, the tile falls back to this picture and not to an older one.
                const kept = snapshots[job.id], fresh = kept && result.images[kept.screen]
                if (fresh) snapshots = Object.assign({}, snapshots, {[job.id]:{screen:kept.screen, image:fresh}})
            }
        }
        Qt.callLater(nextPreview)
    }
    // The large picture for the stream that is opening.
    function receiveOpening(result) {
        if (connecting && result.id === selected.id && canKeepFrame(result.id))
            stage.detail = Object.values(result.images)[0] || ""
    }
    function keepSnapshots(wanted) {
        const left = {}
        for (const id of Object.keys(snapshots)) if (wanted(id)) left[id] = snapshots[id]
        if (Object.keys(left).length !== Object.keys(snapshots).length) snapshots = left
    }
    function resetPreviews() {
        previews = {}
        misses = {}
        keepSnapshots(id => streams.some(s => s.peer === id) || (id === selected.id && (busy || connecting)))
        if (pendingPreview) pendingPreview.discard = true
        wantScreens = panel === "choose"
    }
    onShowPreviewsChanged: if (!showPreviews) resetPreviews()
    onServiceReadyChanged: if (!serviceReady) {
        pendingPreview = null
        if (prompt.setting) prompt.cancel()
    }
    onPreviewReadyChanged: if (previewReady) Qt.callLater(nextPreview)

    // This PC as others see it, for its own card. Taken just before this window opens.
    property string ownPicture
    signal ownPictureRequested()

    function returnToTile(peerId) {
        panel = ""
        incoming = []
        challenge = ""
        prompt.secret.clear()
        busy = connecting = interrupted = leaving = false
        watching = ""
        browsing = presented = false
        // A minimized viewer has no visible frame. Restart can still use its tile artwork.
        if (peerId && atTile) land(peerId)
    }

    function tileOf(id) {
        for (let i = 0; i < body.tiles.count; ++i) if (body.tiles.itemAt(i)?.pc.id === id) return body.tiles.itemAt(i)
        return null
    }
    // One line about what is happening right now.
    function progressText(step) {
        const own = step === "screens" && features.map(f => (f.chosen || f.replacement) && f.doing?.(peerName)).find(t => t)
        return own || ({ask: qsTr("Contacting %1…"), again: qsTr("Retrying %1…"),
                        prepare: qsTr("Preparing %1…"), screens: qsTr("Setting up screens on %1…"),
                        host: qsTr("Starting video on %1…"), connect: qsTr("Opening stream from %1…"),
                        picture: qsTr("Waiting for the first picture from %1…")}[step] || qsTr("Connecting to %1…")).arg(peerName)
    }
    function findTile() {
        const tile = tileOf(stage.peerId)
        if (tile) tileRect = tile.mapToItem(root, 0, 0, tile.width, tile.height)
    }
    // The viewer still shows its last picture. Put the same one behind it, then shrink that into its tile, where it stays.
    function cover(id, device, last) {
        panel = ""
        interrupted = false
        stage.peerId = id
        stage.detail = ""
        const pc = computers.find(p => p.id === id)
        stage.picture = tileOf(id)?.art || picture
        if (last && canKeepFrame(id))
            snapshots = Object.assign({}, snapshots, {[id]:{screen:snapshots[id]?.screen || pc.screens?.[0]?.id || "", image:last}})
        if (!animationsEnabled) return
        stage.displayKey = device && displays.find(d => d.device === device && d.area)?.key || ""
        leaving = true
        stage.fill()
    }
    // The other PC ended the stream, so there is no last picture to take over. Come back from where the stream was all the same.
    function land(id) {
        if (!animationsEnabled || stage.progress > 0 || interrupted) return
        stage.displayKey = ""
        stage.detail = ""
        stage.peerId = id
        findTile()
        stage.origin = tileRect
        stage.picture = tileOf(id)?.art || picture
        stage.run(1, 0)
    }
    function uncover() {
        watching = ""
        browsing = presented = false
        leaving = false
    }

    function openComputer(tile, quick) {
        if (tile.stream) {
            showViewer(tile.stream.session)
            return
        }
        pendingOptions = {}
        selected = {id: tile.pc.id, name: tile.pc.name}
        resetSource()
        target = ""
        hostScreen = tile.pc.screens?.[0]?.id || ""
        picture = tile.art
        tileRect = tile.mapToItem(root, 0, 0, tile.width, tile.height)
        // Play uses the same automatic virtual display as the chooser on a headless PC.
        if (quick && available && validSource) launch(tileRect, true)
        else panel = "choose"
    }
    function launch(origin, quick = false) {
        if (!available || busy || playing || !destination || !validSource) return
        if (Object.keys(pendingOptions).length)
            presets = Object.assign({}, presets, {[computerKey]:streamOptions})
        watching = ""
        browsing = false
        seenFailure = failure?.session || ""
        legend.tip.next()
        lastMonitor = destination.key
        lastSource = primaryKey
        snapshots = Object.assign({}, snapshots, {[selected.id]:{screen:sourceId, image:previewFor(peer, sourceId, "")}})
        stage.peerId = selected.id
        stage.rest()
        stage.picture = picture
        stage.detail = ""
        // Fill the monitor the stream will cover. A PC that may ask for a PIN needs this window for its question.
        stage.displayKey = openFullscreen && peer.canPreview && destination.area ? destination.key : ""
        stage.origin = origin
        // Ask before the session begins. It takes a fraction of the time the stream needs.
        if (canKeepFrame(selected.id) && sourceId) previewRequested(selected.id, false, sourceId)
        connecting = true
        panel = ""
        const q = streamQuality
        // A shared virtual screen can disappear before the previous viewer finishes closing.
        const screen = quick && peer.sharing && !several ? "" : sourceId
        const first = streamRoute(screen, destination, q, replacement?.route)
        connectRequested(Object.assign({id:selected.id, fullscreen:openFullscreen, exclusive:openExclusive, desktop:false, shortcuts:openShortcuts, keepStreaming,
                                        routes:[first, ...(beside?.routes || [])]}, several && {shown:beside.shown}))
        if (!busy) connecting = false
    }
    onBusyChanged: if (!busy) Qt.callLater(() => { if (!busy) connecting = false })
    onLauncherVisibleChanged: {
        if (launcherVisible && interrupted && animationsEnabled) stage.run(0, 1)
        if (!launcherVisible) {
            Look.activePopup?.close()
            prompt.setting = null
            prompt.secret.clear()
            if (Window.visibility === Window.Minimized && (connecting || busy || interrupted)) disconnectRequested()
        }
    }
    onComputersChanged: {
        const kept = {}
        for (const pc of computers) {
            if (!pc.online || !pc.canPreview) continue
            if (previews[pc.id]?.layout === previewLayout(pc)) kept[pc.id] = previews[pc.id]
        }
        previews = kept
        keepSnapshots(canKeepFrame)
        if (!canKeepFrame(stage.peerId)) stage.detail = ""
        if (pendingPreview && !computers.some(p => p.id === pendingPreview.id && p.online && p.canPreview
                                               && previewLayout(p) === pendingPreview.layout))
            pendingPreview.discard = true
        if (panel === "choose" && !kept[selected.id] && (!pendingPreview?.all || pendingPreview.discard)) wantScreens = true
        Qt.callLater(nextPreview)
        if (prompt?.setting?.id && !computers.some(pc => pc.id === prompt.setting.id))
            prompt.setting = null
    }
    onWatchingChanged: {
        if (watching) connecting = false
        else if (!browsing) {
            panel = ""
            if (!interrupted) ended.restart()
        }
    }
    onPanelChanged: {
        if (!panel && firstPage) return void(panel = firstPage)
        Look.activePopup?.close()
        wantScreens = panel === "choose"
        if (wantScreens || settingsPage) {
            if (views) listSpeakers()
            featurePage("Microphone")?.refresh()
        }
        if (pendingPreview?.all) pendingPreview.discard = true
        Qt.callLater(nextPreview)
        // Leaving the PC that failed also leaves its message behind.
        if (failure && !showsFailure()) seenFailure = failure.session
        if (panel) {
            ended.stop()
            if (settingsPage) {
                settings.view.resetScroll()
                root.forceActiveFocus()
            } else if (hivePage) {
                hiveView.contentY = 0
                root.forceActiveFocus()
            } else if (ownPage) root.forceActiveFocus()
            else {
                shade.box.page = panel
                if (panel === "choose" && available) shade.mainAction.forceActiveFocus()
                else shade.dismiss.forceActiveFocus()
            }
        } else root.forceActiveFocus()
    }
    Keys.onEscapePressed: {
        if (Look.activePopup) Look.activePopup.close()
        else if (settingsPage && settings.view.advanced) settings.view.advanced = false
        else if (panel && panel !== firstPage) panel = ""
        else if (connecting || interrupted) disconnectRequested()
        else closeRequested()
    }
    onInterruptedChanged: {
        if (!interrupted) return
        stage.displayKey = ""
        findTile()
        stage.origin = tileRect
    }
    onChallengeChanged: if (challenge) stage.displayKey = ""
    Shortcut { sequence: "Ctrl+Shift+Alt+Q"; context: Qt.ApplicationShortcut; enabled: root.playing || root.streams.length > 0; onActivated: root.stopAllRequested() }
    Binding { target: Look; property: "animations"; value: root.animationsEnabled }
    function askPassword(pc) { prompt.setting = pc || {id: ""} }
    function reveal(view, item) {
        const y = item.mapToItem(view.contentItem, 0, 0).y
        if (y < view.contentY || y + item.height > view.contentY + view.height)
            view.contentY = Math.max(0, Math.min(view.contentHeight - view.height, y - 20))
    }
    // How much of the top edge moves the window. A dialog may reach up to it.
    readonly property int header: Look.activePopup ? 0 : dialog ? 12 : 40
    readonly property real headerWidth: captions.x

    Item {
        id: home
        anchors.fill: parent
        enabled: !root.dialog && (!root.playing || root.panel !== "")
        layer.enabled: (shade.visible || prompt.visible || hiveView.managing) && GraphicsInfo.api !== GraphicsInfo.Software
        // The cards beside a chosen PC lie right over the other tiles.
        layer.effect: MultiEffect { blurEnabled: true; blur: 0.2 + 0.8 * shade.opacity * (shade.box.chooser ? 1 : 0); blurMax: 40 }
        Sidebar { id: sidebar; root: root; width: root.compact ? 82 : 226; height: parent.height }
        Computers {
            id: body
            root: root; stage: stage
            x: sidebar.width + (root.width - sidebar.width - width) / 2
            width: Math.round(Math.min(1160, (root.width - sidebar.width) * 0.91))
            height: parent.height
        }
        Preferences { id: settings; root: root; anchors.fill: parent; column: body.x; columnWidth: body.width }

        HivePage {
            id: hiveView
            root: root
            x: body.x; width: body.width; height: parent.height
        }
        Loader {
            x: body.x; width: body.width; height: parent.height
            sourceComponent: root.ownPage?.page || null
        }
    }

    // A connection or remote agent should remain visible even when a conversation is muted.
    readonly property var messengerPage: featurePage("Messenger")
    function notifyActivity(title, text, peer, viewer) {
        const previous = activity.visible ? activity.messages : []
        if (peer && previous.some(item => item.peer === peer && item.text === text)) return
        lookAround()
        activity.sender = title
        activity.messages = previous.filter(item => (!peer || item.peer !== peer) && (!viewer || item.viewer !== viewer))
                                    .concat([{text, peer, viewer}]).slice(-4)
        activity.place()
        if (!activity.visible) activity.contentItem.opacity = 0
        activity.visible = true
        activity.fadeTo(1)
        expire.restart()
    }
    Timer { id: expire; interval: 8000; onTriggered: activity.dismissed() }
    Balloon {
        id: activity
        objectName: "activityNotice"
        home: root
        theme: stackWith?.theme ?? root.messengerPage?.styleOf("") ?? 0
        stackWith: root.messengerPage?.bubble.visible ? root.messengerPage.bubble : null
        onOpened: { root.revealRequested(); dismissed() }
        onDismissed: { expire.stop(); if (root.animationsEnabled) fadeTo(0); else visible = false }
        onFaded: visible = false
    }

    Chooser { id: shade; root: root }

    // While the chooser is open, dim the whole monitor like the launcher itself. Home keeps this right behind it.
    Window {
        id: dimmer
        objectName: "dimmer"
        // Never owned by the launcher. Windows would then place it in front.
        transientParent: null
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowDoesNotAcceptFocus | Qt.NoDropShadowWindowHint
        color: "transparent"
        x: root.Screen.virtualX; y: root.Screen.virtualY
        width: root.Screen.width; height: root.Screen.height
        visible: root.launcherVisible && root.Window.visibility !== Window.Maximized && scrim.opacity > 0
        // Some window systems activate it anyway. The keyboard belongs to the chooser.
        onActiveChanged: if (active) root.Window.window.requestActivate()
        Rectangle {
            id: scrim
            anchors.fill: parent; color: shade.color
            opacity: root.dialog ? 1 : 0
            Behavior on opacity { NumberAnimation { duration: Look.speed } }
        }
        MouseArea { anchors.fill: parent; enabled: root.dialog && !shade.adding.busy; onClicked: root.panel = "" }
        PopupGuard {}
    }

    // A fullscreen stream grows over its whole monitor. Everything else stays inside the launcher.
    Window {
        id: curtain
        objectName: "curtain"
        flags: Qt.Window | Qt.FramelessWindowHint | Qt.NoDropShadowWindowHint
               | (!root.playing || root.leaving ? Qt.WindowTransparentForInput : 0)
        color: "transparent"
        x: stage.display?.area.x ?? root.Screen.virtualX; y: stage.display?.area.y ?? root.Screen.virtualY
        width: stage.display?.area.width || 1; height: stage.display?.area.height || 1
        visible: root.warming || (!!stage.display && stage.showing && root.launcherVisible && !prompt.visible)
        Loader {
            active: root.warming
            sourceComponent: Portrait { width: 1; height: 1; art: "art/night.png"; soft: 0.3; surround: "transparent"; opacity: 0.01 }
        }
        onClosing: event => { event.accepted = false; root.disconnectRequested() }
    }

    Stage { id: stage; root: root; curtain: curtain }

    // The shortcut, a tip and the current step while a stream opens. They have a window of their own in front of everything,
    // so the stream appears below them and they can fade away instead of vanishing behind it.
    Window {
        id: ribbon
        objectName: "ribbon"
        transientParent: null
        flags: Qt.Tool | Qt.FramelessWindowHint | Qt.NoDropShadowWindowHint | Qt.WindowDoesNotAcceptFocus
               | (legend.leaving ? Qt.WindowTransparentForInput : 0)
        color: "transparent"
        readonly property var launcher: root.Window.window
        readonly property rect area: !legend.shown ? Qt.rect(root.Screen.virtualX, root.Screen.virtualY, 1, 1)
            : stage.display?.area ?? Qt.rect(launcher?.x || 0, launcher?.y || 0, root.width, root.height)
        x: area.x; y: area.y + area.height - height
        width: area.width; height: Math.ceil(area.height / 2)
        visible: root.warming || (legend.shown && legend.apart)
        // Someone who turns to another program meanwhile gets that one in front. The stream itself also takes the focus,
        // but then it reports its picture within a moment.
        readonly property bool active: Qt.application.state === Qt.ApplicationActive
        property bool ahead: true
        onActiveChanged: if (active) ahead = true
        onVisibleChanged: if (visible) ahead = true
        Timer { interval: 400; running: ribbon.visible && !ribbon.active && !legend.leaving; onTriggered: ribbon.ahead = false }
        Rectangle { width: 1; height: 1; opacity: 0.01; visible: root.warming }
    }

    Legend { id: legend; root: root; ribbon: ribbon; stage: stage; hole: hole; covered: prompt.visible }
    Item {
        id: hole
        parent: legend.parent
        anchors.fill: legend
        visible: false
        layer.enabled: legend.layer.enabled
        RectangularShadow {
            readonly property real reach: 60 + legend.width * 0.3 * legend.bite
            x: legend.spot.x - reach; y: legend.spot.y - reach
            width: reach * 2; height: reach * 2; radius: reach; blur: reach
            color: Qt.rgba(0, 0, 0, Math.min(1, legend.bite * 3))
        }
    }
    Prompt { id: prompt; root: root }
    Timer { id: ended; interval: 2600 }
    Timer { interval: 15000; running: root.failureHere && message.visible; onTriggered: root.seenFailure = root.failure.session }
    Message { id: message; root: root; over: ended.running }

    Row {
        id: captions
        x: parent.width - width - 8; y: 7; z: 10
        spacing: 2
        visible: !root.Window.window || root.Window.visibility !== Window.FullScreen
        Caption { objectName: "minimizeWindow"; glyph: "\ue921"; Accessible.name: qsTr("Minimize"); onClicked: root.Window.window.showMinimized() }
        Caption {
            objectName: "maximizeWindow"
            readonly property bool full: root.Window.visibility === Window.Maximized
            glyph: full ? "\ue923" : "\ue922"
            Accessible.name: full ? qsTr("Restore") : qsTr("Maximize")
            onClicked: full ? root.Window.window.showNormal() : root.Window.window.showMaximized()
        }
        Caption { objectName: "closeWindow"; glyph: "\ue8bb"; hover: "#e0c42b3c"; Accessible.name: qsTr("Close"); onClicked: root.Window.window.close() }
    }
}
