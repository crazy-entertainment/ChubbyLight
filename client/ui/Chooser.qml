pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

Rectangle {
    id: shade
    required property var root
    readonly property alias box: box
    readonly property alias mainAction: mainAction
    readonly property alias dismiss: dismiss
    readonly property alias extra: extra
    readonly property alias adding: adding
    property bool expanded: false
    // The side previews can stack in one column. Switch only if neither side has room for it.
    readonly property real sideRoom: Math.max(box.anchoredX, width - box.anchoredX - box.width)
    readonly property bool tight: !!root.beside && sideRoom < root.beside.cardWidth + 40 && root.available && root.sources.length > 1 &&
                                  !root.replacement && !root.several && root.sourceIndex >= 0 && !root.peer?.screensChanging
    readonly property bool carousel: tight && !expanded
    onEnabledChanged: if (!enabled) expanded = false
    function flip(direction) {
        if (!carousel) return
        const count = root.sources.length
        root.hostScreen = root.sources[(root.sourceIndex + direction + count) % count].id
        monitor.slide(direction)
    }
    anchors.fill: parent
    color: "#9c080910"
    visible: opacity > 0
    enabled: root.dialog
    opacity: root.dialog ? 1 : 0
    Behavior on opacity { NumberAnimation { duration: Look.speed } }
    MouseArea { anchors.fill: parent; onClicked: if (!adding.busy) root.panel = "" }
    Loader {
        id: extra
        anchors.fill: parent
        visible: box.chooser && !shade.carousel && root.available && root.sourceIndex >= 0 && !root.peer?.screensChanging
        sourceComponent: root.features.find(f => f.beside)?.beside || null
        readonly property real centerWidth: box.width
        readonly property real previewWidth: monitor.width
        readonly property real centerX: box.anchoredX
        readonly property real gapLeft: root.Window.window ? Math.max(0, root.Window.window.x - root.Screen.virtualX) : 0
        readonly property real gapRight: root.Window.window ? Math.max(0, root.Screen.virtualX + root.Screen.width - root.Window.window.x - root.width) : 0
        readonly property real topY: box.anchoredY + contents.y
        readonly property Component preview: Portrait {
            art: root.previewFor(root.peer, parent.screenId, root.picture)
            variantIndex: root.sources.findIndex(s => s.id === parent.screenId)
            corners: 13
            surround: "#10111a"
            outline: parent.selected ? "#ceabff" : "#63616e"
            soft: root.softness
        }
        opacity: Math.max(0, box.progress * 2 - 1)
        function edit(id,name,local) {
            qualityBox.side = {id,name,local}
            qualityBox.open()
        }
    }
    Rectangle {
        id: box
        property string page
        readonly property bool chooser: page === "choose"
        property real progress: root.dialog ? 1 : 0
        Behavior on progress {
            enabled: Look.animations
            NumberAnimation { duration: box.chooser ? 330 : 200; easing.bezierCurve: [0.2, 0.82, 0.2, 1, 1, 1] }
        }
        objectName: "computerDialog"
        width: chooser ? Math.round(Math.max(420, Math.min(480, root.width * 0.375, root.height * 0.55))) : 500
        height: chooser ? mainAction.y + 66 : contents.y + contents.height + 26
        // Expand around the clicked image. Constrain only where the window runs out of space.
        readonly property real anchoredX: Math.round(Math.max(12, Math.min(root.width - width - 12,
                                                root.tileRect.x + (root.tileRect.width - width) / 2)))
        readonly property real anchoredY: Math.round(Math.max(12, Math.min(root.height - height - 12,
                                                root.tileRect.y + (root.tileRect.height - monitor.height) / 2 - contents.y)))
        x: chooser ? anchoredX * progress + (root.tileRect.x - contents.x * scale) * (1 - progress) : (root.width - width) / 2
        y: chooser ? anchoredY * progress + (root.tileRect.y - contents.y * scale) * (1 - progress)
                   : (root.height - height) / 2 + 7 * (1 - progress)
        transformOrigin: Item.TopLeft
        scale: chooser ? progress + (1 - progress) * root.tileRect.width / monitor.width : 1
        color: "#1b1c25"; radius: 20; border.color: "#4d4e57"
        MouseArea { anchors.fill: parent }
        Label {
            x: back.visible ? 66 : 22; y: 17; width: parent.width - x - 70 - audio.width; height: 42
            font.pixelSize: box.chooser ? Math.max(21, Math.min(27, root.width * 0.02)) : 21
            font.bold: true; font.letterSpacing: -0.5
            text: box.chooser ? root.peerName : adding.title
        }
        Action {
            id: back
            objectName: "addBack"
            visible: !box.chooser && adding.busy
            x: 14; y: 17; width: 42; height: 42
            text: "\ue72b"
            contentItem: Label { text: back.text; font.family: "Segoe Fluent Icons"; font.pixelSize: 15; horizontalAlignment: Text.AlignHCenter }
            Accessible.name: qsTr("Back")
            onClicked: adding.choose("")
        }
        Row {
            id: audio
            visible: box.chooser && root.available
            width: visible ? implicitWidth : 0
            x: dismiss.x - width - 8; y: 18; spacing: 6
            AudioPicker { objectName: "streamOutput"; home: shade.root; compact: true; input: false }
            AudioPicker {
                objectName: "streamInput"; home: shade.root; compact: true; input: true
                visible: !!shade.root.featurePage("Microphone")
            }
        }
        Action {
            id: dismiss
            objectName: "dismiss"
            x: parent.width - 64; y: 17; width: 42; height: 42
            text: "✕"
            Accessible.name: qsTr("Close")
            onClicked: root.panel = ""
        }
        Column {
            id: contents
            x: 21; y: 74
            width: parent.width - 42
            spacing: 14
            Column {
                width: parent.width; spacing: 5
                visible: box.chooser
                Portrait {
                    id: monitor
                    objectName: "primaryPreview"
                    variantIndex: root.sourceIndex
                    width: parent.width; height: width * 9 / 16
                    art: root.sourceIndex < 0 || root.peer?.screensChanging ? "art/night.png" : root.previewFor(root.peer, root.sourceId, root.picture)
                    surround: box.color; corners: 14; outline: "#c89fff"; shade: 75; soft: root.softness
                    Press {
                        id: qualityButton
                        objectName: "quickQuality"
                        visible: root.available && root.sourceIndex >= 0 && !root.peer?.screensChanging
                        text: root.quality
                        Accessible.name: qsTr("Stream quality, %1").arg(text)
                        x: 10; y: 10; width: contentItem.implicitWidth + 24; height: 32
                        onClicked: {
                            qualityBox.side = null
                            qualityBox.open()
                        }
                        background: Rectangle {
                            radius: 9; color: qualityButton.hovered ? "#343049" : "#db111221"; border.color: "#25ffffff"
                        }
                        contentItem: Label {
                            text: "☷   " + qualityButton.text; horizontalAlignment: Text.AlignHCenter
                            font.pixelSize: 12; font.weight: 600
                        }
                    }
                    Press {
                        objectName: "showMoreScreens"
                        visible: shade.tight && !!root.beside
                        width: contentItem.implicitWidth + 20; height: 32
                        x: parent.width - width - 10; y: 10
                        text: shade.expanded ? qsTr("Single screen") : qsTr("Multiple screens")
                        onClicked: shade.expanded = !shade.expanded
                        background: Rectangle { radius: 9; color: parent.hovered ? "#343049" : "#db111221"; border.color: "#25ffffff" }
                        contentItem: Label { text: parent.text; font.pixelSize: 12; horizontalAlignment: Text.AlignHCenter }
                    }
                    QualityPopup { id: qualityBox; root: shade.root }
                }
                Item {
                    visible: root.available
                    width: contents.width; height: output.height
                    Label {
                        objectName: "sourceLabel"
                        visible: !inputScreen.visible
                        height: parent.height; width: output.x - 12
                        text: root.sourceName; font.pixelSize: 14; font.weight: 600
                        color: "#d8b9ff"
                    }
                    Picker {
                        id: inputScreen
                        objectName: "sourceScreen"
                        Accessible.name: qsTr("Stream from")
                        // Side previews already show the other screens. Keep the picker for
                        // single-screen installations and recovering a disconnected source.
                        visible: !shade.carousel && !root.replacement && (root.sourceIndex < 0 || (!root.beside && root.sources.length > 1))
                        enabled: visible && !root.peer?.screensChanging
                        width: output.x - 12; height: parent.height
                        model: root.sources
                        textRole: "name"; valueRole: "id"
                        displayText: root.sourceName
                        onModelChanged: if (popup?.visible) popup.close()
                        currentValue: root.sourceId
                        onActivated: i => {
                            const id = root.sources[i]?.id
                            if (!visible || !id || root.hostScreen === id) return
                            if (root.beside?.selected.includes(id)) root.beside.assign(id, "")
                            root.hostScreen = id
                        }
                    }
                    MonitorPicker {
                        id: output
                        objectName: "destination"
                        sourceName: root.sourceName
                        Accessible.name: qsTr("Stream %1 to").arg(root.sourceName)
                        model: root.displayOptions
                        currentValue: root.destination?.key || ""
                        onActivated: i => {
                            if (!root.displays[i]) return
                            if (root.several) root.beside.assign("",root.displays[i].key)
                            else root.target = root.displays[i].key
                        }
                    }
                }
            }
            Label {
                visible: box.chooser && !root.available
                width: parent.width; wrapMode: Text.Wrap; color: "#b9bbcc"
                text: root.peer?.waking ? qsTr("Wake sent. Waiting for %1 to come online…").arg(root.peerName)
                      : root.peer?.wakes ? qsTr("%1 is offline. Wake it to start a stream.").arg(root.peerName)
                      : box.chooser && root.peer?.behind ? qsTr("Only %1 can reach this PC, probably because it’s on the hotspot of %1. Open it from there, or connect it to your home network.").arg(root.peer.behind)
                      : qsTr("This PC is offline. Check that it’s awake and connected to your network.")
            }
            AddDevice { id: adding; root: shade.root; visible: !box.chooser && shade.root.dialog; width: parent.width }
            Flickable {
                id: quickList
                objectName: "streamOptions"
                width: parent.width
                visible: box.chooser && root.available && contentHeight > 0
                height: Math.min(contentHeight, Math.max(60, root.height - y - contents.y - 109))
                contentHeight: options.height
                boundsBehavior: Flickable.StopAtBounds
                clip: true
                onVisibleChanged: contentY = 0
                C.ScrollBar.vertical: C.ScrollBar {}
                readonly property Item focused: Window.activeFocusItem
                onFocusedChanged: if (visible && focused?.visualFocus) {
                    let item = focused
                    while (item && item !== options) item = item.parent
                    if (item) root.reveal(quickList, focused)
                }
                Column {
                    id: options
                    width: quickList.width - (quickList.contentHeight > quickList.height ? 12 : 0)
                    spacing: 14
                    topPadding: 1
                    Repeater {
                        model: root.features
                        Toggle {
                            required property var modelData
                            objectName: "option-" + modelData.name
                            visible: box.chooser && root.available && !!modelData.option
                                && (modelData.chosen || modelData.automatic || (modelData.offered && root.pinned(objectName)))
                            enabled: !modelData.automatic
                            opacity: enabled ? 1 : 0.55
                            text: modelData.option || ""
                            on: !!modelData.automatic || !!modelData.chosen
                            onClicked: modelData.chosen = !modelData.chosen
                        }
                    }
                    Toggle {
                        objectName: root.beside?.layoutKey || ""
                        visible: box.chooser && root.available && root.several && !!root.beside?.layoutChoice
                        text: root.beside?.layoutChoice || ""
                        on: !!root.beside?.combined
                        onClicked: root.beside.toggleLayout()
                    }
                    Row {
                        visible: box.chooser && root.available && root.pinned("shortcuts")
                        spacing: 6
                        Toggle {
                            id: shortcuts
                            objectName: "streamShortcuts"
                            text: qsTr("Send system shortcuts to %1").arg(root.peerName)
                            width: Math.min(implicitWidth, contents.width - 36)
                            on: root.openShortcuts
                            onClicked: root.chooseForComputer("shortcuts", !on)
                        }
                        Press {
                            width: 26; height: 30
                            contentItem: Label {
                                text: "\ue946"
                                font.family: "Segoe MDL2 Assets"
                                color: parent.hovered ? "#d3c8ff" : "#b9bbcc"
                                horizontalAlignment: Text.AlignHCenter
                            }
                            Accessible.name: qsTr("About system shortcuts")
                            Accessible.description: qsTr("Send the Windows key, Alt+Tab and Alt+F4 to the remote PC. Uncheck to use them here.")
                            C.ToolTip.visible: hovered || visualFocus || pressed
                            C.ToolTip.text: Accessible.description
                        }
                    }
                    Toggle {
                        objectName: "streamClose"
                        visible: root.pinned("keepStreaming")
                        width: options.width
                        text: root.keepStreamingTitle
                        on: root.keepStreaming
                        onClicked: root.chooseForComputer("keepStreaming", !on)
                    }
                    Repeater {
                        model: root.quickPlayback.filter(f => root.pinned(f.key))
                        Item {
                            id: quick
                            required property var modelData
                            readonly property string key: modelData.key
                            readonly property bool picker: !!modelData.choices
                            readonly property var value: root.streamPlayback[key]
                            width: options.width; height: picker ? 39 : 30
                            enabled: key === "mouseMode" ? !root.several : key !== "pacing" || root.streamPlayback.vsync
                            opacity: enabled ? 1 : 0.55
                            Toggle {
                                visible: !quick.picker
                                objectName: "quickToggle-" + quick.key
                                width: parent.width; text: quick.modelData.title
                                on: quick.enabled && !!quick.value
                                onClicked: root.chooseForComputer(quick.key, !on)
                            }
                            Label {
                                visible: quick.picker; text: quick.modelData.title; font.weight: 600
                                width: pick.x - 6; height: parent.height
                            }
                            Picker {
                                id: pick
                                anchors.right: parent.right
                                visible: quick.picker; width: 161
                                objectName: "quickPick-" + quick.key
                                Accessible.name: quick.modelData.title
                                model: quick.modelData.choices || []
                                currentIndex: quick.picker ? quick.value : -1
                                onActivated: i => root.chooseForComputer(quick.key, i)
                            }
                        }
                    }
                }
            }
        }
        Repeater {
            model: 2
            Press {
                id: arrow
                required property int index
                objectName: index ? "nextMonitor" : "previousMonitor"
                visible: shade.carousel
                width: 48; height: 48
                x: (index ? box.width - contents.x : contents.x) - width / 2
                y: contents.y + (monitor.height - height) / 2
                text: index ? qsTr("Next screen") : qsTr("Previous screen")
                onClicked: shade.flip(index ? 1 : -1)
                background: Rectangle {
                    radius: width / 2
                    color: arrow.hovered ? "#eee8ff" : "#c9baff"
                    border.width: 3; border.color: box.color
                    Behavior on color { ColorAnimation { duration: Look.speed } }
                }
                contentItem: Label {
                    horizontalAlignment: Text.AlignHCenter
                    font.family: "Segoe Fluent Icons"; font.pixelSize: 20; font.bold: true; color: "#201637"
                    text: arrow.index ? "\ue76c" : "\ue76b"
                }
            }
        }
        PlaceChoice {
            id: placeChoice
            anchors.right: parent.right
            objectName: "placeChoice"
            root: shade.root
            visible: box.chooser && root.available
            anchors.rightMargin: contents.x
            y: mainAction.y; width: 134; height: mainAction.height
        }
        Action {
            id: mainAction
            objectName: "stream"
            visible: box.chooser
            x: contents.x; y: contents.y + contents.height + 19
            width: contents.width - (placeChoice.visible ? placeChoice.width + 8 : 0); height: 45
            primary: true
            enabled: !root.busy && (root.available ? !!root.destination && root.validSource : !!root.peer?.wakes && !root.peer?.waking)
            onEnabledChanged: if (!enabled && focus && root.panel === "choose") dismiss.forceActiveFocus()
            text: !root.available ? (root.peer?.waking ? qsTr("Wake sent") : root.peer?.wakes ? qsTr("Wake") : qsTr("Offline"))
                : root.peer?.screensChanging ? qsTr("Waiting for monitors…")
                : root.sourceIndex < 0 ? qsTr("Choose an available screen above") : root.peer?.sharing ? qsTr("▶   Share control")
                : (root.several && root.beside.action) || qsTr("▶   Stream")
            property bool pressedOnline
            property string pressedMonitor
            property string pressedRoutes
            property string pressedSource
            onPressed: {
                pressedOnline = root.available
                pressedMonitor = root.destination?.key || ""
                pressedSource = root.sourceId
                pressedRoutes = root.requestedRoutes
            }
            onClicked: {
                if (pressedOnline !== root.available) return
                if (!pressedOnline) { root.wakeRequested(root.peer.id); return }
                if (pressedMonitor === root.destination?.key && pressedSource === root.sourceId && pressedRoutes === root.requestedRoutes)
                    root.launch(monitor.mapToItem(root, 0, 0, monitor.width, monitor.height))
            }
        }
    }
    PopupGuard {}
}
