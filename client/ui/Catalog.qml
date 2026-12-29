import QtQuick

// What this version has to offer, from features.json, and what of it is chosen. Setup and Settings share it, so the same rules apply in both.
QtObject {
    id: catalog
    property var entries: []
    property int selection
    // Hosting and watching first, then what goes along with them.
    readonly property var sorted: {
        const engines = entries.reduce((all, f) => all.concat(f.needs || []), [])
        const place = f => engines.includes(f.name) ? 0 : f.needs ? 1 : 2
        return entries.slice().sort((a, b) => place(a) - place(b) || a.bit - b.bit)
    }
    readonly property int recommended: entries.reduce((all, f) => f.recommended ? all | f.bit : all, 0)
    readonly property int everything: entries.reduce((all, f) => all | f.bit, 0)
    function bitOf(name) { return entries.find(f => f.name === name)?.bit || 0 }
    function has(name, mask = selection) { return !!(mask & bitOf(name)) }
    // Some only do something together with one of others.
    function usable(feature, mask = selection) { return !feature.needs || feature.needs.some(name => has(name, mask)) }
    function toggled(feature, mask = selection) {
        const next = mask ^ feature.bit
        return entries.reduce((left, f) => usable(f, next) ? left : left & ~f.bit, next)
    }
    function toggle(feature) { if (usable(feature)) selection = toggled(feature) }
    function about(feature) {
        return usable(feature) ? feature.about : qsTr("%1 It needs %2.").arg(feature.about).arg(feature.needs.join(qsTr(" or ")))
    }
    function names(mask) { return sorted.filter(f => mask & f.bit).map(f => f.name) }
    function size(mask) { return entries.reduce((sum, f) => mask & f.bit ? sum + (f.size || 0) : sum, 0) }
    function sizeText(bytes) { return bytes < 1000000 ? qsTr("less than 1 MB") : qsTr("%1 MB").arg(Math.round(bytes / 1000000)) }
}
