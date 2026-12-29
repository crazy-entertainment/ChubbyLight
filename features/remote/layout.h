#pragma once
#include <windows.h>
#include <vector>

namespace remote {
    struct Mode {
        UINT width, height, fps;

        bool valid() const {
            return width >= 640 && width <= 8192 && !(width % 2) &&
                   height >= 360 && height <= 8192 && !(height % 2) && fps >= 10 && fps <= 480;
        }
    };

    // A display we added. A graphics card shows it as one of its pictures, and that is where the stream takes it from. So it
    // has to stay the same one. -1 means that none is chosen yet.
    struct Display {
        Mode mode;
        LUID adapter{};
        UINT id{};
        int source = -1;
    };

    // The screens as Windows arranges them.
    struct Layout {
        std::vector<DISPLAYCONFIG_PATH_INFO> paths;
        std::vector<DISPLAYCONFIG_MODE_INFO> modes;
    };

    Layout query(UINT32 which = QDC_ONLY_ACTIVE_PATHS);
    // Windows remembers the user's arrangement for each set of connected monitors, and returns to it by itself as soon as our
    // displays are gone. This asks for it once more.
    bool putBack();

    // Whether exactly these screens are on: the others unchanged and our displays to their right, from left to right.
    bool arranged(const Layout &now, const Layout &others, const std::vector<Display> &displays);
    // Without others, ours are the only screens. Windows is told not to remember any of it.
    bool arrange(const Layout &others, std::vector<Display> &displays);
}
