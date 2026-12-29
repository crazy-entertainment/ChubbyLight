pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Controls.Basic as C

C.ComboBox {
    id: picker
    width: Look.settingWidth; height: 39
    hoverEnabled: true
    wheelEnabled: false
    palette.buttonText: "#f6f5fc"
    font.family: "Segoe UI Variable"; font.pixelSize: 14
    leftPadding: 12; rightPadding: 32
    property string searchHint
    readonly property bool searchable: !!searchHint
    // Any option can become the semibold selection. Reserve its check mark and scrollbar too.
    FontMetrics {
        id: measure
        font.family: picker.font.family; font.pixelSize: 14; font.weight: Font.DemiBold
    }
    property real menuWidth: {
        if (searchable) return Math.max(width, 300)
        let longest = 0
        for (let i = 0; i < count; ++i)
            longest = Math.max(longest, measure.advanceWidth(textAt(i)))
        const padding = 2 * menu.padding + 10 + 32 + (count > menu.rows ? 8 : 0)
        return Math.max(width, Math.min(380, Math.ceil(longest) + padding + 4))
    }
    C.ToolTip.visible: hovered && !popup.visible && !!contentItem.truncated
    C.ToolTip.text: displayText
    C.ToolTip.delay: 400
    onVisibleChanged: if (!visible && popup?.visible) popup.close()
    onEnabledChanged: if (!enabled && popup?.visible) popup.close()
    HoverHandler { cursorShape: Qt.PointingHandCursor }
    contentItem: Label {
        text: picker.displayText
        color: picker.palette.buttonText
        font: picker.font
    }
    indicator: Label {
        x: picker.width - 25; height: picker.height
        font.family: "Segoe MDL2 Assets"; font.pixelSize: 12
        text: "\ue70d"; color: picker.popup.visible ? "#cebfff" : "#bcbccf"
        rotation: picker.popup.visible ? 180 : 0
        Behavior on rotation { NumberAnimation { duration: Look.speed } }
    }
    background: Rectangle {
        radius: 9; color: picker.down ? "#302d42" : picker.hovered ? "#303140" : "#242531"
        border.color: picker.visualFocus || picker.popup.visible ? "#bbabff" : picker.hovered ? "#57586a" : "#343541"
    }
    delegate: C.ItemDelegate {
        id: row
        required property int index
        required property var model
        readonly property int sourceIndex: picker.searchable ? model.modelData : index
        readonly property bool selected: picker.currentIndex === sourceIndex
        width: ListView.view.width - (list.count > menu.rows ? 8 : 0); height: menu.rowHeight
        Accessible.role: Accessible.ListItem
        Accessible.selected: selected
        text: picker.searchable ? picker.textAt(sourceIndex) : model[picker.textRole]
        onClicked: if (picker.searchable) menu.choose(sourceIndex)
        onHoveredChanged: if (picker.searchable && hovered) list.currentIndex = index
        hoverEnabled: true
        highlighted: list.currentIndex === index
        leftPadding: 10; rightPadding: 32
        C.ToolTip.visible: contentItem.truncated && (hovered || (highlighted && picker.visualFocus))
        C.ToolTip.delay: 450; C.ToolTip.text: text
        HoverHandler { id: pointer; blocking: false; cursorShape: Qt.PointingHandCursor }
        contentItem: Label {
            text: row.text; font.pixelSize: 14
            font.weight: row.selected ? 600 : 400
            color: row.selected ? "#dacfff" : "#f3f2fa"
        }
        background: Rectangle {
            anchors.fill: parent; anchors.topMargin: 1; anchors.bottomMargin: 1
            radius: 7
            color: row.down ? "#524669" : row.hovered || pointer.hovered ? "#46445d"
                 : row.highlighted && !row.selected ? "#39374f"
                 : row.selected ? "#302b43" : "transparent"
            Label {
                visible: row.selected
                anchors.right: parent.right; anchors.rightMargin: 10; height: parent.height
                text: "\ue73e"; font.family: "Segoe MDL2 Assets"; font.pixelSize: 13; color: "#ccbaff"
                Accessible.ignored: true
            }
        }
    }
    popup: C.Popup {
        id: menu
        readonly property int rowHeight: 36
        property int rows: 0
        readonly property int searchHeight: picker.searchable ? 42 : 0
        // Keep the ComboBox model intact. Filtering must never change the saved index.
        readonly property var matches: {
            if (!visible || !picker.searchable) return []
            const query = search.item?.text.trim().toLocaleLowerCase() || ""
            const hits = []
            for (let i = 0; i < picker.count; ++i)
                if (!query || picker.textAt(i).toLocaleLowerCase().includes(query)) hits.push(i)
            return hits
        }
        function choose(index) {
            if (index === undefined || index < 0 || index >= picker.count) return
            picker.activated(index)
            close()
        }
        // Keep the search box still while typing, even if the list opens above its button.
        readonly property int visibleRows: picker.searchable && y >= 0 ? Math.min(rows, Math.max(1, matches.length)) : rows
        height: visibleRows * rowHeight + topPadding + bottomPadding
        topPadding: padding + searchHeight
        padding: 6; margins: 6
        width: Math.min(picker.menuWidth, picker.Window.width - 2 * margins)
        x: picker.width - width
        modal: true; dim: false
        // Hold the modal grab through mouse-up. A press on the trigger must not
        // reach ComboBox after the overlay has dismissed itself.
        closePolicy: C.Popup.CloseOnEscape | C.Popup.CloseOnReleaseOutside
        // Keep the trigger uncovered, including near a window edge and in a short side window.
        onAboutToShow: {
            const top = picker.mapToItem(null, 0, 0).y
            const below = picker.Window.height - top - picker.height
            const wanted = Math.min(5, picker.count)
            const gap = margins + 4 + topPadding + bottomPadding
            const above = below < wanted * rowHeight + gap && top > below
            const room = (above ? top : below) - gap
            rows = Math.max(1, Math.min(wanted, Math.floor(room / rowHeight)))
            y = above ? -height - 4 : picker.height + 4
            Look.openPopup(menu)
        }
        onClosed: if (Look.activePopup === menu) Look.activePopup = null
        onOpened: {
            if (picker.searchable) {
                search.item.forceActiveFocus()
                list.currentIndex = Math.max(0, picker.currentIndex)
            }
            list.positionViewAtIndex(Math.max(0, picker.currentIndex - Math.floor(rows / 2)), ListView.Beginning)
        }
        Connections {
            target: menu.visible ? picker.Window.window : null
            function onWidthChanged() { menu.close() }
            function onHeightChanged() { menu.close() }
        }
        background: Rectangle {
            radius: 12; color: "#21222e"; border.color: "#555568"
            Loader {
                id: search
                active: picker.searchable && menu.visible
                x: menu.padding; y: x; width: menu.availableWidth; height: 36
                sourceComponent: C.SearchField {
                    id: field
                    objectName: "pickerSearch"
                    popup: null
                    placeholderText: picker.searchHint
                    Accessible.name: placeholderText
                    font: picker.font
                    palette.button: "transparent"; palette.dark: "#c3b5fa"
                    palette.text: "#f6f5fc"; palette.placeholderText: "#adadbf"
                    background: Rectangle { radius: 8; color: "#151620"; border.color: "#a995ed" }
                    Keys.onDownPressed: list.incrementCurrentIndex()
                    Keys.onUpPressed: list.decrementCurrentIndex()
                    Keys.onReturnPressed: menu.choose(menu.matches[list.currentIndex])
                    Keys.onEnterPressed: menu.choose(menu.matches[list.currentIndex])
                    Keys.onEscapePressed: menu.close()
                }
            }
            Label {
                visible: search.active && !list.count
                y: menu.topPadding; width: parent.width; height: menu.rowHeight
                horizontalAlignment: Text.AlignHCenter
                text: qsTr("No results"); color: "#b9bbcc"
            }
        }
        contentItem: ListView {
            id: list
            clip: true
            cacheBuffer: 0
            model: !menu.visible ? null : picker.searchable ? results : picker.delegateModel
            DelegateModel {
                id: results
                model: menu.matches
                delegate: picker.delegate
                onModelChanged: if (menu.opened && picker.searchable) {
                    list.currentIndex = list.count ? 0 : -1
                    list.positionViewAtBeginning()
                }
            }
            currentIndex: picker.searchable ? 0 : picker.highlightedIndex
            highlightMoveDuration: 0
            boundsBehavior: Flickable.StopAtBounds
            snapMode: ListView.SnapToItem
            C.ScrollBar.vertical: C.ScrollBar {
                id: scroll
                width: 8; padding: 2; minimumSize: 0.12
                policy: list.contentHeight > list.height ? C.ScrollBar.AlwaysOn : C.ScrollBar.AlwaysOff
                contentItem: Rectangle { radius: 2; color: scroll.pressed || scroll.hovered ? "#c2b5ef" : "#73728b" }
                background: Item {}
            }
        }
    }
}
