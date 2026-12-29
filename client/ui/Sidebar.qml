pragma ComponentBehavior: Bound
import QtQuick

Rectangle {
    id: sidebar
    required property var root
    width: root.compact ? 82 : 226
    height: parent.height
    color: "#16171e"
    Rectangle { anchors.right: parent.right; height: parent.height; width: 1; color: "#25262c" }
    Image { x: root.compact ? 29 : 30; y: 28; width: 23; height: 32; source: "art/ChubbyLight.svg"; smooth: false }
    Label {
        x: 64; y: 26; height: 36
        visible: !root.compact
        text: "ChubbyLight"
        font.pixelSize: 21; font.bold: true; font.letterSpacing: -0.7
    }
    component Tab: Press {
        id: tab
        property string target
        property string image
        property string glyph
        property int count
        readonly property bool active: target === (root.settingsPage ? "settings" : root.hivePage ? "hive" : root.ownPage ? root.panel : "")
        Accessible.name: count ? qsTr("%1, %2 new").arg(text).arg(count) : text
        x: root.compact ? 10 : 16
        width: sidebar.width - 2 * x - 1
        height: 47
        onClicked: root.panel = target
        background: Rectangle {
            radius: 10
            color: tab.active || tab.hovered ? "#262336" : "transparent"
            Behavior on color { ColorAnimation { duration: Look.speed } }
        }
        contentItem: Item {
            Image {
                x: root.compact ? 20 : 14; y: 13
                width: 20; height: 20
                visible: !!tab.image
                source: tab.image
                mipmap: true
            }
            Label {
                x: root.compact ? 21 : 15; height: parent.height
                visible: !!tab.glyph
                text: tab.glyph
                font.family: "Segoe MDL2 Assets"
                font.pixelSize: 18
                color: "#bbbccb"
            }
            Label {
                visible: !root.compact
                x: 48; height: parent.height
                text: tab.text
                font.weight: 550
                color: tab.active || tab.hovered ? "#bbabff" : "#bbbccb"
            }
            Count { count: tab.count; x: root.compact ? 34 : parent.width - width - 12; y: root.compact ? 6 : 14 }
        }
    }
    component Count: Rectangle {
        property int count
        visible: count > 0
        width: Math.max(height, number.implicitWidth + 10); height: 19; radius: height / 2
        color: "#bbabff"
        Label { id: number; anchors.centerIn: parent; text: parent.count > 99 ? "99+" : parent.count; color: "#211937"; font.pixelSize: 12; font.bold: true }
    }
    Flickable {
        y: 90; width: parent.width; height: sidebar.height - y - 75
        contentHeight: places.height; clip: true; boundsBehavior: Flickable.StopAtBounds
        Column {
            id: places
            width: parent.width; spacing: 5
            Tab { objectName: "computers"; visible: root.views; text: qsTr("Computers"); image: "art/home.png" }
            Tab { objectName: "myHive"; visible: !!root.hive?.self; target: "hive"; text: qsTr("My Hive"); glyph: "\ue923" }
            Repeater {
                model: root.features.filter(feature => feature.page)
                Column {
                    id: place
                    required property var modelData
                    // What the page has a view of its own for, such as each PC. It unfolds below while the page is open.
                    readonly property var entries: modelData.entries || []
                    width: sidebar.width; spacing: 5
                    Tab {
                        id: head
                        objectName: "page-" + place.modelData.name
                        target: "page " + place.modelData.name
                        text: place.modelData.title; glyph: place.modelData.icon; count: active ? 0 : place.modelData.news || 0
                    }
                    Item {
                        width: parent.width; height: head.active ? unfolded.height : 0
                        visible: height > 0; clip: true
                        Behavior on height { enabled: Look.animations; NumberAnimation { duration: Look.speed; easing.type: Easing.OutCubic } }
                        Column {
                            id: unfolded
                            width: parent.width; spacing: 2; bottomPadding: 6
                            Repeater {
                                // Count only, so a new status doesn't rebuild a row someone is about to click.
                                model: place.entries.length
                                Press {
                                    id: entry
                                    required property int index
                                    readonly property var about: place.entries[index] || ({id:"", text:""})
                                    readonly property bool chosen: about.id === place.modelData.chosen
                                    objectName: "entry-" + about.id
                                    text: about.text
                                    Accessible.name: about.count ? qsTr("%1, %2 new").arg(text).arg(about.count) : text
                                    x: root.compact ? 10 : 34
                                    width: sidebar.width - x - (root.compact ? 11 : 17); height: 36
                                    onClicked: place.modelData.choose(about.id)
                                    background: Rectangle { radius: 9; color: entry.chosen ? "#393352" : entry.hovered ? "#262336" : "transparent" }
                                    contentItem: Item {
                                        Rectangle {
                                            visible: !root.compact || !counted.visible
                                            x: root.compact ? 5 : 13; y: 15; width: 7; height: 7; radius: 4
                                            color: entry.about.active ? "#8ef0b0" : "transparent"; border.color: entry.about.active ? "transparent" : "#69687a"
                                        }
                                        Label {
                                            objectName: "name"
                                            x: !root.compact ? 30 : counted.visible ? counted.width + 3 : 16; height: parent.height
                                            width: parent.width - x - (root.compact ? 0 : counted.visible ? counted.width + 14 : 8)
                                            text: entry.text
                                            elide: Text.ElideRight
                                            font.pixelSize: root.compact ? 12 : 14; font.weight: entry.about.count ? 700 : 500
                                            color: entry.chosen || entry.hovered || entry.about.count ? "#f6f5fc" : "#bbbccb"
                                        }
                                        Count { id: counted; count: entry.about.count || 0; x: root.compact ? 0 : parent.width - width - 9; y: 9 }
                                    }
                                }
                            }
                        }
                    }
                }
            }
        }
    }
    Tab { objectName: "settings"; y: sidebar.height - 65; target: "settings"; text: qsTr("Settings"); image: "art/settings.png" }
}
