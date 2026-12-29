pragma ComponentBehavior: Bound
import QtQuick

Column {
    id: form
    required property var root
    required property var display
    readonly property string scope: "screen-" + (display?.key || "")
    readonly property var quality: root.localQualityFor(display)
    readonly property int wide: quality.pixelWidth || root.streamWidth(quality.resolution)
    spacing: 8

    Repeater {
        model: form.root.qualityFields.filter(f => f.key !== "bitrate")
        Item {
            id: field
            required property var modelData
            readonly property string key: modelData.key
            readonly property bool resolution: key === "resolution"
            readonly property int current: form.quality[key]
            readonly property var options: {
                const values = modelData.values.map(v => ({v, w:resolution ? form.root.streamWidth(v) : 0}))
                function include(v, w) {
                    if (!values.some(o => o.v === v && o.w === w)) values.push({v,w})
                }
                const d = form.display
                if (resolution && d && form.root.validSize(d.nativeWidth, d.nativeHeight))
                    include(d.nativeHeight, d.nativeWidth)
                if (key === "fps" && d) {
                    for (const rate of [d.refreshHz, d.maxHz])
                        if (form.root.validQuality(modelData, rate)) include(rate, 0)
                }
                include(current, resolution ? form.wide : 0)
                return values.sort((a,b) => a.v - b.v || a.w - b.w)
            }
            function label(o) {
                if (resolution) return form.root.resolutionLabel(o.w, o.v, form.display)
                if (o.v === form.display?.maxHz) return qsTr("%1 FPS (max Hz)").arg(o.v)
                if (o.v === form.display?.refreshHz) return qsTr("%1 FPS (display)").arg(o.v)
                return o.v + modelData.unit
            }
            function selectedIndex() {
                return options.findIndex(o => o.v === current && (!resolution || o.w === form.wide))
            }
            width: form.width; height: 38
            Label { width: pick.x - 8; height: parent.height; text: field.modelData.title; font.pixelSize: 14 }
            Picker {
                id: pick
                anchors.right: parent.right
                objectName: field.key + "Picker"
                Accessible.name: field.modelData.title
                width: Math.min(Look.settingWidth, field.width - 98); height: parent.height
                visible: !custom.visible
                model: field.options.map(o => field.label(o)).concat(qsTr("Custom…"))
                currentIndex: field.selectedIndex()
                onActivated: i => {
                    const o = field.options[i]
                    if (o) {
                        form.root.changeQuality(form.scope, field.key, o.v, o.w)
                    } else if (i === field.options.length) {
                        currentIndex = Qt.binding(() => field.selectedIndex())
                        custom.visible = true
                        custom.forceActiveFocus()
                    }
                }
            }
            QualityInput {
                id: custom
                objectName: "custom-" + field.key
                anchors.fill: pick
                visible: false
                root: form.root; scope: form.scope; option: field.modelData
                current: field.current; pixelWidth: form.quality.pixelWidth || 0
                onDismissed: { visible = false; pick.forceActiveFocus() }
                onActiveFocusChanged: if (!activeFocus) visible = false
            }
            Connections {
                target: form
                function onScopeChanged() {
                    custom.visible = false
                    if (pick.popup.visible) pick.popup.close()
                }
            }
        }
    }
    Item {
        id: bitrate
        readonly property var option: form.root.qualityFields.find(f => f.key === "bitrate")
        width: form.width; height: 38
        Label { text: bitrate.option.title; font.pixelSize: 14; height: parent.height }
        QualitySlider {
            id: rate
            objectName: "bitrateSlider"
            anchors.right: amount.left; anchors.rightMargin: 16
            width: Math.min(300, Math.max(0, amount.x - 120)); height: parent.height
            Accessible.name: bitrate.option.title
            Accessible.description: amount.saved + bitrate.option.unit
            steps: bitrate.option.values
            current: form.quality.bitrate
            onPicked: kbps => form.root.changeQuality(form.scope, "bitrate", kbps)
        }
        QualityInput {
            id: amount
            objectName: "bitrateAmount"
            anchors.right: parent.right; width: 114; height: parent.height
            root: form.root; option: bitrate.option; scope: form.scope
            current: form.quality.bitrate
            onDismissed: rate.forceActiveFocus()
        }
    }
}
