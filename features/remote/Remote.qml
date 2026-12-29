import QtQuick

// The launcher's part of the feature "Remote": what it offers and what it says. The launcher draws it.
QtObject {
    property var home
    readonly property string name: "Remote"

    // Whether the selected PC could make virtual displays right now. Whoever joins others sees what they see.
    readonly property bool offered: !!home && !home.peer?.sharing && !home.peer?.screensChanging
                                    && (home.peer?.screenMaker == null || home.peer.screenMaker === name)
    // Keep a lost selection invalid until the user explicitly returns to the physical screens.
    // Virtual displays in place of all monitors.
    property bool chosen: false
    function reset() { chosen = offered && !!home.presets.defaults?.["option-" + name] }
    readonly property string optionTitle: qsTr("Replace physical screens with a virtual display")
    readonly property string optionDetail: qsTr("The remote screens stay off until the last viewer leaves.")
    readonly property string key: "virtual"
    readonly property var route: ({feature:name})
    // A fallback must not turn off a real monitor when it comes back.
    readonly property bool automatic: offered && home.needsDisplay
    readonly property var replacement: chosen || automatic ? {name: home.several ? title(1) : qsTr("Virtual display"), key, route, valid: offered} : null
    // One more next to the screens that are already chosen.
    readonly property string addTitle: qsTr("Add virtual display")
    function title(number) { return qsTr("Virtual display %1").arg(number) }

    readonly property string option: chosen && !offered ? qsTr("Virtual display unavailable · uncheck to choose a screen")
        : home?.several ? qsTr("Replace physical screens with virtual ones")
                        : optionTitle

    // What the person at this PC agrees to. "Beside" means that the real screens stay on.
    function ask(request, step, computer) {
        if (step === "tray") return (request.beside ? qsTr("%1 wants to control this desktop and add virtual displays.")
                                                   : qsTr("%1 wants to use a virtual display and turn off your screens.")).arg(computer)
        if (step === "allow") return request.beside ? qsTr("Allow control and add virtual displays? Your screens will stay on.")
                                                    : qsTr("Allow remote control? Your screens will turn off until the last viewer leaves.")
        if (step === "showPin") return (request.beside ? qsTr("Enter this PIN on %1 to allow control and add virtual displays. Your screens will stay on.")
                                                       : qsTr("Enter this PIN on %1 to allow control. Your screens will turn off.")).arg(computer)
        return ""
    }
    // Shown while the other PC makes the screens.
    function doing(computer) { return qsTr("Creating a virtual display on %1…").arg(computer) }
    function failure(reason) {
        return reason === "driver" ? qsTr("The other PC has no virtual display driver. Install SudoVDA there.")
            : qsTr("Couldn’t start a virtual display on the other PC. Try again in a moment.")
    }
}
