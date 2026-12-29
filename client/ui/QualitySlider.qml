import QtQuick
import QtQuick.Controls.Basic as C

C.Slider {
    id: slider
    required property var steps
    required property real current
    signal picked(real amount)
    padding: 0
    from: 0; to: slider.steps.length - 1; stepSize: 1
    snapMode: C.Slider.SnapAlways
    value: {
        const i = slider.steps.findIndex(v => v >= slider.current)
        if (i <= 0) return i < 0 ? to : 0
        const start = slider.steps[i - 1]
        return i - 1 + (slider.current - start) / (slider.steps[i] - start)
    }
    onMoved: picked(steps[Math.round(value)])
    background: Rectangle {
        y: (slider.height - height) / 2; width: slider.width; height: 5
        radius: 3; color: "#393a49"
        Rectangle {
            width: slider.handle.x + slider.handle.width / 2; height: parent.height; radius: 3
            color: "#b59aff"
        }
    }
    handle: Rectangle {
        x: slider.visualPosition * (slider.width - width)
        y: (slider.height - height) / 2
        width: 15; height: 15; radius: 8; color: "#f3edff"
        scale: slider.pressed || slider.hovered || slider.visualFocus ? 1.2 : 1
        border.color: slider.visualFocus ? "#9270ff" : "#e0d4ff"
    }
}
