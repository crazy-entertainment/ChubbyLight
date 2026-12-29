import QtQuick
import QtQuick.Effects

Item {
    id: portrait
    required property string art
    // The same screen in a larger picture. It comes forward as clarity grows.
    property string detail
    property real clarity: 0
    property real soft: 0
    property size grain: Qt.size(960, 540)
    property bool zoom
    property int variantIndex: 0
    readonly property int landscape: art.startsWith("art/") ? Math.max(0, variantIndex) : 0
    property real arrival: 0
    function slide(direction) {
        if (!Look.animations) return
        motion.from = direction
        motion.restart()
    }
    NumberAnimation {
        id: motion
        target: portrait; property: "arrival"; to: 0; duration: 240; easing.type: Easing.OutCubic
    }
    property bool dim
    property int corners: 17
    property color surround: Look.background
    property color outline: "transparent"
    property int shade: 0
    property color shadeColor: "#c9080b19"
    clip: true
    // Each new picture fades in over the previous one. One that may no longer be seen goes at once.
    function change() {
        const old = shots.front, next = old === one ? two : one
        fade.stop()
        next.source = art
        next.z = 1
        old.z = 0
        old.opacity = 1
        shots.front = next
        if (visible && Look.animations && old.status === Image.Ready && !art.startsWith("art/")) {
            next.opacity = 0
            fade.target = next
            fade.start()
        } else {
            next.opacity = 1
            old.source = ""
        }
    }
    onArtChanged: if (shots.ready) change()
    Component.onCompleted: {
        one.source = art
        shots.ready = true
    }
    NumberAnimation {
        id: fade
        property: "opacity"; to: 1; duration: 320; easing.type: Easing.InOutQuad
        onFinished: (shots.front === one ? two : one).source = ""
    }
    Item {
        id: shots
        property Image front: one
        property bool ready
        anchors.fill: parent
        opacity: (portrait.dim ? 0.46 : 1) * (1 - Math.abs(portrait.arrival))
        transform: Translate { x: portrait.arrival * portrait.width * 0.24 }
        layer.enabled: portrait.soft > 0.005 && GraphicsInfo.api !== GraphicsInfo.Software
        // A growing picture would otherwise reallocate its blur on every frame.
        layer.textureSize: portrait.grain
        layer.effect: MultiEffect { blurEnabled: true; blur: portrait.soft; blurMax: 32 }
        scale: portrait.zoom ? 1.04 : 1
        Behavior on scale { NumberAnimation { duration: Look.animations ? 280 : 0; easing.type: Easing.OutCubic } }
        component View: Shot {
            // Variations only affect the fallback artwork, never a desktop snapshot.
            mirror: portrait.landscape % 2 === 1
            scale: 1 + (portrait.landscape % 4) * 0.065
            Rectangle {
                anchors.fill: parent
                color: portrait.landscape % 2 ? "#8471be" : "#37667e"
                opacity: portrait.landscape ? 0.06 + (portrait.landscape % 3) * 0.04 : 0
            }
        }
        View { id: one }
        View { id: two }
    }
    Shot {
        visible: !!portrait.detail && opacity > 0
        source: portrait.detail
        opacity: portrait.clarity
    }
    Rectangle {
        anchors.bottom: parent.bottom
        width: parent.width
        height: portrait.shade
        gradient: Gradient {
            GradientStop { position: 0; color: "#00080b19" }
            GradientStop { position: 1; color: portrait.shadeColor }
        }
    }
    // An inset border rounds the image on the software renderer too.
    Rectangle {
        anchors.fill: parent
        anchors.margins: -portrait.corners
        radius: 2 * portrait.corners
        border.width: portrait.corners
        border.color: portrait.surround
        color: "transparent"
    }
    Rectangle { anchors.fill: parent; radius: portrait.corners; color: "transparent"; border.color: portrait.outline }
}
