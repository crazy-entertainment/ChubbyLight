pragma ComponentBehavior: Bound
import QtQuick

// When the numbers over a stream appear, which ones, and what they look like.
HivePanel {
    id: panel
    required property var root
    heading: qsTr("Stream statistics")
    buttonName: "customize"
    readonly property bool showing: root.playback.diagnostics !== 0
    property int section: 0
    expanded: true
    HiveRow {
        pinHome: panel.root; pinKey: "diagnostics"
        title: qsTr("In-stream overlay")
        detail: qsTr("Toggle with Ctrl+Alt+Shift+S")
        Picker {
            objectName: "pick-diagnostics"
            Accessible.name: qsTr("Stream statistics")
            model: panel.root.statisticsOptions[0].choices
            currentIndex: panel.root.playback.diagnostics
            onActivated: i => panel.root.changePlayback("diagnostics", i)
        }
    }
    Item {
        visible: panel.showing
        width: parent.width; height: 46
        Rectangle { width: parent.width; height: 1; y: parent.height - 1; color: "#343542" }
        Row {
            spacing: 8
            Repeater {
                model: [qsTr("Warnings"), qsTr("Metrics"), qsTr("Appearance")]
                Press {
                    id: tab
                    required property int index
                    required property string modelData
                    readonly property bool selected: panel.section === index
                    objectName: "statisticsTab" + index
                    text: modelData
                    width: Math.min(122, (panel.width - 58) / 3); height: 46
                    Accessible.role: Accessible.PageTab
                    Accessible.selected: selected
                    onClicked: panel.section = index
                    background: Rectangle {
                        color: tab.hovered ? "#292936" : "transparent"
                        radius: 8
                        Rectangle {
                            visible: tab.selected
                            y: parent.height - 3; width: parent.width; height: 3
                            radius: 1.5; color: "#bdacff"
                        }
                    }
                    contentItem: Label {
                        text: tab.text; horizontalAlignment: Text.AlignHCenter
                        color: tab.selected ? "#d0c1ff" : tab.hovered ? "#ffffff" : "#bbbccc"
                        font.pixelSize: 14; font.weight: tab.selected ? 650 : 500
                    }
                }
            }
        }
    }
    Item {
        id: content
        visible: panel.showing
        width: parent.width
        readonly property bool split: panel.section !== 0 && width >= 800
        height: Math.max(form.height, preview.visible ? preview.y + preview.height : 0) + 12
        Rectangle {
            visible: content.split
            x: form.width + 23; y: 16; width: 1; height: parent.height - 32
            color: "#343542"
        }
        Column {
            id: form
            width: content.split ? Math.floor(parent.width * 0.56) : parent.width
            topPadding: 8
            Label {
                visible: panel.section === 1
                width: parent.width; topPadding: 18; bottomPadding: 4
                wrapMode: Text.WordWrap; color: "#b9bbcc"; font.pixelSize: 14
                text: qsTr("Choose the metrics shown when the full overlay is open.")
            }
            Repeater {
                model: panel.root.statisticsOptions.filter(f => f.threshold || f.look || f.key === "statsDelay")
                Item {
                    id: choice
                    required property var modelData
                    readonly property string key: modelData.key
                    readonly property var value: panel.root.playback[key]
                    readonly property var values: modelData.values || []
                    visible: panel.section === (modelData.look ? 2 : 0)
                    width: parent.width; height: 56
                    Label {
                        text: choice.key === "statsDelay" ? qsTr("Warn if a limit is exceeded for") : choice.modelData.title
                        font.pixelSize: 14
                        height: parent.height
                        width: parent.width - (swatches.visible ? swatches.width : control.width) - 8
                    }
                    Picker {
                        id: control
                        anchors.right: parent.right
                        visible: !choice.modelData.colors
                        anchors.verticalCenter: parent.verticalCenter
                        objectName: "pick-" + choice.key
                        Accessible.name: choice.modelData.title
                        searchHint: choice.modelData.search || ""
                        model: choice.values.map(value => {
                            if (choice.key === "statsDelay") return value === 1 ? qsTr("1 second") : qsTr("%1 seconds").arg(value)
                            const label = value + (choice.modelData.unit || "")
                            return choice.modelData.threshold ? qsTr("Above %1").arg(label) : label
                        })
                        currentIndex: choice.values.indexOf(choice.value)
                        onActivated: i => panel.root.changePlayback(choice.key, choice.values[i])
                    }
                    Row {
                        id: swatches
                        anchors.right: parent.right; anchors.verticalCenter: parent.verticalCenter
                        visible: !!choice.modelData.colors
                        spacing: 5
                        Repeater {
                            model: choice.modelData.colors || []
                            Press {
                                id: dot
                                required property int index
                                required property var modelData
                                objectName: choice.modelData.key + "-" + index
                                width: 27; height: 27
                                Accessible.name: choice.modelData.title + ": " + modelData[1]
                                Accessible.role: Accessible.RadioButton
                                Accessible.checkable: true
                                Accessible.checked: choice.value === modelData[0]
                                onClicked: panel.root.changePlayback(choice.modelData.key, modelData[0])
                                background: Rectangle {
                                    radius: width / 2; color: "transparent"
                                    border.width: 2; border.color: choice.value === dot.modelData[0] ? "#f6f5fc" : dot.hovered ? "#87899f" : "transparent"
                                    Rectangle {
                                        anchors.fill: parent; anchors.margins: 4
                                        radius: width / 2; color: "#" + dot.modelData[0].toString(16).padStart(6, "0")
                                    }
                                }
                                contentItem: Item {}
                            }
                        }
                    }
                }
            }
            Label {
                visible: panel.section === 0
                width: parent.width; topPadding: 10; bottomPadding: 18
                wrapMode: Text.WordWrap; color: "#a8a9be"; font.pixelSize: 13
                text: qsTr("Frame timing limits adjust to the stream’s frame rate.")
            }
            Flow {
                id: parts
                readonly property var option: panel.root.statisticsOptions[1]
                visible: panel.section === 1
                width: parent.width; spacing: 16; topPadding: 12; bottomPadding: 16
                Repeater {
                    model: parts.option.parts
                    Toggle {
                        required property int index
                        required property string modelData
                        width: Math.floor((parts.width + parts.spacing) / 2) - parts.spacing
                        objectName: "part-values-" + index
                        text: modelData
                        on: !!(panel.root.playback.values & 1 << index)
                        onClicked: panel.root.changePlayback("values", panel.root.playback.values ^ 1 << index)
                    }
                }
            }
        }
        Item {
            id: preview
            visible: panel.section !== 0
            x: content.split ? form.width + 48 : 0
            y: content.split ? 0 : form.height
            width: parent.width - x
            height: caption.height + (sample.visible ? sample.implicitHeight : example.height) + 20
            Label {
                id: caption
                text: qsTr("Overlay preview")
                topPadding: 20; bottomPadding: 12
                color: "#b9bbcc"; font.pixelSize: 14
            }
            Image {
                id: example
                objectName: "statisticsExample"
                readonly property var p: panel.root.playback
                readonly property real dense: Screen.devicePixelRatio
                visible: preview.visible && panel.expanded && panel.visible && panel.root.settingsPage && p.diagnostics !== 0
                y: caption.height
                width: Math.min(parent.width, implicitWidth / dense, implicitHeight ? 260 * implicitWidth / implicitHeight : parent.width)
                height: implicitWidth ? implicitHeight * width / implicitWidth : 0
                asynchronous: true; retainWhileLoading: true
                source: visible && panel.root.statisticsPictures
                    ? panel.root.statisticsPictures + [19, 2, p.values, p.statsSize, p.statsText, p.statsAlarm, p.statsBackground,
                                                       dense, p.statsNetwork, p.statsLoss, p.statsJitter, p.statsDelay, encodeURIComponent(p.statsFont)].join("/") : ""
            }
            Label {
                id: sample
                visible: !panel.root.statisticsPictures
                y: caption.height; padding: 10
                width: Math.min(implicitWidth, parent.width)
                // The standalone QML view has no C++ statistics renderer.
                objectName: "statisticsFallback"
                text: parts.option.parts.filter((name, i) => panel.root.playback.values & (1 << i)).join("\n")
                color: "#" + panel.root.playback.statsText.toString(16).padStart(6, "0")
                font.family: panel.root.playback.statsFont; font.pixelSize: panel.root.playback.statsSize
                Rectangle { z: -1; anchors.fill: parent; color: "#090a0f"; opacity: panel.root.playback.statsBackground / 100 }
            }
        }
    }
}
