pragma ComponentBehavior: Bound
import QtQuick

// What this PC has and what it could have. Setup shows what is about to happen before anything does, and asks Windows.
Column {
    id: panel
    required property var root
    required property Flickable view
    readonly property int installed: root.version?.features || 0
    readonly property int adds: catalog.selection & ~installed
    readonly property int removes: installed & ~catalog.selection
    readonly property bool changed: !!(adds | removes)
    property bool keep: true
    spacing: 18
    onInstalledChanged: catalog.selection = installed
    Component.onCompleted: catalog.selection = installed
    Catalog { id: catalog; entries: panel.root.catalog }

    // The settings of the launcher that belong to a feature.
    function settingsOf(name) {
        if (name === "Viewer") return ["playback", "monitors", "resolution", "fps", "bitrate", "streamSpeaker"]
        return Object.keys(root.featurePage(name)?.savedChoices || {})
    }
    function review() {
        const forget = {}
        if (!keep) for (const name of catalog.names(removes)) forget[name] = settingsOf(name)
        root.featuresRequested({features:catalog.selection, forget})
    }

    HivePanel {
        Repeater {
            model: catalog.sorted
            HiveRow {
                id: row
                required property var modelData
                readonly property bool chosen: !!(catalog.selection & modelData.bit)
                title: modelData.name
                detail: catalog.about(modelData) + "  " + (panel.adds & modelData.bit ? qsTr("Will be added, %1.").arg(catalog.sizeText(modelData.size || 0))
                    : panel.removes & modelData.bit ? qsTr("Will be removed.") : row.chosen ? "" : qsTr("Not installed, %1.").arg(catalog.sizeText(modelData.size || 0)))
                Toggle {
                    objectName: "install-" + row.modelData.name
                    Accessible.name: row.title
                    Accessible.description: row.detail
                    enabled: !root.preparing && panel.installed >= 0 && catalog.usable(row.modelData)
                    opacity: enabled ? 1 : 0.55
                    on: row.chosen
                    onClicked: catalog.toggle(row.modelData)
                }
            }
        }
    }
    HivePanel {
        HiveRow {
            title: qsTr("Features for a PC without internet")
            detail: qsTr("Saves what this PC has in one file. Put it beside ChubbyLight.exe on the other PC. It is no invitation, so anyone may have it.")
            Action { objectName: "exportFeatures"; enabled: !root.exporting && panel.installed > 0; text: qsTr("Save to a file…"); onClicked: root.featuresExported() }
        }
    }
    // The end of the list. While that is out of sight, this stays at the lower edge, so nobody misses that there is something left to confirm.
    Item {
        visible: panel.changed
        width: parent.width; height: bar.height; z: 1
        MouseArea { anchors.fill: bar }
        HivePanel {
            id: bar
            y: Math.min(0, panel.view.contentY + panel.view.height - 14 - height - parent.y - panel.parent.y)
            color: "#262336"; border.color: "#8171ba"
            HiveRow {
                title: [panel.adds ? qsTr("Adds %1").arg(catalog.names(panel.adds).join(", ")) : "", panel.removes ? qsTr("Removes %1").arg(catalog.names(panel.removes).join(", ")) : ""].filter(Boolean).join(" · ")
                detail: qsTr("You see a summary first. ChubbyLight closes for a moment, and streams on this PC end.")
                Action { objectName: "undoFeatures"; enabled: !root.preparing; text: qsTr("Undo"); onClicked: catalog.selection = panel.installed }
                Action { objectName: "reviewFeatures"; primary: true; enabled: !root.preparing; text: root.preparing ? qsTr("Getting ready…") : qsTr("Review…"); onClicked: panel.review() }
            }
            HiveRow {
                visible: !!panel.removes
                title: qsTr("Keep the settings of what gets removed")
                detail: qsTr("What others were allowed to do with it ends either way. Whoever you blocked stays blocked if you keep them.")
                Toggle { objectName: "keepSettings"; Accessible.name: qsTr("Keep the settings of what gets removed"); on: panel.keep; onClicked: panel.keep = !panel.keep }
            }
        }
    }
}
