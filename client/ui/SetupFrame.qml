pragma ComponentBehavior: Bound
import QtQuick
import QtQuick.Templates as T

Item {
    id: root
    implicitWidth: 780
    implicitHeight: 490
    property string mode
    property string localName
    property bool busy
    property string errorText
    property bool animationsEnabled: true
    property bool installed
    property bool missingShortcut
    signal folderRequested()
    property bool credentialRejected
    signal install()
    signal closeRequested()

    property int page: 0
    readonly property bool canSubmit: needsCredential && credential.length > 0 && credential.acceptableInput
    readonly property string device: localName || qsTr("this PC")
    property string step
    property var copy
    property string captionText
    property string previousText
    property string progressText
    property bool canGoBack
    property bool nextEnabled: true
    property bool needsCredential
    property bool pin
    property string prompt
    property bool showError: true
    // One more thing to do on this page, between the other two.
    property string extraText
    signal extra()
    readonly property alias credential: credential
    readonly property alias contentWidth: pane.width
    readonly property real messageBottom: message.y + message.height
    default property alias pages: content.data
    signal back()
    signal advance()

    Keys.onEscapePressed: back()
    Keys.onReturnPressed: previous.activeFocus ? back() : advance()
    Keys.onEnterPressed: previous.activeFocus ? back() : advance()
    focus: true
    DragHandler { target: null; onActiveChanged: if (active && root.Window.window) root.Window.window.startSystemMove() }

    component Action: T.Button {
        id: button
        property bool primary: false
        property bool ghost: false
        implicitWidth: contentItem.implicitWidth + 34
        implicitHeight: 41
        hoverEnabled: true
        HoverHandler { cursorShape: Qt.PointingHandCursor }
        enabled: !root.busy
        opacity: enabled ? 1 : 0.65
        scale: down ? 0.97 : 1
        Behavior on scale { NumberAnimation { duration: root.animationsEnabled ? 160 : 0 } }
        background: Rectangle {
            radius: 8
            color: button.primary ? (button.hovered ? "#cbbfff" : "#bbabff")
                 : button.ghost ? (button.hovered ? "#0dffffff" : "transparent")
                 : button.hovered ? "#323445" : "#242531"
            border.color: button.visualFocus ? "#f6f5fc" : button.hovered ? "#69687a"
                        : button.ghost || button.primary ? "transparent" : "#30313d"
            border.width: button.visualFocus ? 2 : 1
            Behavior on color { ColorAnimation { duration: root.animationsEnabled ? 160 : 0 } }
            Behavior on border.color { ColorAnimation { duration: root.animationsEnabled ? 160 : 0 } }
        }
        contentItem: SetupLabel {
            horizontalAlignment: Text.AlignHCenter
            elide: Text.ElideRight
            font.weight: 550
            font.letterSpacing: -0.3
            color: button.primary ? "#1b1236" : "#f6f5fc"
            text: button.text
        }
    }

    Rectangle { anchors.fill: parent; color: "#101116" }
    Rectangle {
        anchors.fill: parent
        color: "#1b1c23"
        radius: 14
    }
    Item {
        id: scene
        x: 1
        y: 1
        width: Math.round((root.width - 2) * 0.28)
        height: root.height - 2
        clip: true
        Image {
            source: "art/night.png"
            width: parent.width * 1.7
            height: parent.height
            fillMode: Image.PreserveAspectCrop
            clip: true
            mipmap: true
        }
        Image { x: 24; y: 28; width: 23; height: 32; source: "art/ChubbyLight.svg"; smooth: false }
        SetupLabel { x: 59; y: 29; height: 30; text: "ChubbyLight"; font.pixelSize: 20; font.bold: true; font.letterSpacing: -0.9 }
    }

    Repeater {
        model: 2
        Item {
            required property int index
            width: 14
            height: 14
            y: index ? root.height - height : 0
            clip: true
            Rectangle {
                width: 56; height: 56
                x: -14; y: parent.index ? -28 : -14
                radius: 28
                color: "transparent"
                border.width: 14
                border.color: "#101116"
            }
        }
    }
    Rectangle { anchors.fill: parent; radius: 14; color: "transparent"; border.color: "#3b3d46" }
    SetupLabel {
        id: caption
        x: scene.width + 33
        y: 33
        height: 18
        width: parent.width - x - 33
        elide: Text.ElideRight
        font.pixelSize: 12
        font.weight: Font.DemiBold
        color: "#b9b1d5"
        text: root.captionText
    }

    Item {
        id: pane
        x: caption.x
        y: caption.text ? 69 : 33
        width: parent.width - x - 33
        height: parent.height - y - 21
        transform: Translate { id: shift }
        ParallelAnimation {
            id: slide
            NumberAnimation { target: shift; property: "x"; from: pane.offset; to: 0; duration: 200; easing.bezierCurve: [0, 0, 0.58, 1, 1, 1] }
            NumberAnimation { target: pane; property: "opacity"; from: 0; to: 1; duration: 200; easing.bezierCurve: [0, 0, 0.58, 1, 1, 1] }
        }
        property int lastPage: 0
        property int offset: 14
        Connections {
            target: root
            function onStepChanged() {
                pane.offset = root.page < pane.lastPage ? -14 : 14
                pane.lastPage = root.page
                if (root.animationsEnabled) slide.restart()
                root.forceActiveFocus()
            }
            function onAnimationsEnabledChanged() {
                if (!root.animationsEnabled) slide.complete()
            }
        }
        SetupLabel {
            width: parent.width
            height: 33
            y: -1
            text: root.copy[0]
            font.pixelSize: 26
            font.bold: true
            font.letterSpacing: -0.9
            elide: Text.ElideRight
        }
        SetupParagraph { id: message; y: 38; width: parent.width; text: root.copy[1]; maximumLineCount: 3; elide: Text.ElideRight }
        SetupField {
            id: credential
            objectName: "joinCredential"
            y: message.y + message.height + 22; width: parent.width
            visible: root.needsCredential
            placeholderText: root.prompt
            placeholderTextColor: "#a3a5b7"
            Accessible.name: placeholderText
            validator: RegularExpressionValidator { regularExpression: root.pin ? /[0-9]{8}/ : /.+/ }
            onConfirmed: root.advance()
            onVisibleChanged: {
                if (!visible) clear()
                else Qt.callLater(() => { if (visible) forceActiveFocus() })
            }
        }
        Item { id: content; anchors.fill: parent }

        Flickable {
            anchors.bottom: actions.top
            anchors.bottomMargin: 10
            width: parent.width
            height: Math.min(68, error.height)
            contentHeight: error.height
            visible: error.text.length > 0 && !root.busy && root.showError && !root.installed
            clip: true
            SetupParagraph {
                id: error
                objectName: "setupError"
                Accessible.role: Accessible.AlertMessage
                Accessible.name: text
                width: pane.width
                text: root.errorText || (root.needsCredential && root.credentialRejected
                      ? (root.pin ? qsTr("Incorrect PIN. Try again.") : qsTr("Incorrect password. Try again.")) : "")
                color: "#ffaaa6"
            }
        }
        Item {
            id: actions
            anchors.bottom: parent.bottom
            width: parent.width
            height: 58
            Rectangle { width: parent.width; height: 1; color: "#30313d" }
            Action {
                objectName: "appFolder"
                y: 17
                visible: root.installed && root.missingShortcut
                text: qsTr("Open app folder")
                onClicked: root.folderRequested()
            }
            Action {
                id: previous
                objectName: "previous"
                y: 17
                visible: !root.installed
                ghost: !root.canGoBack
                text: root.previousText
                onClicked: root.back()
            }
            Action {
                objectName: "extra"
                y: 17
                visible: !!root.extraText && !root.busy
                anchors.right: forward.visible ? forward.left : parent.right
                anchors.rightMargin: forward.visible ? 8 : 0
                text: root.extraText
                onClicked: root.extra()
            }
            Action {
                id: forward
                objectName: "next"
                y: 17
                visible: !!root.copy[2]
                anchors.right: parent.right
                width: Math.min(implicitWidth, parent.width - previous.width - 8)
                primary: true
                enabled: !root.busy && root.nextEnabled && (root.step !== "enroll" && !root.needsCredential || root.canSubmit)
                text: !root.busy ? root.copy[2] : root.progressText
                onClicked: root.advance()
            }
        }
    }
}
