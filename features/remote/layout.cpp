#include "layout.h"
#include <algorithm>
#include <cstring>

namespace remote {
    namespace {
        bool same(const LUID &a, const LUID &b) { return a.LowPart == b.LowPart && a.HighPart == b.HighPart; }

        bool shows(const DISPLAYCONFIG_PATH_INFO &path, const LUID &adapter, UINT id) {
            return path.targetInfo.id == id && same(path.targetInfo.adapterId, adapter);
        }

        const DISPLAYCONFIG_PATH_INFO *find(const Layout &layout, const LUID &adapter, UINT id) {
            const auto path = std::ranges::find_if(layout.paths, [&](const auto &item) { return shows(item, adapter, id); });
            return path == layout.paths.end() ? nullptr : &*path;
        }

        const DISPLAYCONFIG_MODE_INFO *mode(const Layout &layout, UINT index) {
            return index < layout.modes.size() ? &layout.modes[index] : nullptr;
        }

        const DISPLAYCONFIG_SOURCE_MODE *picture(const Layout &layout, const DISPLAYCONFIG_PATH_INFO &path) {
            const auto info = mode(layout, path.sourceInfo.modeInfoIdx);
            return info && info->infoType == DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE ? &info->sourceMode : nullptr;
        }

        // Where the next screen goes: right of all others.
        POINTL edge(const Layout &layout) {
            POINTL point{};
            for (const auto &path : layout.paths)
                if (const auto source = picture(layout, path); source && source->position.x + LONG(source->width) > point.x)
                    point = {source->position.x + LONG(source->width), source->position.y};
            return point;
        }

        // A monitor may keep its place on the desktop although its signal changed, for example to fewer pictures per second.
        bool unchanged(const Layout &before, const DISPLAYCONFIG_PATH_INFO &path, const Layout &now) {
            const auto current = find(now, path.targetInfo.adapterId, path.targetInfo.id);
            if (!current || current->targetInfo.rotation != path.targetInfo.rotation || current->targetInfo.scaling != path.targetInfo.scaling) return false;
            const auto a = picture(before, path), b = picture(now, *current);
            const auto c = mode(before, path.targetInfo.modeInfoIdx), d = mode(now, current->targetInfo.modeInfoIdx);
            return a && b && c && d && !std::memcmp(a, b, sizeof(*a)) && !std::memcmp(&c->targetMode, &d->targetMode, sizeof(c->targetMode));
        }

        bool apply(const Layout &layout, UINT32 options) {
            return SetDisplayConfig(UINT32(layout.paths.size()), const_cast<DISPLAYCONFIG_PATH_INFO *>(layout.paths.data()), UINT32(layout.modes.size()),
                                    const_cast<DISPLAYCONFIG_MODE_INFO *>(layout.modes.data()), SDC_APPLY | SDC_USE_SUPPLIED_DISPLAY_CONFIG | options) == ERROR_SUCCESS;
        }
    }

    Layout query(UINT32 which) {
        UINT32 paths = 0, modes = 0;
        // The number can grow between the two questions.
        for (int attempt = 0; attempt < 3 && GetDisplayConfigBufferSizes(which, &paths, &modes) == ERROR_SUCCESS; ++attempt) {
            Layout layout{std::vector<DISPLAYCONFIG_PATH_INFO>(paths), std::vector<DISPLAYCONFIG_MODE_INFO>(modes)};
            const auto result = QueryDisplayConfig(which, &paths, layout.paths.data(), &modes, layout.modes.data(), nullptr);
            if (result == ERROR_INSUFFICIENT_BUFFER) continue;
            if (result != ERROR_SUCCESS) break;
            layout.paths.resize(paths);
            layout.modes.resize(modes);
            return layout;
        }
        return {};
    }

    bool putBack() { return SetDisplayConfig(0, nullptr, 0, nullptr, SDC_APPLY | SDC_USE_DATABASE_CURRENT) == ERROR_SUCCESS; }

    bool arranged(const Layout &now, const Layout &others, const std::vector<Display> &displays) {
        if (now.paths.size() != others.paths.size() + displays.size() ||
            !std::ranges::all_of(others.paths, [&](const auto &path) { return unchanged(others, path, now); })) return false;
        auto next = edge(others);
        for (const auto &display : displays) {
            const auto path = find(now, display.adapter, display.id);
            const auto source = path && display.source == int(path->sourceInfo.id) ? picture(now, *path) : nullptr;
            if (!source || source->position.x != next.x || source->position.y != next.y) return false;
            next.x += LONG(source->width);
        }
        return true;
    }

    bool arrange(const Layout &others, std::vector<Display> &displays) {
        auto possible = query(QDC_ALL_PATHS).paths;
        std::ranges::stable_partition(possible, [](const auto &path) { return path.flags & DISPLAYCONFIG_PATH_ACTIVE; });
        auto wanted = others;
        auto chosen = displays;
        auto next = edge(others);
        for (auto &display : chosen) {
            const auto path = std::ranges::find_if(possible, [&](const auto &item) {
                return shows(item, display.adapter, display.id) && item.targetInfo.targetAvailable &&
                       (display.source < 0 || display.source == int(item.sourceInfo.id)) &&
                       std::ranges::none_of(wanted.paths, [&](const auto &used) {
                           return used.sourceInfo.id == item.sourceInfo.id && same(used.sourceInfo.adapterId, item.sourceInfo.adapterId);
                       });
            });
            if (path == possible.end()) return false;
            display.source = int(path->sourceInfo.id);
            path->flags = DISPLAYCONFIG_PATH_ACTIVE;
            path->sourceInfo.modeInfoIdx = UINT32(wanted.modes.size());
            path->targetInfo.modeInfoIdx = DISPLAYCONFIG_PATH_MODE_IDX_INVALID;
            path->targetInfo.refreshRate = {display.mode.fps, 1};
            DISPLAYCONFIG_MODE_INFO mode{DISPLAYCONFIG_MODE_INFO_TYPE_SOURCE, path->sourceInfo.id, path->sourceInfo.adapterId};
            mode.sourceMode = {display.mode.width, display.mode.height, DISPLAYCONFIG_PIXELFORMAT_32BPP, next};
            next.x += LONG(display.mode.width);
            wanted.modes.push_back(mode);
            wanted.paths.push_back(*path);
        }
        // With changes allowed, Windows can switch a real 1080p240 monitor to 4K60 while it adds ours.
        if (!apply(wanted, others.paths.empty() ? SDC_ALLOW_CHANGES : 0) || !arranged(query(), others, chosen)) return false;
        displays = chosen;
        return true;
    }
}
