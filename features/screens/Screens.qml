pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C
import QtQuick.Templates as T

// The launcher's part of the feature "Multiple screens": the other screens beside the one that is already chosen.
QtObject {
    id: page
    property var home
    readonly property string name: "Multiple screens"
    // The launcher shows this around the chosen PC. It knows the space there and draws the pictures.
    readonly property Component beside: Component {
        Item {
            id: group
            readonly property var home: page.home
            readonly property var otherScreens: {
                const cards = home.replacement ? [] : home.sources.filter(s => s.id !== home.sourceId)
                // A feature may make further screens. Its first one can already stand in place of the monitors.
                const extra = selected.filter(id => home.replacement || makerOf(id))
                extra.forEach((id,i) => cards.push({id, name:(makerOf(id) || home.maker)?.title(i + (home.replacement ? 2 : 1)) || ""}))
                if (home.maker && (home.replacement || home.sourceId) && selected.length < 7)
                    cards.push({id:"add", name:home.maker.addTitle})
                return cards
            }
            function makerOf(id) { return home.features.find(f => f.addTitle && id.startsWith(f.key + "-")) }
            property var assigned: ({})
            property bool combined: false
            readonly property string layoutKey: "combineScreens"
            readonly property string layoutChoice: home.displays.length > selected.length || !combined
                ? qsTr("Combine screens in one window") : ""
            function toggleLayout() {
                if (!combined) {
                    combined = true
                } else {
                    const free = home.displays.filter(d => d.key !== home.destination?.key)
                    if (free.length < selected.length) return
                    const next = {}
                    selected.forEach(id => {
                        const index = free.findIndex(d => d.key === assigned[id])
                        next[id] = free.splice(Math.max(0, index), 1)[0].key
                    })
                    assigned = next
                    combined = false
                }
                home.chooseForComputer("combined", combined)
            }
            readonly property var shown: ({feature:page.name, combined})
            readonly property string action: combined ? qsTr("▶   Stream in one window") : ""
            readonly property var selected: Object.keys(assigned)
                .sort((a,b) => !!makerOf(a) - !!makerOf(b))
            readonly property bool valid: selected.every(id => otherScreens.some(s => s.id === id)
                && (!makerOf(id) || makerOf(id).offered)
                && (combined ? !!home.destination : home.displays.some(d => d.key === assigned[id]) && assigned[id] !== home.destination?.key))
            readonly property var routes: valid ? selected.map(id => {
                const local = combined ? home.destination : home.displays.find(d => d.key === assigned[id])
                const virtual = home.replacement || makerOf(id)
                return home.streamRoute(virtual ? "" : id, local, quality(id,local), virtual?.route)
            }) : []
            readonly property real leftRoom: parent.centerX + parent.gapLeft
            readonly property real rightRoom: width - parent.centerX - parent.centerWidth + parent.gapRight
            readonly property real cardWidth: Math.round(parent.previewWidth * 0.56)
            readonly property bool split: Math.min(leftRoom,rightRoom) >= cardWidth + 40

            function qualityId(id) {
                return home.replacement && !makerOf(id) ? home.replacement.key + "-" + id : id
            }
            function quality(id, local) {
                return home.qualityFor(local,home.computerKey + "-" + qualityId(id))
            }
            function reset() {
                assigned = {}
                combined = !!home.streamOptions.combined || home.displays.length === 1
            }
            function checkScreens() {
                if (home.replacement) return
                // Keep virtual requests through a monitor change. If the host no
                // longer offers them, the user must remove them before streaming.
                const lost = selected.filter(id => !makerOf(id) && !home.peer?.screens?.some(s => s.id === id))
                if (!lost.length) return
                const next = Object.assign({}, assigned)
                for (const id of lost) delete next[id]
                assigned = next
            }
            function assign(id, key) {
                if (id === "add") {
                    let n = 2
                    while (assigned[home.maker.key + "-" + n]) n++
                    id = home.maker.key + "-" + n
                }
                const next = Object.assign({}, assigned)
                if (!combined) {
                    const previous = id ? next[id] : home.destination?.key
                    const occupied = selected.find(s => next[s] === key)
                    if (occupied) {
                        if (previous) next[occupied] = previous
                        else delete next[occupied]
                    }
                    if (id && key === home.destination?.key) home.target = previous
                }
                if (!id) home.target = key
                else if (key) next[id] = key
                else delete next[id]
                assigned = next
            }
            function freeDisplay() {
                if (!home.destination || selected.length >= 7) return undefined
                if (combined) return home.destination
                return home.displays.find(d => d.key !== home.destination?.key && !Object.values(assigned).includes(d.key))
            }

            component TextLine: Text {
                font.family: "Segoe UI Variable"
                font.pixelSize: 14
                font.weight: 600
                textFormat: Text.PlainText
                color: "#c9c5dd"
                elide: Text.ElideRight
                verticalAlignment: Text.AlignVCenter
            }
            component CardButton: T.Button {
                hoverEnabled: true
                HoverHandler { cursorShape: Qt.PointingHandCursor }
                Keys.onReturnPressed: click()
                scale: down ? 0.98 : 1
                Behavior on scale { NumberAnimation { duration: group.home.speed } }
            }

            component ScreenColumn: Flickable {
                id: column
                required property int index
                readonly property var screens: group.split ? group.otherScreens.filter((s,i) => i % 2 === index)
                    : (group.leftRoom > group.rightRoom ? 0 : 1) === index ? group.otherScreens : []
                width: group.cardWidth + 12
                height: Math.min(group.height - 96,contentHeight)
                contentWidth: width
                contentHeight: cards.height + 12
                clip: true
                boundsBehavior: Flickable.StopAtBounds
                C.ScrollBar.vertical: C.ScrollBar {}
                readonly property real offsetX: group.parent.centerX + (index ? group.parent.centerWidth + 14 : -width - 14)
                readonly property real offsetY: Math.max(24, Math.min(group.height - height - 24, group.parent.topY - 6))
                readonly property bool outside: offsetX < 0 || offsetX + width > group.width
                parent: outside ? satellite.contentItem : group
                x: outside ? 0 : offsetX
                y: outside ? 0 : offsetY
                opacity: outside ? group.parent.opacity : 1
                Keys.onEscapePressed: if (Look.activePopup) Look.activePopup.close(); else group.home.panel = ""
                // Keep the same controls when a column crosses the launcher's edge.
                property Window satellite: Window {
                    objectName: "sideWindow-" + column.index
                    transientParent: group.Window.window
                    flags: Qt.Tool | Qt.FramelessWindowHint | Qt.NoDropShadowWindowHint
                    color: "transparent"
                    x: (transientParent?.x || 0) + column.offsetX
                    y: (transientParent?.y || 0) + column.offsetY
                    width: column.width
                    height: column.height
                    visible: column.outside && column.screens.length > 0 && column.opacity > 0 &&
                             group.visible && group.home.launcherVisible && group.home.panel === "choose"
                    PopupGuard {}
                    // Keep Enter on Stream when a tool window first appears.
                    onVisibleChanged: if (visible) Qt.callLater(() => { if (active && visible) transientParent.requestActivate() })
                    onClosing: event => { event.accepted = false; group.home.panel = "" }
                }
                Column {
                    id: cards
                    x: 6; y: 6; spacing: 16
                    Repeater {
                        model: column.screens
                        Item {
                            id: card
                            required property var modelData
                            required property int index
                            readonly property string sourceId: modelData.id
                            readonly property string title: modelData.name
                            readonly property bool add: sourceId === "add"
                            readonly property bool selected: !!group.assigned[sourceId]
                            readonly property var local: group.combined ? group.home.destination : group.home.displays.find(d => d.key === group.assigned[sourceId])
                            readonly property var q: group.quality(sourceId,local)
                            width: group.cardWidth; height: destination.y + destination.height
                            CardButton {
                                id: select
                                objectName: "select-" + card.sourceId
                                width: parent.width; height: width * 9 / 16
                                text: card.title
                                Accessible.name: text
                                Accessible.checkable: !card.add
                                Accessible.checked: card.selected
                                readonly property var free: group.freeDisplay()
                                enabled: card.selected || !!free
                                onClicked: group.assign(card.sourceId,card.selected ? "" : free.key)
                                onVisualFocusChanged: if (visualFocus) group.home.reveal(column, this)
                                background: Item {
                                    Loader {
                                        anchors.fill: parent
                                        readonly property string screenId: card.sourceId
                                        readonly property bool selected: card.selected
                                        sourceComponent: card.add ? null : group.parent.preview
                                        opacity: card.selected || select.hovered ? 1 : select.enabled ? 0.78 : 0.45
                                        Behavior on opacity { NumberAnimation { duration: group.home.speed } }
                                    }
                                    Rectangle {
                                        anchors.fill: parent; anchors.margins: 2; radius: 13
                                        visible: card.add
                                        color: select.hovered || select.visualFocus ? "#f22a2740" : "#f21b1c25"
                                        Behavior on color { ColorAnimation { duration: group.home.speed } }
                                    }
                                    Canvas {
                                        anchors.fill: parent
                                        visible: card.add
                                        opacity: select.enabled ? select.hovered || select.visualFocus ? 1 : 0.75 : 0.4
                                        onVisibleChanged: if (visible) requestPaint()
                                        onPaint: {
                                            const ctx = getContext("2d")
                                            ctx.reset()
                                            ctx.strokeStyle = "#c9baff"
                                            ctx.lineWidth = 2
                                            ctx.setLineDash([2, 4])
                                            ctx.beginPath()
                                            ctx.roundedRect(2, 2, width-4, height-4, 12, 12)
                                            ctx.stroke()
                                        }
                                        TextLine {
                                            anchors.centerIn: parent
                                            text: "+"
                                            color: "#d6caff"
                                            font.pixelSize: 42
                                            font.weight: 400
                                        }
                                        Behavior on opacity { NumberAnimation { duration: group.home.speed } }
                                    }
                                    Rectangle {
                                        visible: !card.add
                                        anchors.fill: parent; color: "transparent"; radius: 13
                                        border.width: card.selected || select.visualFocus ? 3 : 2
                                        border.color: card.selected || select.visualFocus ? "#c89fff" : select.hovered ? "#ae9dcf" : "#514b60"
                                        Behavior on border.color { ColorAnimation { duration: group.home.speed } }
                                    }
                                }
                            }
                            MouseArea {
                                anchors.fill: select
                                enabled: !select.enabled
                                hoverEnabled: true
                                cursorShape: Qt.ArrowCursor
                                C.ToolTip.visible: containsMouse || pressed
                                C.ToolTip.text: !group.home.destination ? qsTr("Choose a monitor first.")
                                    : group.selected.length >= 7 ? qsTr("Select up to eight screens.")
                                    : qsTr("No free monitor. Deselect a screen or turn on Combine multiple screens in Client settings.")
                            }
                            CardButton {
                                id: settings
                                onVisualFocusChanged: if (visualFocus) group.home.reveal(column, this)
                                objectName: "quality-" + card.sourceId
                                visible: card.selected && !!card.local
                                x: 9; y: 9; height: 31; width: Math.min(parent.width - 18,contentItem.implicitWidth+22)
                                text: group.home.qualityLabel(card.q)
                                Accessible.name: qsTr("%1 quality, %2").arg(card.title).arg(text)
                                background: Rectangle {
                                    radius: 9; color: settings.hovered ? "#343049" : "#db111221"
                                    border.color: settings.visualFocus ? "#bbabff" : "#25ffffff"
                                }
                                contentItem: TextLine { text: "☷   " + settings.text; font.pixelSize: 12; horizontalAlignment: Text.AlignHCenter }
                                onClicked: group.parent.edit(group.qualityId(card.sourceId),card.title,card.local)
                            }
                            TextLine {
                                y: destination.y; height: destination.height
                                width: destination.visible ? parent.width - destination.width - 5 : parent.width
                                text: card.title
                                color: card.selected ? "#d8b9ff" : "#c9c5dd"
                                horizontalAlignment: destination.visible ? Text.AlignLeft : Text.AlignHCenter
                            }
                            MonitorPicker {
                                id: destination
                                objectName: "to-" + card.sourceId
                                sourceName: card.title
                                visible: card.selected && !group.combined
                                Accessible.name: qsTr("Stream %1 to").arg(card.title)
                                y: select.height + 5
                                onVisualFocusChanged: if (visualFocus) group.home.reveal(column, this)
                                model: group.home.displayOptions
                                currentValue: card.local?.key || ""
                                onActivated: i => { if (group.home.displays[i]) group.assign(card.sourceId,group.home.displays[i].key) }
                            }
                        }
                    }
                }
            }
            ScreenColumn { index: 0 }
            ScreenColumn { index: 1 }
            C.Button {
                objectName: "resetScreens"
                visible: !group.valid
                text: qsTr("Display disconnected · Reset selection")
                anchors.horizontalCenter: parent.horizontalCenter
                y: Math.max(0,group.parent.topY - 118)
                onClicked: group.reset()
            }
        }
    }
}
