import QtQuick

Window {
    id: bubble
    property var home
    property var sourcePage: null
    property alias sender: body.sender
    property alias messages: body.messages
    property alias theme: body.theme
    property var stackWith: null
    property int soloX
    property int soloY
    x: stackWith ? stackWith.soloX : soloX
    y: {
        if (!stackWith) return soloY
        const area = home.trayArea
        const above = stackWith.soloY - 8 - height
        const below = stackWith.soloY + stackWith.height + 8
        const fitsBelow = below + height <= area.y + area.height - 4
        return inside((stackWith.upward && fitsBelow) || above < area.y + 4 ? below : above, area.y, area.height, height)
    }
    signal dismissed()
    signal faded()
    signal opened()
    // The classic tail points up or down. Beside a vertical taskbar it would point into empty space.
    readonly property bool beside: !!home && home.trayIcon.width > 0 &&
        (home.trayIcon.x + home.trayIcon.width / 2 < home.trayArea.x ||
         home.trayIcon.x + home.trayIcon.width / 2 >= home.trayArea.x + home.trayArea.width)
    readonly property int tail: body.theme === 0 && !stackWith && !beside && home?.trayIcon.width > 0 ? 19 : 0
    readonly property alias draft: body.draft
    readonly property bool busy: hover.hovered || draft.length > 0 || (draft.activeFocus && active)
    // How far the point of the tail is from the side it is closer to.
    property real tip: 0
    property bool pointing: false  // There is an icon to point at.
    // The taskbar can be on any side of the screen.
    property bool leftward: false
    property bool upward: false
    transientParent: null
    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.WindowStaysOnTopHint | Qt.NoDropShadowWindowHint
            | (sourcePage ? 0 : Qt.WindowDoesNotAcceptFocus)
    color: "transparent"
    property NumberAnimation fade: NumberAnimation {
        target: bubble.contentItem; property: "opacity"
        easing.type: Easing.InOutQuad
        onFinished: if (to === 0) bubble.faded()
    }
    function fadeTo(value) {
        fade.stop()
        if (!home.animationsEnabled) { contentItem.opacity = value; return }
        fade.to = value
        fade.duration = value ? 190 : 280
        fade.start()
    }
    width: body.width; height: body.height + tail
    function inside(position, start, span, size) {
        return Math.round(Math.max(start + 4, Math.min(position, start + span - size - 4)))
    }
    function place() {
        const icon = home.trayIcon, area = home.trayArea
        pointing = tail > 0
        const middle = pointing || beside ? icon.x + icon.width / 2 : area.x + area.width
        leftward = middle < area.x + area.width / 2
        upward = icon.width > 0 && icon.y + icon.height / 2 < area.y + area.height / 2
        soloX = inside(middle - (leftward ? 60 : width - 60), area.x, area.width, width)
        const anchor = beside ? icon.y + (icon.height - height) / 2
                     : upward ? icon.y + icon.height - 2 : (icon.width > 0 ? icon.y + 2 : area.y + area.height - 4) - height
        soloY = inside(anchor, area.y, area.height, height)
        // Clear of the round corner, even for an icon at the very edge.
        tip = Math.max(10, Math.round(leftward ? middle - soloX : soloX + width - middle))
    }
    onStackWithChanged: if (visible) place()
    onTailChanged: if (visible) place()
    Connections {
        target: bubble.home || null
        function onTrayIconChanged() { if (bubble.visible) bubble.place() }
        function onTrayAreaChanged() { if (bubble.visible) bubble.place() }
    }
    onWidthChanged: if (visible) place()
    onHeightChanged: if (visible) place()
    onClosing: close => { close.accepted = false; bubble.dismissed() }
    HoverHandler { id: hover }
    Notice {
        id: body
        y: bubble.upward ? bubble.tail : bubble.height - bubble.tail - height
        messenger: bubble.sourcePage
        stackWidth: bubble.stackWith?.width || 0
        canStop: {
            if (!compact || !messages[0]?.viewer) return false
            const viewers = bubble.home.computers.filter(pc => pc.viewing)
            return viewers.length === 1 && viewers[0].id === messages[0].viewer
        }
        onStopSharing: { bubble.home.stopSharingRequested(); bubble.dismissed() }
        onOpened: bubble.opened()
        onDismissed: bubble.dismissed()
    }
    Canvas {
        // Begins on the outline of the bubble, so both are one line.
        visible: bubble.pointing && bubble.tail > 0
        x: bubble.leftward ? bubble.tip : parent.width - bubble.tip - width
        y: bubble.upward ? 0 : bubble.height - bubble.tail - 1
        width: 20; height: 20
        transform: Scale { origin.x: 10; origin.y: 10; xScale: bubble.leftward ? -1 : 1; yScale: bubble.upward ? -1 : 1 }
        onPaint: {
            const pen = getContext("2d")
            pen.reset()
            pen.fillStyle = "#ffffe1"
            pen.moveTo(.5, 0)
            pen.lineTo(19.5, 19)
            pen.lineTo(19.5, 0)
            pen.fill()
            pen.stroke()
        }
    }
}
