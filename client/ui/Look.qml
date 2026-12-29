pragma Singleton
import QtQuick

// What every part of the window shares about its looks. The window sets "animations" from the settings.
QtObject {
    property bool animations: true
    readonly property int speed: animations ? 160 : 0
    readonly property int settingWidth: 172
    readonly property color background: "#101116"

    // A chooser may span the launcher, its dimmed backdrop and separate monitor windows.
    property QtObject activePopup
    function openPopup(menu) {
        if (activePopup && activePopup !== menu) activePopup.close()
        activePopup = menu
    }
}
