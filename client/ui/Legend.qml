pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Effects

Item {
    id: legend
    required property var root
    required property Window ribbon
    required property var stage
    required property Item hole
    // Whether a question lies over it.
    required property bool covered
    readonly property alias tip: tip
    objectName: "legend"
    // A question about this stream belongs in front of it.
    readonly property bool apart: !covered && (leaving || root.launcherVisible)
    parent: apart ? ribbon.contentItem : root
    anchors.fill: parent
    readonly property bool wanted: root.playing && !root.interrupted && !root.panel
    property bool shown
    property bool leaving
    property bool opening
    property string line
    readonly property string say: root.watching ? qsTr("Desktop · %1").arg(root.peerName) : root.progressText(stage.step)
    readonly property bool busy: root.connecting
    // Without a new step it keeps saying the last one, also while it fades.
    onSayChanged: if (wanted && (root.watching || stage.step)) line = say
    onBusyChanged: if (wanted) opening = busy
    onWantedChanged: {
        fading.stop()
        leaving = !wanted && Look.animations
        if (wanted) {
            line = say
            opening = busy
            gone = bite = 0
            shown = true
        } else if (!leaving) shown = false
        else {
            // Around the pointer it goes first.
            spot = pointer.hovered ? pointer.point.position : Qt.point(-1, -1)
            strength = opacity
            fading.start()
        }
    }
    property real gone: 0
    property real bite: 0
    property real strength: 1
    property point spot
    HoverHandler { id: pointer }
    SequentialAnimation {
        id: fading
        ParallelAnimation {
            NumberAnimation { target: legend; property: "gone"; from: 0; to: 1; duration: root.presented ? 850 : 260; easing.type: Easing.InOutQuad }
            NumberAnimation { target: legend; property: "bite"; from: 0; to: 1; duration: root.presented ? 650 : 260; easing.type: Easing.OutCubic }
        }
        ScriptAction { script: legend.shown = legend.leaving = false }
    }
    visible: shown
    opacity: leaving ? strength * (1 - gone) : stage.progress
    layer.enabled: leaving && spot.x >= 0 && GraphicsInfo.api !== GraphicsInfo.Software
    layer.effect: MultiEffect { maskEnabled: true; maskSource: hole; maskInverted: true; maskThresholdMin: 0.5; maskSpreadAtMin: 1 }
    readonly property real edge: stage.edge
    Rectangle {
        anchors.left: parent.left; anchors.right: parent.right; anchors.bottom: parent.bottom
        height: stage.fullHeight * 0.42
        bottomLeftRadius: stage.display ? 0 : 8; bottomRightRadius: bottomLeftRadius
        gradient: Gradient {
            GradientStop { position: 0; color: "#0005070f" }
            GradientStop { position: 1; color: "#f505070f" }
        }
    }
    Column {
        id: shortcut
        visible: width + 24 + status.limit <= legend.width - 2 * legend.edge && height + legend.edge <= legend.height
        anchors.left: parent.left; anchors.bottom: parent.bottom; anchors.margins: stage.edge
        spacing: 10
        Canvas {
            objectName: "quitGuide"
            width: Math.min(330, stage.fullWidth * 0.235)
            height: Math.round(width * 0.55)
            visible: legend.opening
            onWidthChanged: requestPaint()
            onVisibleChanged: if (visible) requestPaint()
            onPaint: {
                const ctx = getContext("2d")
                ctx.reset()
                ctx.scale(width / 280, height / 154)
                function box(x, y, w, h, r, color) {
                    ctx.beginPath()
                    ctx.roundedRect(x, y, w, h, r, r)
                    ctx.fillStyle = color
                    ctx.fill()
                }
                box(1, 1, 278, 152, 10, "rgba(13,12,33,0.78)")
                ctx.strokeStyle = "rgba(227,220,255,0.32)"
                ctx.stroke()
                ctx.textAlign = "center"
                ctx.textBaseline = "middle"
                const rows = ["Esc 1 2 3 4 5 6 7 8", "Tab Q W E R T Y U I", "Caps A S D F G H J K",
                              "Shift Z X C V B N M", "Ctrl ⊞ Alt Space"]
                rows.forEach((row, i) => {
                    let x = 9
                    row.split(" ").forEach(k => {
                        const lit = ["Ctrl", "Shift", "Alt", "Q"].includes(k)
                        const w = k === "Space" ? 149 : k.length > 1 ? 43 : 25
                        const y = 9 + i * 28
                        box(x, y, w, 24, 4, lit ? "#d6bdff" : "rgba(235,231,255,0.13)")
                        ctx.fillStyle = lit ? "#22173d" : "#d1cde8"
                        ctx.font = (lit ? "bold " : "") + "12px 'Segoe UI'"
                        if (k !== "Space") ctx.fillText(k, x + w / 2, y + 12)
                        x += w + 4
                    })
                })
                const fade = ctx.createLinearGradient(160, 64, 215, 36)
                fade.addColorStop(0, "black")
                fade.addColorStop(1, "transparent")
                ctx.globalCompositeOperation = "destination-in"
                ctx.fillStyle = fade
                ctx.fillRect(0, 0, 280, 154)
            }
        }
        Label {
            text: qsTr("Disconnect   Ctrl + Shift + Alt + Q")
            font.weight: 600; font.pixelSize: 13
        }
    }
    Column {
        // Reserve the whole status area so the tip stays still when the step changes.
        visible: legend.opening && width >= 240 && height + legend.edge <= legend.height
        width: Math.max(0, Math.min(510, legend.width - 2 * (legend.edge + Math.max(shortcut.width, status.limit) + 24)))
        anchors.horizontalCenter: parent.horizontalCenter
        anchors.bottom: parent.bottom; anchors.bottomMargin: stage.edge
        spacing: 7
        Label {
            width: parent.width; horizontalAlignment: Text.AlignHCenter
            text: qsTr("TIP"); color: "#dcc6ff"
            font.pixelSize: 12; font.weight: 700; font.letterSpacing: 2
        }
        Label {
            id: tip
            objectName: "streamTip"
            width: parent.width; wrapMode: Text.Wrap; horizontalAlignment: Text.AlignHCenter
            font.weight: 600; font.pixelSize: Math.min(22, Math.max(15, stage.fullWidth * 0.014))
            readonly property var tips: [qsTr("Press Ctrl + Shift + Alt + D to minimize this stream, then open another PC in ChubbyLight."),
                qsTr("Leave system shortcuts unchecked to use Alt+Tab on this PC."),
                qsTr("For a steadier stream, try connecting both PCs with Ethernet."),
                qsTr("Use Pause hosting in the tray to stop sharing your screen for a while."),
                qsTr("Mouse acting up in a game? Ctrl + Shift + Alt + M switches between desktop and game mouse.")]
            readonly property var fun: [qsTr("When was the last time you heard the Wilhelm scream?"),
                qsTr("ChubbyLight grew out of Sunshine and Moonlight. Thanks to both teams!")]
            function next() {
                const choices = (Math.random() < 0.25 ? fun : tips).filter(t => t !== text)
                text = choices[Math.floor(Math.random() * choices.length)]
            }
            SequentialAnimation {
                running: legend.opening && !legend.leaving && Look.animations; loops: Animation.Infinite
                PropertyAction { target: tip; property: "opacity"; value: 1 }
                PauseAnimation { duration: 4200 }
                NumberAnimation { target: tip; property: "opacity"; to: 0; duration: 350 }
                ScriptAction { script: tip.next() }
                NumberAnimation { target: tip; property: "opacity"; to: 1; duration: 350 }
            }
        }
    }
    Row {
        id: status
        readonly property real limit: Math.min(legend.width - 2 * legend.edge, Math.max(360, Math.min(456, legend.width * 0.30)))
        anchors.right: parent.right; anchors.bottom: parent.bottom; anchors.margins: stage.edge
        spacing: 12
        Spinner {
            id: spinner
            objectName: "spinner"
            width: 26; height: 26; y: (stopAction.height - height) / 2
            visible: legend.opening && Look.animations
        }
        Label {
            height: stopAction.height
            width: Math.min(implicitWidth, Math.max(0, status.limit - stopAction.width - status.spacing
                            - (spinner.visible ? spinner.width + status.spacing : 0)))
            objectName: "progressText"
            text: legend.line
            font.pixelSize: 14
            onTextChanged: if (legend.shown && Look.animations) updateLine.restart()
            NumberAnimation on opacity { id: updateLine; running: false; from: 0.5; to: 1; duration: 180 }
            font.weight: 600
            wrapMode: Text.Wrap; maximumLineCount: 2
        }
        Action {
            id: stopAction
            objectName: "disconnect"
            primary: true
            text: legend.opening ? qsTr("Cancel") : qsTr("Disconnect")
            onClicked: if (legend.wanted) root.disconnectRequested()
        }
    }
}
