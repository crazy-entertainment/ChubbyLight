import QtQuick

Picker {
    id: choice
    required property var root
    Accessible.name: qsTr("Open in")
    readonly property string windowed: qsTr("Windowed")
    readonly property string borderless: qsTr("Borderless")
    readonly property string fullscreen: qsTr("Fullscreen")
    model: root.several && root.beside?.combined ? [windowed, borderless] : [windowed, borderless, fullscreen]
    currentValue: !root.openFullscreen ? windowed : root.openExclusive ? fullscreen : borderless
    leftPadding: 34; rightPadding: 27
    contentItem: Label {
        text: choice.displayText
        font.pixelSize: 13; font.weight: 600
        color: "#e4dcff"
    }
    background: Rectangle {
        radius: 10
        color: choice.down || choice.hovered ? "#493e70" : "#352e51"
        border.color: choice.visualFocus ? "#f6f5fc" : "#8171ba"
        Rectangle {
            x: 11; anchors.verticalCenter: parent.verticalCenter
            width: 16; height: 12; radius: 2
            border.color: "#cec1ff"; color: "transparent"
            visible: choice.currentIndex !== 2
            Rectangle {
                anchors.horizontalCenter: parent.horizontalCenter
                y: 3; width: 10; height: choice.currentIndex === 0 ? 1 : 6
                color: "#cec1ff"
            }
        }
        Label {
            visible: choice.currentIndex === 2
            x: 11; height: parent.height
            text: "\ue740"
            font.family: "Segoe MDL2 Assets"; font.pixelSize: 14
            color: "#cec1ff"
            Accessible.ignored: true
        }
    }
    onActivated: i => {
        root.chooseForComputer("fullscreen", i !== 0)
        root.chooseForComputer("exclusive", i === 2)
    }
}
