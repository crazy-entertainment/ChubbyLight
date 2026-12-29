import QtQuick
import QtQuick.Controls.Basic as C

Rectangle {
    id: card
    property var messenger: null
    property string sender
    property var messages: []
    property int theme
    property bool preview
    property int stackWidth: 0
    property bool canStop
    readonly property bool compact: stackWidth > 0 && messages.length === 1
    signal stopSharing()
    signal opened()
    signal dismissed()
    readonly property bool chat: !!messenger || preview
    readonly property bool modern: theme === 1
    readonly property bool xp: theme === 2
    readonly property alias draft: reply
    readonly property string face: modern ? "Segoe UI Variable" : "Tahoma"
    FontMetrics { id: measure; font.family: card.face; font.pixelSize: card.modern ? 14 : 12 }
    readonly property int baseWidth: modern ? 320 : 252
    readonly property var media: messenger?.bubblePreview || null
    width: {
        if (stackWidth) return stackWidth
        if (!messenger) return baseWidth
        const limit = Math.min(modern ? 420 : 368, (messenger.home?.trayArea?.width || 500) - 16)
        let wanted = media ? (modern ? 400 : 336) : baseWidth
        for (const entry of messages) {
            if (entry.text) wanted = Math.max(wanted, measure.advanceWidth(entry.text) + (modern ? 36 : 28))
        }
        return Math.round(Math.min(limit, wanted))
    }
    height: words.height + words.y + (modern ? 16 : 12)
    color: modern ? "#191a23" : xp ? "#ece9d8" : "#ffffe1"
    radius: modern ? 20 : 8
    border.width: xp ? 2 : 1
    border.color: modern ? "#41414e" : xp ? "#0750c3" : "#000"

    component Words: Text {
        textFormat: Text.PlainText
        font.family: card.face; font.pixelSize: card.modern ? 14 : 12
        color: card.modern ? "#f4f3fc" : "#000"
        renderType: card.modern ? Text.QtRendering : Text.NativeRendering
    }
    component Tool: Press {
        width: card.modern ? 28 : 18; height: width
        background: Rectangle {
            radius: card.modern ? 14 : 3
            color: card.xp ? (parent.objectName === "closeBubble" ? "#e45430" : "#236be3")
                : card.modern ? (parent.hovered ? "#393945" : "transparent") : parent.down ? "#e0dfc6" : parent.hovered ? "#fff" : "transparent"
            border.color: card.xp ? "#fff" : parent.hovered && !card.modern ? "#aca899" : "transparent"
        }
        contentItem: Words {
            text: parent.text; font.family: "Segoe MDL2 Assets"; font.pixelSize: card.modern ? 15 : 12
            color: card.xp ? "#fff" : card.modern ? "#b0b0c2" : "#59584e"
            horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
        }
    }
    Rectangle {
        visible: card.xp && !card.compact
        width: parent.width; height: 29; topLeftRadius: 8; topRightRadius: 8
        gradient: Gradient {
            GradientStop { position: 0; color: "#579cff" }
            GradientStop { position: 0.18; color: "#0969f4" }
            GradientStop { position: 0.78; color: "#0055da" }
            GradientStop { position: 1; color: "#003fa4" }
        }
    }
    MouseArea { anchors.fill: parent; cursorShape: Qt.PointingHandCursor; onClicked: card.opened() }
    Column {
        id: words
        x: card.modern ? 16 : 12; y: card.modern ? 14 : card.xp && !card.compact ? 5 : 10
        width: parent.width - 2 * x; spacing: card.modern ? 12 : 5
        Item {
            visible: !card.compact
            width: words.width; height: card.modern ? 34 : 18
            Rectangle {
                id: avatar
                width: card.modern ? 34 : 13; height: parent.height; radius: 17
                color: card.modern ? "#39314c" : "transparent"
                Image {
                    anchors.centerIn: parent
                    width: card.modern ? 17 : 13; height: card.modern ? 23 : 18
                    source: "art/ChubbyLight.svg"; smooth: card.modern; sourceSize: Qt.size(34, 46)
                }
            }
            Words {
                x: avatar.width + (card.modern ? 10 : 6)
                width: tools.x - x - 4; height: parent.height; text: card.sender
                font.bold: true; font.pixelSize: card.modern ? 16 : 12
                color: card.xp || card.modern ? "#fff" : "#000"
                elide: Text.ElideRight; verticalAlignment: Text.AlignVCenter
            }
            Row {
                id: tools
                anchors.right: parent.right; anchors.rightMargin: -3; anchors.verticalCenter: parent.verticalCenter
                spacing: 3
                Tool {
                    objectName: "bubbleSettings"; visible: card.chat; text: "\ue713"
                    Accessible.name: qsTr("Chat notifications")
                    onClicked: card.messenger.openTalk(true)
                }
                Tool {
                    objectName: "closeBubble"; text: "\ue711"
                    Accessible.name: qsTr("Close")
                    onClicked: card.dismissed()
                }
            }
        }
        Item {
            visible: card.compact
            width: words.width; height: Math.max(26, summary.implicitHeight)
            Words {
                id: summary
                text: card.messages[0]?.text || ""
                width: stop.x - 6; anchors.verticalCenter: parent.verticalCenter
                font.weight: 600; wrapMode: Text.Wrap; maximumLineCount: 3; elide: Text.ElideRight
            }
            Press {
                id: stop
                objectName: "activityAction"
                anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                text: card.canStop ? qsTr("Stop") : "×"
                Accessible.name: card.canStop ? qsTr("Stop sharing") : qsTr("Close")
                width: Math.max(26, contentItem.implicitWidth + 6); height: 26
                background: Item {}
                contentItem: Words {
                    text: stop.text; font.weight: 600
                    color: card.modern ? "#cabfff" : "#292444"
                    horizontalAlignment: Text.AlignHCenter; verticalAlignment: Text.AlignVCenter
                }
                onClicked: if (card.canStop) card.stopSharing(); else card.dismissed()
            }
        }
        Repeater {
            model: card.compact ? [] : card.messages
            Item {
                id: line
                required property var modelData
                required property int index
                readonly property bool file: !!modelData.file && !modelData.mine
                readonly property var before: card.messages[index - 1]
                readonly property var after: card.messages[index + 1]
                readonly property bool last: !after?.file || !!after.mine
                readonly property bool first: !before?.file || !!before.mine
                readonly property bool inset: card.modern && file
                width: words.width
                height: contents.height + contents.y + (inset && last ? 9 : 0)
                Rectangle {
                    visible: line.inset
                    width: parent.width; y: line.first ? 0 : -12; height: parent.height - y
                    topLeftRadius: line.first ? 12 : 0; topRightRadius: topLeftRadius
                    bottomLeftRadius: line.last ? 12 : 0; bottomRightRadius: bottomLeftRadius
                    color: "#292838"
                }
                Column {
                    id: contents
                    x: line.inset ? 11 : 0
                    y: line.inset ? (line.first ? 9 : 0) : card.xp && line.index === 0 ? 7 : 0
                    width: parent.width - 2 * x; spacing: 3
                    Image {
                        id: thumbnail
                        objectName: "attachmentPreview-" + line.index
                        visible: status === Image.Ready
                        source: card.media && line.modelData.id === card.media.id ? card.media.source : ""
                        asynchronous: true; autoTransform: true
                        sourceSize: Qt.size(600, 360)
                        width: visible ? Math.min(parent.width, 210 * implicitWidth / Math.max(1, implicitHeight)) : 0
                        height: width ? width * implicitHeight / implicitWidth : 0
                        anchors.horizontalCenter: parent.horizontalCenter
                        fillMode: Image.PreserveAspectFit
                        Canvas {
                            visible: card.modern
                            anchors.fill: parent
                            onWidthChanged: requestPaint()
                            onHeightChanged: requestPaint()
                            onPaint: {
                                const p = getContext("2d")
                                p.reset()
                                p.fillStyle = "#292838"
                                for (const x of [0,width]) for (const y of [0,height]) {
                                    p.save()
                                    p.translate(x,y); p.scale(x ? -1 : 1, y ? -1 : 1)
                                    p.beginPath(); p.moveTo(0,0); p.lineTo(8,0)
                                    p.arc(8,8,8,-Math.PI/2,-Math.PI,true)
                                    p.closePath(); p.fill()
                                    p.restore()
                                }
                            }
                        }
                        Rectangle {
                            visible: !!card.media?.video
                            width: 42; height: 42; radius: 21; anchors.centerIn: parent; color: "#b3111220"
                            Words { anchors.centerIn: parent; text: "▶"; color: "#ffffff"; font.pixelSize: 18 }
                        }
                        TapHandler { onTapped: card.messenger.openTalk(false, line.modelData.id) }
                    }
                    Words {
                        objectName: "line-" + line.index
                        rightPadding: line.file ? 36 : 0
                        width: parent.width
                        topPadding: line.file ? 6 : 0
                        bottomPadding: line.file ? 6 : 0
                        FolderButton {
                            objectName: "fileFolder-" + line.index
                            visible: line.file
                            anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                            width: 28; height: 28; scale: card.modern ? 0.95 : 0.84
                            ink: card.modern ? "#dedee9" : "#56513e"
                            enabled: !!card.messenger?.speaker && !!line.modelData.id
                            onClicked: card.messenger.act({to:card.messenger.speaker.id, reveal:line.modelData.id})
                        }
                        maximumLineCount: line.file ? 1 : 5
                        elide: line.file ? Text.ElideMiddle : Text.ElideRight
                        wrapMode: line.file ? Text.NoWrap : Text.Wrap
                        color: card.modern ? (line.file ? "#dedcec" : "#f3f2fa") : line.file || entry.mine ? "#56513e" : "#000"
                        font.pixelSize: !card.modern ? 12 : line.file ? 13 : 14
                        readonly property var entry: line.modelData
                        readonly property bool stuck: !!entry.mine && entry.state !== "sent" && (entry.state !== "waiting" || !card.messenger.speaker?.online || !!card.messenger.refused[card.messenger.speaker.id])
                        text: entry.mine ? qsTr("You: %1").arg(entry.text || entry.file) + (stuck ? "\n" + card.messenger.stateOf(entry, card.messenger.speaker) : "")
                            : entry.file || entry.text
                    }
                }
            }
        }
        C.TextField {
            id: reply
            visible: card.chat
            objectName: "reply"
            width: parent.width; height: card.modern ? 40 : 23
            leftPadding: card.modern ? 15 : 4; rightPadding: card.modern ? 42 : 4
            topPadding: 0; bottomPadding: 0; verticalAlignment: TextInput.AlignVCenter
            maximumLength: 1300; selectByMouse: true
            placeholderText: qsTr("Reply"); placeholderTextColor: card.modern ? "#aaa9bf" : "#aca899"
            color: card.modern ? "#fff" : "#000"
            Accessible.name: qsTr("Reply to %1").arg(card.sender)
            font.family: card.face; font.pixelSize: card.modern ? 14 : 12
            background: Rectangle {
                radius: card.modern ? 20 : 0
                color: card.modern ? "#2b2c38" : "#fff"
                border.color: card.modern ? (reply.activeFocus ? "#b9abff" : "#3c3d4b") : "#7f9db9"
            }
            function send() { if (card.messenger.answer(text.trim())) clear() }
            onPressed: card.Window.window.requestActivate()
            Keys.onReturnPressed: send()
            Keys.onEnterPressed: send()
            Keys.onEscapePressed: card.dismissed()
            Press {
                objectName: "sendReply"
                visible: card.modern; enabled: !!reply.text.trim()
                Accessible.name: qsTr("Send reply")
                x: parent.width - 35; y: 5; width: 30; height: 30
                background: Rectangle { radius: 15; color: parent.enabled ? "#bdaaff" : "#474358" }
                contentItem: Words {
                    text: "\ue74a"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 15
                    color: parent.enabled ? "#201837" : "#c9c2e6"
                    verticalAlignment: Text.AlignVCenter; horizontalAlignment: Text.AlignHCenter
                }
                onClicked: reply.send()
            }
        }
    }
}
