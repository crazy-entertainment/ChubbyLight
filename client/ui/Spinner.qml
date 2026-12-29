import QtQuick

// Turns for as long as it is visible.
Item {
    id: spinner
    Canvas {
        anchors.fill: parent
        onPaint: {
            const ctx = getContext("2d"), r = width / 2
            ctx.reset()
            ctx.lineWidth = 3
            ctx.lineCap = "round"
            for (let i = 0; i < 24; ++i) {
                ctx.beginPath()
                ctx.strokeStyle = Qt.rgba(0.84, 0.76, 1, i / 23)
                ctx.arc(r, r, r - 2, i * 0.2, i * 0.2 + 0.24)
                ctx.stroke()
            }
        }
    }
    RotationAnimation on rotation { running: spinner.visible && Look.animations; from: 0; to: 360; duration: 950; loops: Animation.Infinite }
}
