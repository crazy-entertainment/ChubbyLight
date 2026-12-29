pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

Picker {
    id: audio
    required property var home
    required property bool input
    property bool compact: false
    readonly property var mic: home.featurePage("Microphone")
    readonly property var sources: mic?.found?.sources || []
    readonly property string selectedKey: input ? mic?.found?.source || "" : home.speaker
    readonly property var keys: input ? ["", "off", ...sources.map(d => d.key)] : ["", ...home.speakers]
    readonly property string title: input ? qsTr("Microphone on this PC") : qsTr("Play stream audio on this PC")
    readonly property string choice: currentIndex < 0 ? qsTr("Device unavailable") : model[currentIndex] || ""
    enabled: !input || (!!mic?.found && !mic.stopped && !mic.saving && !mic.refreshing)
    model: input ? [qsTr("System default"), qsTr("Off"), ...sources.map(d => d.name)]
                 : [qsTr("System default"), ...home.speakers]
    currentIndex: keys.indexOf(selectedKey)
    displayText: choice
    menuWidth: 350
    Accessible.name: title + " · " + choice
    onActivated: index => {
        if (input) mic.select("source", keys[index])
        else home.chooseSpeaker(keys[index])
    }
    C.ToolTip.visible: hovered && !popup.visible
    C.ToolTip.delay: 350
    C.ToolTip.text: title + " · " + choice
    width: compact ? 40 : Look.settingWidth
    height: compact ? 40 : 39
    leftPadding: compact ? 0 : 12
    rightPadding: compact ? 0 : 32
    indicator.visible: !compact
    contentItem: Label {
        text: audio.compact ? (audio.input ? (audio.selectedKey === "off" ? "\ue74f" : "\ue720") : "\ue767") : audio.choice
        font.family: audio.compact ? "Segoe MDL2 Assets" : audio.font.family
        font.pixelSize: audio.compact ? 18 : 14
        horizontalAlignment: audio.compact ? Text.AlignHCenter : Text.AlignLeft
        color: !audio.enabled ? "#9292a4" : audio.currentIndex < 0 ? "#ffd78e" : "#f6f5fc"
    }
}