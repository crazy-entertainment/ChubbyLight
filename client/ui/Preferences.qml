pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

Item {
    id: settings
    required property var root
    // Where the pages of this window have their contents.
    required property real column
    required property real columnWidth
    readonly property alias view: preferences
    // Only what this PC has gets a tab. Without "Host" others can still be allowed to do something here.
    readonly property var tabs: [
        {section:0, text:qsTr("Client"), shown:root.views},
        {section:1, text:root.hosts ? qsTr("Host") : qsTr("Access"), shown:root.hosts || root.features.some(f => f.hostPanel && !f.general)},
        {section:3, text:qsTr("Features"), shown:root.catalog.length > 0},
        {section:2, text:qsTr("General"), shown:true}
    ].filter(tab => tab.shown)
    onTabsChanged: if (!tabs.some(tab => tab.section === root.settingsSection)) root.settingsSection = tabs[0].section
    function switchTab(index) {
        Look.activePopup?.close()
        root.settingsSection = index
        preferences.resetScroll()
    }
    Item {
        id: settingsHead
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => preferences.scroll(event)
        }
        // Keep the section and what it applies to in view while its options scroll.
        visible: root.settingsPage || opacity > 0; enabled: root.settingsPage
        opacity: root.settingsPage ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Look.speed } }
        x: settings.column; width: settings.columnWidth; height: 210
        Label {
            y: 42; height: 43; text: qsTr("Settings")
            font.bold: true; font.pixelSize: 32; font.letterSpacing: -1
        }
        Label {
            objectName: "settingsScope"
            y: 88; width: parent.width; color: "#b9bbcc"
            text: [qsTr("Watching on %1"), root.hosts ? qsTr("Streaming from %1") : qsTr("Access to %1"),
                   qsTr("App settings on %1"), qsTr("What %1 can do")][root.settingsSection].arg(root.localName)
        }
        Rectangle {
            y: 137; width: parent.width; height: 54; radius: 14; color: "#181920"; border.color: "#30313d"
            Row {
                anchors.fill: parent; anchors.margins: 5
                Repeater {
                    model: settings.tabs.length
                    Press {
                        id: tabChoice
                        required property int index
                        readonly property var tab: settings.tabs[index] || ({section:-1, text:""})
                        readonly property bool active: root.settingsSection === tab.section
                        objectName: "settingsTab" + tab.section
                        width: parent.width / settings.tabs.length; height: parent.height
                        text: tab.text
                        Accessible.role: Accessible.PageTab
                        Accessible.selected: active
                        onClicked: settings.switchTab(tab.section)
                        background: Rectangle {
                            color: tabChoice.active ? "#393352" : tabChoice.hovered ? "#242531" : "transparent"
                            radius: 10
                            Behavior on color { ColorAnimation { duration: Look.speed } }
                        }
                        contentItem: Label {
                            text: tabChoice.text; font.weight: 600; horizontalAlignment: Text.AlignHCenter
                        }
                    }
                }
            }
        }
    }
    Flickable {
        id: preferences
        function resetScroll() {
            glide.stop()
            cancelFlick()
            contentY = 0
        }
        function scroll(event) {
            if (Look.activePopup || (!event.pixelDelta.y && !event.angleDelta.y)) {
                event.accepted = false
                return
            }
            cancelFlick()
            const precise = event.pixelDelta.y !== 0
            const distance = precise ? event.pixelDelta.y : event.angleDelta.y / 120 * (Qt.styleHints.wheelScrollLines || 3) * 48
            const start = glide.running && !precise ? glide.to : contentY
            glide.stop()
            const end = Math.max(0, Math.min(contentHeight - height, start - distance))
            if (precise || !Look.animations) contentY = end
            else { glide.to = end; glide.start() }
            event.accepted = true
        }
        NumberAnimation {
            id: glide; target: preferences; property: "contentY"
            duration: 125; easing.type: Easing.OutCubic
        }
        onMovementStarted: glide.stop()
        WheelHandler {
            target: null
            acceptedDevices: PointerDevice.Mouse | PointerDevice.TouchPad
            onWheel: event => preferences.scroll(event)
        }
        // Keyboard users see what they reach.
        readonly property Item focused: Window.activeFocusItem
        onFocusedChanged: {
            if (!settings.root.settingsPage || !focused?.visualFocus) return
            let item = focused
            while (item && item !== pages) item = item.parent
            if (item) settings.root.reveal(preferences, focused)
        }
        objectName: "preferences"
        property alias advanced: playbackPanel.expanded
        Connections {
            target: root
            function onSettingsSectionChanged() { preferences.resetScroll() }
        }
        enabled: root.settingsPage
        visible: root.settingsPage || opacity > 0
        opacity: root.settingsPage ? 1 : 0
        Behavior on opacity { NumberAnimation { duration: Look.speed } }
        x: settings.column - 6; y: settingsHead.height; width: settings.columnWidth + 12; height: parent.height - y
        contentHeight: pages.height + 38
        clip: true; boundsBehavior: Flickable.StopAtBounds
        C.ScrollBar.vertical: C.ScrollBar {}
        Column {
            id: pages
            x: 6; width: settings.columnWidth; spacing: 18
            topPadding: 4
            HivePanel {
                visible: root.settingsSection === 0
                MonitorMap { id: monitors; root: settings.root; width: parent.width }
                HiveRow {
                    visible: !!monitors.current
                    title: monitors.current?.title || ""
                    detail: [monitors.describe(monitors.current), root.playback.codec === 1 ? qsTr("HDR requires HEVC or AV1.") : ""].filter(Boolean).join(" · ")
                    Toggle {
                        objectName: "hdr"
                        text: qsTr("HDR")
                        readonly property string scope: "screen-" + (monitors.current?.key || "")
                        enabled: root.playback.codec !== 1
                        opacity: enabled ? 1 : 0.55
                        Accessible.name: qsTr("HDR · %1").arg(monitors.current?.title || "")
                        on: enabled && !!root.presets[scope]?.hdr
                        onClicked: root.changeQuality(scope, "hdr", !on)
                    }
                }
                QualityForm {
                    root: settings.root
                    display: monitors.current
                    visible: !!monitors.current
                    width: parent.width; bottomPadding: 16
                }
            }
            HivePanel {
                visible: root.settingsSection === 0
                id: playbackPanel
                heading: qsTr("Advanced playback & input")
                buttonName: "advanced"
                HiveRow {
                    id: shortcutSetting
                    title: qsTr("Send system shortcuts to the remote PC")
                    detail: qsTr("Send the Windows key, Alt+Tab and Alt+F4 to the remote PC.")
                    pinHome: settings.root; pinKey: "shortcuts"
                    Toggle {
                        objectName: "defaultShortcuts"
                        Accessible.name: shortcutSetting.title
                        on: !!root.presets.defaults?.shortcuts
                        onClicked: root.setDefault("shortcuts", !on)
                    }
                }
                HiveRow {
                    id: closing
                    title: root.keepStreamingTitle
                    detail: qsTr("Resume from the PC’s tile. Choose Disconnect to end the stream.")
                    pinHome: settings.root; pinKey: "keepStreaming"
                    Toggle {
                        objectName: "defaultClose"
                        Accessible.name: closing.title
                        Accessible.description: closing.detail
                        on: !!root.presets.defaults?.keepStreaming
                        onClicked: root.setDefault("keepStreaming", !on)
                    }
                }
                Repeater {
                    model: root.features.filter(f => f.optionTitle)
                    HiveRow {
                        id: featureOption
                        required property var modelData
                        title: modelData.optionTitle; detail: modelData.optionDetail
                        pinHome: settings.root; pinKey: "option-" + modelData.name
                        Toggle {
                            objectName: "default-" + featureOption.modelData.name
                            Accessible.name: featureOption.title
                            on: !!root.presets.defaults?.[featureOption.pinKey]
                            onClicked: root.setDefault(featureOption.pinKey, !on)
                        }
                    }
                }
                Repeater {
                    model: root.playbackOptions
                    HiveRow {
                        id: setting
                        required property var modelData
                        readonly property string key: modelData.key
                        title: modelData.title; detail: modelData.detail
                        pinHome: settings.root; pinKey: key
                        readonly property bool available: key !== "pacing" || root.playback.vsync
                        opacity: available ? 1 : 0.55
                        Picker {
                            visible: !!setting.modelData.choices
                            objectName: "pick-" + setting.key
                            Accessible.name: setting.title
                            model: setting.modelData.choices || []
                            currentIndex: setting.modelData.choices ? root.playback[setting.key] : -1
                            onActivated: i => root.changePlayback(setting.key, i)
                        }
                        Toggle {
                            visible: !setting.modelData.choices
                            objectName: "toggle-" + setting.key
                            Accessible.name: setting.title
                            enabled: setting.available
                            on: enabled && !!root.playback[setting.key]
                            onClicked: root.changePlayback(setting.key,!on)
                        }
                    }
                }
            }
            HivePanel {
                visible: root.settingsSection === 0
                HiveRow {
                    title: qsTr("Stream speakers")
                    detail: qsTr("Where you hear new streams on this PC. Other apps keep their own output.")
                    AudioPicker { home: settings.root; input: false }
                }
                HiveRow {
                    visible: !!root.featurePage("Microphone")
                    title: qsTr("Your microphone")
                    detail: root.featurePage("Microphone")?.stopped ? qsTr("Microphone sharing is off in Host settings.")
                        : qsTr("Used across streams when an allowed host requests your voice. Off stops sharing your voice.")
                    AudioPicker { home: settings.root; input: true }
                }
            }
            StatisticsPanel { root: settings.root; visible: settings.root.settingsSection === 0 }
            Rectangle {
                visible: root.localPage && root.hosts
                width: parent.width; height: 327
                color: "#1b1c25"; radius: 16; border.color: "#30313d"
                Rectangle {
                    x: 21; y: 21; width: parent.width - 42; height: 70
                    radius: 13; color: privacy.hovered ? "#30313d" : "#23242c"
                    Label {
                        x: 15; height: parent.height
                        text: "\uea18"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 18; color: "#bbabff"
                    }
                    Label { x: 46; y: 14; font.weight: 650; text: qsTr("Pause hosting until I resume") }
                    Label {
                        x: 46; y: 38; color: "#b9bbcc"; font.pixelSize: 13
                        text: qsTr("End incoming streams and hide this PC’s previews.")
                    }
                    Toggle {
                        id: privacy
                        objectName: "privacy"
                        Accessible.name: qsTr("Pause hosting until I resume")
                        anchors.fill: parent
                        trailing: true
                        on: root.paused
                        enabled: root.serviceReady
                        onClicked: root.pauseRequested(!root.paused)
                    }
                }
                Item {
                    x: 21; y: 114; width: parent.width - 42; height: 44
                    Label { font.weight: 650; text: qsTr("Pause timer") }
                    Label {
                        y: 25; width: timerChoice.x - 12
                        color: "#b9bbcc"; font.pixelSize: 13
                        text: root.pauseMinutes < 0 ? qsTr("Paused until Windows restarts.")
                            : root.pauseMinutes > 0 ? qsTr("Paused for %1 more min.").arg(root.pauseMinutes)
                            : qsTr("Temporarily stop incoming streams.")
                    }
                    Picker {
                        id: timerChoice
                        anchors.right: parent.right
                        objectName: "hostingTimer"
                        enabled: root.serviceReady
                        Accessible.name: qsTr("Pause hosting")
                        model: [qsTr("Off"), qsTr("1 hour"), qsTr("2 hours"), qsTr("3 hours"), qsTr("4 hours"), qsTr("Until Windows restarts")]
                        currentIndex: root.pauseMinutes < 0 ? 5 : Math.ceil(root.pauseMinutes / 60)
                        displayText: root.pauseMinutes ? qsTr("Paused") : qsTr("Off")
                        onActivated: i => root.hostingRequested(i === 5 ? -1 : i)
                    }
                }
                Item {
                    x: 21; y: 185; width: parent.width - 42; height: 44
                    Label { font.weight: 650; text: qsTr("Screen snapshots shared with other devices") }
                    Label {
                        y: 25; width: previews.x - 12; color: "#b9bbcc"; font.pixelSize: 13
                        text: qsTr("Devices with instant access see a picture of your screen before they connect.")
                    }
                    Picker {
                        id: previews
                        anchors.right: parent.right
                        objectName: "hostPreviews"; enabled: root.serviceReady
                        Accessible.name: qsTr("Screen snapshots shared with other devices")
                        readonly property var modes: ["normal", "blur", "hide"]
                        model: [qsTr("Show"), qsTr("Blur"), qsTr("Hide")]
                        currentIndex: modes.indexOf(root.previewMode)
                        onActivated: i => {
                            currentIndex = Qt.binding(() => modes.indexOf(root.previewMode))
                            root.previewModeRequested(modes[i])
                        }
                    }
                }
                AccessRule { root: settings.root; y: 255; objectName: "defaultRule" }
            }
            HivePanel {
                visible: root.localPage && root.hosts && root.computers.length > 0
                heading: qsTr("Override sign-in by device")
                buttonName: "deviceRules"
                Repeater {
                    model: root.computers.length
                    Item {
                        id: row
                        required property int index
                        width: parent.width; height: 68
                        AccessRule {
                            root: settings.root; x: 0; y: 12; width: parent.width
                            pc: root.computers[row.index]
                            objectName: "rule-" + target
                        }
                    }
                }
            }
            HivePanel {
                visible: root.localPage && root.hosts && root.views
                HiveRow {
                    title: qsTr("Refresh snapshots on this PC")
                    detail: qsTr("How often Computers updates the pictures of other screens.")
                    Picker {
                        objectName: "previewRefresh"
                        Accessible.name: qsTr("Refresh pictures of other PCs")
                        readonly property var steps: [0, 5, 15, 60, 300]
                        model: [qsTr("When it opens"), qsTr("Every 5 seconds"), qsTr("Every 15 seconds"), qsTr("Every minute"), qsTr("Every 5 minutes")]
                        currentIndex: Math.max(0, steps.indexOf(root.previewRefresh))
                        onActivated: i => root.previewRefresh = steps[i]
                    }
                }
                HiveRow {
                    title: qsTr("Blur snapshots on this screen")
                    detail: qsTr("Blurs other PCs’ screens in Computers for anyone looking over your shoulder. It doesn’t change what you share.")
                    Picker {
                        objectName: "previewBlur"
                        Accessible.name: qsTr("Blur pictures of other PCs")
                        model: [qsTr("Off"), qsTr("Light"), qsTr("Medium"), qsTr("Strong")]
                        currentIndex: root.previewBlur
                        onActivated: i => root.previewBlur = i
                    }
                }
            }
            Label {
                visible: root.localPage && root.features.some(f => f.hostPanel && !f.general)
                text: qsTr("Feature permissions"); topPadding: 8; font.bold: true; font.pixelSize: 21
            }
            Repeater {
                model: root.features.filter(f => f.hostPanel && !f.general)
                Loader {
                    required property var modelData
                    visible: root.localPage
                    width: parent.width
                    sourceComponent: modelData.hostPanel
                }
            }
            Label {
                visible: root.localPage && root.hosts
                text: qsTr("Outgoing video and audio"); topPadding: 8; font.bold: true; font.pixelSize: 21
            }
            Label {
                visible: root.localPage && root.hosts
                width: parent.width; wrapMode: Text.Wrap; color: root.viewers ? "#ffd78e" : "#b9bbcc"; font.pixelSize: 13
                text: qsTr("Changing these settings disconnects current viewers.")
            }
            HivePanel {
                visible: root.localPage && root.hosts
                enabled: root.serviceReady
                Repeater {
                    model: root.hostSettings
                    HiveRow {
                        id: hostRow
                        required property var modelData
                        visible: modelData.key !== "hdr" || root.hostOptions.formats !== "h264"
                        title: modelData.title; detail: modelData.detail
                        readonly property string value: root.hostOptions[modelData.key] ?? modelData.fallback ?? modelData.choices[0][0]
                        function request(choice) {
                            root.hostOptionsRequested(Object.assign({}, root.hostOptions, {[modelData.key]:choice}))
                        }
                        Loader {
                            sourceComponent: hostRow.modelData.choices ? hostPicker : hostToggle
                        }
                        Component {
                            id: hostToggle
                            Toggle {
                                objectName: "host-" + hostRow.modelData.key
                                Accessible.name: hostRow.title
                                on: hostRow.value === hostRow.modelData.enabledValue
                                onClicked: hostRow.request(on ? "off" : hostRow.modelData.enabledValue)
                            }
                        }
                        Component {
                            id: hostPicker
                            Picker {
                                objectName: "host-" + hostRow.modelData.key
                                Accessible.name: hostRow.title
                                readonly property var choices: hostRow.modelData.choices
                                model: choices.map(c => c[1])
                                function confirmed() { return choices.findIndex(c => c[0] === hostRow.value) }
                                currentIndex: confirmed()
                                onActivated: i => {
                                    // Show the saved choice until the service confirms the change.
                                    currentIndex = Qt.binding(confirmed)
                                    hostRow.request(choices[i][0])
                                }
                            }
                        }
                    }
                }
            }
            HivePanel {
                visible: root.localPage && root.hosts && root.hostOptions.render === "on"
                enabled: root.serviceReady
                heading: qsTr("CPU switching thresholds")
                buttonName: "renderThresholds"
                Repeater {
                    model: root.renderSettings
                    HiveRow {
                        id: threshold
                        required property var modelData
                        title: modelData.title; detail: modelData.detail
                        NumberField {
                            width: 220
                            objectName: "host-" + threshold.modelData.key
                            Accessible.name: threshold.title
                            saved: root.hostOptions[threshold.modelData.key] || ""
                            usual: threshold.modelData.usual; most: threshold.modelData.most; unit: threshold.modelData.unit
                            onChosen: number => root.hostOptionsRequested(Object.assign({}, root.hostOptions, {[threshold.modelData.key]:number}))
                        }
                    }
                }
            }
            Loader {
                active: root.settingsSection === 3
                visible: active
                width: parent.width
                sourceComponent: FeaturesPanel { root: settings.root; view: preferences }
            }
            HivePanel {
                visible: root.settingsSection === 2
                HiveRow {
                    title: qsTr("Start with Windows")
                    detail: qsTr("Reach this PC before anyone signs in, and open ChubbyLight in the tray when you do.")
                    Toggle {
                        objectName: "startup"; Accessible.name: qsTr("Start with Windows")
                        on: root.startOnSignIn; onClicked: root.startupRequested(!root.startOnSignIn)
                    }
                }
                HiveRow {
                    title: qsTr("Animations")
                    detail: qsTr("Animate the launcher and stream transitions.")
                    Toggle {
                        objectName: "animations"; Accessible.name: qsTr("Animations")
                        on: root.animationsEnabled; onClicked: root.animationsEnabled = !root.animationsEnabled
                    }
                }

            }
            HivePanel {
                visible: root.settingsSection === 2
                HiveRow {
                    title: qsTr("Open source")
                    detail: qsTr("GNU GPL v3, without warranty. Built on Sunshine and Moonlight.")
                    Action { objectName: "licenses"; text: qsTr("Licenses"); onClicked: Qt.openUrlExternally(root.licenses) }
                    Action { objectName: "source"; text: qsTr("Source code"); onClicked: Qt.openUrlExternally("https://github.com/crazy-entertainment/ChubbyLight") }
                }
            }
            Repeater {
                model: root.features.filter(f => f.generalPanel || (f.hostPanel && f.general))
                Loader {
                    required property var modelData
                    visible: root.settingsSection === 2
                    width: parent.width
                    sourceComponent: modelData.generalPanel || modelData.hostPanel
                }
            }
        }
    }
}
