pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

Flickable {
    id: body
    required property var root
    required property Item stage
    readonly property alias tiles: tiles
    enabled: root.views && !root.hivePage && !root.settingsPage && !root.ownPage
    visible: opacity > 0
    opacity: root.hivePage || root.settingsPage || root.ownPage || !root.views ? 0 : 1
    Behavior on opacity { NumberAnimation { duration: Look.speed } }
    contentHeight: local.y + local.height + 32
    boundsBehavior: Flickable.StopAtBounds
    clip: true
    C.ScrollBar.vertical: C.ScrollBar {}
    Label {
        y: 42; height: 43
        text: qsTr("Computers")
        font.bold: true; font.pixelSize: 32; font.letterSpacing: -1
    }
    Label {
        y: 88; color: "#b9bbcc"
        text: root.computers.length ? qsTr("%1 devices in this Hive").arg(root.computers.length + 1) : qsTr("1 device in this Hive")
    }
    Action {
        objectName: "add"
        primary: true
        y: 55; width: 132; x: body.width - width
        text: qsTr("＋   Add device")
        onVisualFocusChanged: if (visualFocus) body.contentY = 0
        onClicked: root.panel = "add"
    }
    Label {
        visible: !tiles.count && !root.retryJoin && !root.joining
        y: 117; width: body.width
        color: "#babac8"
        wrapMode: Text.Wrap
        text: root.pcs.length ? qsTr("None of your other PCs shares its screen. Add “Host” there under Settings → Features to see it here.")
                              : qsTr("Choose “Add device” to bring in your other PCs and your phone.")
    }
    Action {
        objectName: "retryJoin"
        visible: root.retryJoin
        y: 117
        text: qsTr("Try joining again")
        onClicked: root.joinRequested(true)
    }
    Grid {
        id: grid
        y: 143
        spacing: 22
        columns: Math.max(1, Math.min(tiles.count, Math.floor((body.width + spacing) / (302 + spacing))))
        Repeater {
            id: tiles
            // Count only. A new list on every update would rebuild each tile and drop its picture for a moment.
            model: root.streamable.length
            Press {
                id: tile
                required property int index
                readonly property var pc: root.streamable[index] || ({id:"", name:""})
                readonly property var stream: root.streams.find(s => s.peer === pc.id && s.playing && !s.closing)
                readonly property string art: index % 2 ? "art/dawn.png" : "art/night.png"
                objectName: "pc-" + pc.id
                text: pc.name
                enabled: !root.busy && !root.leaving
                width: Math.min(tiles.count === 1 ? 440 : 540, (body.width + grid.spacing) / grid.columns - grid.spacing)
                height: width * 9 / 16
                onClicked: root.openComputer(tile, false)
                onVisualFocusChanged: {
                    if (visualFocus) body.contentY = Math.min(body.contentHeight - body.height, y)
                }
                background: Portrait {
                    art: root.previewFor(tile.pc, tile.pc.screens?.[0]?.id, tile.art)
                    zoom: tile.hovered; shade: Math.round(height * 0.62); shadeColor: "#f5070915"; dim: !tile.pc.online; soft: root.softness
                }
                contentItem: Item {
                    // A picture that lands here gets its label back once it has arrived.
                    opacity: stage.visible && stage.peerId === tile.pc.id ? 0 : 1
                    Behavior on opacity { enabled: Look.animations; NumberAnimation { duration: 220 } }
                    Label {
                        objectName: "name-" + tile.pc.id
                        x: quick.visible ? quick.x + quick.width + 10 : 18; y: parent.height - 65
                        width: parent.width - x - 18; height: 26
                        horizontalAlignment: Text.AlignRight
                        id: title
                        text: tile.pc.name
                        font.pixelSize: 19; font.weight: 650; color: "white"
                    }
                    Row {
                        anchors.right: title.right
                        y: parent.height - 37; spacing: 7
                        Rectangle {
                            visible: !pending.visible
                            y: 7; width: 7; height: 7; radius: 4
                            color: tile.pc.online ? "#79e2ba" : tile.pc.waking ? "#f8cf89" : "#afb2c4"
                            Behavior on color { ColorAnimation { duration: Look.speed } }
                        }
                        Spinner { id: pending; y: 3; width: 14; height: 14; visible: quick.waiting && Look.animations }
                        Label {
                            objectName: "offline-" + tile.pc.id
                            width: Math.min(implicitWidth, title.width - (pending.visible ? 21 : 14)); height: 20; font.pixelSize: 13
                            horizontalAlignment: Text.AlignRight
                            color: "#dedeea"
                            text: tile.stream ? qsTr("Streaming") : tile.pc.screensChanging ? qsTr("Updating screens…")
                                : tile.pc.online ? (tile.pc.sharing ? qsTr("Sharing") : qsTr("Online"))
                                : tile.pc.waking ? qsTr("Wake sent") : tile.pc.behind ? qsTr("Only reachable from %1").arg(tile.pc.behind) : qsTr("Offline")
                            onTextChanged: if (visible && Look.animations) appear.restart()
                            NumberAnimation on opacity { id: appear; running: false; from: 0.4; to: 1; duration: 180 }
                        }
                    }
                    Press {
                        id: quick
                        objectName: "play-" + tile.pc.id
                        x: 16; y: parent.height - 58; width: wakes ? Math.ceil(caption.implicitWidth) + 28 : tile.stream ? 94 : height; height: 42
                        readonly property bool wakes: !tile.pc.online && !!tile.pc.wakes && !tile.stream
                        readonly property bool waiting: wakes && !!tile.pc.waking
                        visible: tile.pc.online || !!tile.stream || wakes
                        enabled: !waiting && !tile.pc.screensChanging
                        text: (tile.stream ? qsTr("Resume %1") : wakes ? qsTr("Wake %1") : qsTr("Stream from %1")).arg(tile.pc.name)
                        Accessible.description: waiting ? qsTr("Wake sent. Waiting for this PC to come online.") : ""
                        onVisualFocusChanged: if (visualFocus) body.contentY = Math.min(body.contentHeight - body.height, tile.y)
                        readonly property string command: tile.pc.id + (tile.stream?.session || (wakes ? ":wake" : ":stream"))
                        property string pressedCommand
                        onPressed: pressedCommand = command
                        onClicked: {
                            if (pressedCommand !== command) return
                            if (wakes) root.wakeRequested(tile.pc.id)
                            else root.openComputer(tile, true)
                        }
                        background: Rectangle {
                            radius: tile.stream ? 12 : height / 2
                            color: quick.hovered ? "#d9ceff" : "#f3f0ff"
                            Behavior on color { ColorAnimation { duration: Look.speed } }
                        }
                        contentItem: Item {
                            Canvas {
                                visible: !quick.wakes && !tile.stream
                                anchors.centerIn: parent
                                width: 14; height: 14
                                onPaint: {
                                    const pen = getContext("2d")
                                    pen.fillStyle = "#171327"
                                    pen.beginPath()
                                    pen.moveTo(3, 0)
                                    pen.lineTo(14, 7)
                                    pen.lineTo(3, 14)
                                    pen.fill()
                                }
                            }
                            Label {
                                id: caption
                                visible: quick.wakes || !!tile.stream
                                anchors.centerIn: parent
                                text: tile.stream ? qsTr("Resume") : qsTr("Wake")
                                font.pixelSize: 15; font.weight: 650
                                color: "#171327"
                            }
                        }
                    }
                    Action {
                        objectName: "disconnect-" + tile.pc.id
                        visible: !!tile.stream
                        width: 110; height: 38
                        x: parent.width - width - 16; y: 14
                        text: qsTr("Disconnect")
                        Accessible.name: qsTr("Disconnect from %1").arg(tile.pc.name)
                        property string pressedSession
                        onPressed: pressedSession = tile.stream.session
                        onClicked: if (pressedSession === tile.stream?.session) root.disconnectViewer(pressedSession)
                    }
                    // It watches another PC itself. Play still opens this one, and this goes straight to the other.
                    Action {
                        objectName: "beyond-" + tile.pc.id
                        readonly property var target: root.streamable.find(pc => pc.id === tile.pc.watching && pc.online)
                        visible: !!target && !tile.stream
                        height: 34
                        x: parent.width - width - 14; y: 14
                        text: qsTr("Watching %1  ↗").arg(target?.name || "")
                        Accessible.name: qsTr("Stream from %1 instead").arg(target?.name || "")
                        property string pressedTarget
                        onPressed: pressedTarget = target.id
                        onClicked: if (pressedTarget === target?.id) root.openComputer(root.tileOf(pressedTarget), true)
                    }
                }
            }
        }
    }
    Press {
        id: local
        objectName: "localTile"
        x: body.width - width
        y: Math.max(body.height - height - 32, grid.y + grid.height + 32)
        width: 276; height: 86
        text: qsTr("Manage %1").arg(root.localName)
        onVisualFocusChanged: if (visualFocus) body.contentY = body.contentHeight - body.height
        onClicked: root.openHost()
        readonly property color surface: hovered || visualFocus ? "#24252f" : "#1a1b23"
        readonly property bool attention: root.paused || root.pauseMinutes !== 0
        background: Rectangle {
            radius: 16; color: local.surface
            border.color: local.hovered || local.visualFocus ? "#bbabff" : "#30313d"
        }
        contentItem: Item {
            Portrait {
                id: ownScreen
                x: 10; width: 117; height: 66; anchors.verticalCenter: parent.verticalCenter
                art: local.attention || root.previewMode === "hide" ? "art/sunset.png" : root.ownPicture || "art/sunset.png"
                soft: root.previewMode === "blur" ? 0.9 : root.softness
                corners: 9; surround: local.surface; outline: "#2effffff"
            }
            Column {
                anchors.verticalCenter: parent.verticalCenter
                anchors.left: ownScreen.right; anchors.leftMargin: 14
                anchors.right: parent.right; anchors.rightMargin: 12
                spacing: 5
                Label {
                    width: parent.width; elide: Text.ElideRight
                    text: root.localName; color: "white"; font.pixelSize: 16; font.weight: 650
                }
                Row {
                    width: parent.width
                    spacing: 7
                    Rectangle {
                        width: 7; height: 7; radius: 3.5; anchors.verticalCenter: parent.verticalCenter
                        visible: local.attention || root.viewers > 0 || root.featureState
                        color: local.attention ? "#ffc861" : "#b99bff"
                    }
                    Label {
                        objectName: "localState"
                        width: parent.width - 14
                        textFormat: Text.PlainText
                        elide: Text.ElideRight
                        color: local.attention ? "#ffd78e" : root.viewers || root.featureState ? "#d6c2ff" : "#b9bbcc"
                        font.pixelSize: 13
                        text: local.attention ? qsTr("Hosting paused")
                            : root.featureState || (root.viewers ? qsTr("Sharing desktop") : qsTr("This PC"))
                    }
                }
            }
        }
        transform: Translate {
            y: local.hovered ? -3 : 0
            Behavior on y { NumberAnimation { duration: Look.animations ? 200 : 0 } }
        }
    }
}
