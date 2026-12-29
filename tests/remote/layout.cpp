#include "layout.h"
#include <cstdio>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "Display check failed at %d: %s\n", __LINE__, #condition); return 1; } } while (0)

// Made-up screens only. Never change a layout in the automated tests.
static void add(remote::Layout &layout, UINT target, UINT source, UINT width, UINT height, LONG x, LONG y) {
    DISPLAYCONFIG_PATH_INFO path{};
    path.flags = DISPLAYCONFIG_PATH_ACTIVE;
    path.targetInfo.id = target;
    path.targetInfo.modeInfoIdx = UINT(layout.modes.size());
    DISPLAYCONFIG_MODE_INFO signal{DISPLAYCONFIG_MODE_INFO_TYPE_TARGET, target, {}};
    signal.targetMode.targetVideoSignalInfo.vSyncFreq = {60, 1};
    layout.modes.push_back(signal);
    path.sourceInfo.id = source;
    path.sourceInfo.modeInfoIdx = UINT(layout.modes.size());
    DISPLAYCONFIG_MODE_INFO picture{DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE, source, {}};
    picture.sourceMode = {width, height, DISPLAYCONFIG_PIXELFORMAT_32BPP, {x, y}};
    layout.modes.push_back(picture);
    layout.paths.push_back(path);
}

int main() {
    using remote::arranged;
    CHECK((remote::Mode{1920, 1080, 60}.valid()) && !(remote::Mode{1921, 1080, 60}.valid()) && !(remote::Mode{1920, 1080, 9}.valid()));

    std::vector<remote::Display> ours{{{1920, 1080, 60}, {}, 10, 0}, {{1280, 720, 120}, {}, 11, 1}};
    remote::Layout now;
    add(now, 10, 0, 1920, 1080, 0, 0);
    add(now, 11, 1, 1280, 720, 1920, 0);
    CHECK(arranged(now, {}, ours) && !arranged(now, {}, {ours[0]}) && !arranged(now, {}, {ours[1], ours[0]}));
    auto other = ours;
    other[1].source = 2;
    CHECK(!arranged(now, {}, other));
    other[1].source = -1;
    CHECK(!arranged(now, {}, other));
    auto moved = now;
    moved.modes[3].sourceMode.position.x = 1900;
    CHECK(!arranged(moved, {}, ours));
    // Windows may give a display another size. The next one then follows without a gap.
    moved = now;
    moved.modes[1].sourceMode.width = 1600;
    CHECK(!arranged(moved, {}, ours));
    moved.modes[3].sourceMode.position.x = 1600;
    CHECK(arranged(moved, {}, ours));

    // Next to the real screens, which must stay exactly as they were.
    remote::Layout real;
    add(real, 1, 0, 2560, 1440, 0, 0);
    add(real, 2, 1, 1920, 1080, 2560, 300);
    now = real;
    add(now, 10, 5, 1920, 1080, 4480, 300);
    ours = {{{1920, 1080, 60}, {}, 10, 5}};
    CHECK(arranged(now, real, ours) && !arranged(now, {}, ours) && !arranged(real, real, ours) && arranged(real, real, {}));
    moved = now;
    moved.modes[0].targetMode.targetVideoSignalInfo.vSyncFreq = {240, 1};
    CHECK(!arranged(moved, real, ours));
    moved = now;
    moved.modes[1].sourceMode.position.y = 10;
    CHECK(!arranged(moved, real, ours));
    moved = now;
    moved.paths[1].targetInfo.rotation = DISPLAYCONFIG_ROTATION_ROTATE90;
    CHECK(!arranged(moved, real, ours));
    moved = now;
    moved.paths[1].sourceInfo.modeInfoIdx = 99;
    CHECK(!arranged(moved, real, ours));

    const auto present = remote::query();
    CHECK(!present.paths.empty() && arranged(present, present, {}));
    printf("PASS made-up layouts and the %zu screens of this PC, without changing anything\n", present.paths.size());
}
