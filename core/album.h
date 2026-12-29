#pragma once
#include <algorithm>
#include <array>
#include <cmath>
#include <span>
#include <vector>

namespace chubby {
// Coordinates in units of album width, in selection order. Each renderer supplies its own gutter.
using Tile = std::array<float, 4>; // left, top, width, height
inline std::vector<Tile> album(std::span<const float> ratios) {
    const auto n = ratios.size();
    if (n < 2 || n > 5) return {};
    std::vector<Tile> tiles(n);
    auto ratio = [&](size_t i) { return std::clamp(ratios[i], 0.2f, 5.f); };
    auto row = [&](size_t first, size_t count, float top) {
        float sum = 0;
        for (size_t i = first; i < first + count; ++i) sum += ratio(i);
        float height = 1.f / std::clamp(sum, count == 1 ? 1.8f : 1.35f, count == 1 ? 4.f : 3.1f);
        float x = 0;
        for (size_t i = first; i < first + count; ++i) {
            const auto width = 0.48f / float(count) + 0.52f * ratio(i) / sum;
            tiles[i] = {x, top, width, height};
            x += width;
        }
        return top + height;
    };
    if (n == 2) {
        if (ratio(0) > 1.65f && ratio(1) > 1.65f) row(1, 1, row(0, 1, 0));
        else row(0, 2, 0);
    } else if (n == 5 && ratio(0) > 2 && ratio(1) < .8f) {
        const float top = row(0, 1, 0), height = 1.f / 1.55f;
        const auto left = std::clamp(ratio(1) * height, .23f, .4f);
        tiles[1] = {0, top, left, height};
        tiles[2] = {left, top, 1 - left, height / 2};
        const auto split = left + (1 - left) * std::clamp(ratio(3) / (ratio(3) + ratio(4)), .33f, .67f);
        tiles[3] = {left, top + height / 2, split - left, height / 2};
        tiles[4] = {split, top + height / 2, 1 - split, height / 2};
    } else {
        const size_t first = n == 3 ? 1 : 2;
        row(first, n - first, row(0, first, 0));
    }
    return tiles;
}
}
