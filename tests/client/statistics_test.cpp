// Decides when the numbers over a stream appear, and paints what they look like into pictures for the eye.
#include "Statistics.h"
#include <QDir>
#include <QGuiApplication>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <vector>

using chubby::Statistics;
#define CHECK(x) do { if (!(x)) { std::fprintf(stderr, "Failed, line %d: %s\n", __LINE__, #x); std::exit(1); } } while (0)

static Statistics::Second good() { return {{23, 60, 0, 4, 1, 5.2, 1.4, 9.1, 18.4}, 60}; }
static Statistics::Second lossy() { auto s = good(); s.values[Statistics::Lost] = 4.2; s.values[Statistics::Network] = 38; return s; }

static bool colored(const QImage &image, QRgb wanted)
{
    for (int y = 0; y < image.height(); ++y) for (int x = 0; x < image.width(); ++x)
        if ((image.pixel(x, y) & 0xffffff) == (wanted & 0xffffff) && qAlpha(image.pixel(x, y)) > 200) return true;
    return false;
}

int main(int argc, char **argv)
{
    QGuiApplication app(argc, argv);
    const QDir out(argc > 1 ? QString::fromLocal8Bit(argv[1]) : QStringLiteral("."));
    constexpr QRgb red = 0xff6b6b;
    {
        // The usual case: nothing until something goes wrong, not for a single bad second, and for a while after it.
        Statistics s;
        bool shown = false;
        for (int i = 0; i < 10; ++i) CHECK(!(shown = s.add(good(), shown)));
        CHECK(!(shown = s.add(lossy(), shown)) && !(shown = s.add(good(), shown)));
        CHECK(!(shown = s.add(lossy(), shown)) && (shown = s.add(lossy(), shown)));
        const auto image = s.picture(1, "1920 × 1080, HEVC");
        CHECK(colored(image, red) && image.format() == QImage::Format_ARGB32);
        image.save(out.filePath("problem.png"));
        // What was wrong stays readable for a moment. The good value after it would only puzzle.
        for (int i = 0; i < 4; ++i) CHECK((shown = s.add(good(), shown)) && s.picture(1, "") == image);
        CHECK(!(shown = s.add(good(), shown)));
        std::puts("PASS appears when something stays wrong, shows only that, and goes again");
        // By hand: what was chosen, and it stays.
        shown = true;
        for (int i = 0; i < 8; ++i) CHECK((shown = s.add(good(), shown)));
        const auto chosen = s.picture(1, "1920 × 1080, HEVC");
        CHECK(!colored(chosen, red) && chosen.height() > image.height());
        chosen.save(out.filePath("by-hand.png"));
        shown = false;
        for (int i = 0; i < 8; ++i) CHECK(!(shown = s.add(lossy(), shown)));
        std::puts("PASS whoever switches it by hand keeps that, on and off");
    }
    {
        // The configured delay is consecutive and independent for each metric.
        for (int delay : {1, 2, 3, 5, 10}) {
            Statistics::Style style;
            style.delay = delay;
            Statistics s(Statistics::Show::problems, 15, 60, style);
            auto atLimit = good(), over = good(), jitter = good();
            atLimit.values[Statistics::Network] = style.network;
            over.values[Statistics::Network] = style.network + 1;
            jitter.values[Statistics::Unsteady] = style.jitter + 1;
            for (int i = 0; i < 3; ++i) CHECK(!s.add(over, false));
            for (int i = 1; i < delay; ++i) CHECK(!s.add(over, false));
            CHECK(!s.add(atLimit, false));
            if (delay > 1) CHECK(!s.add(jitter, false));
            for (int i = 1; i < delay; ++i) CHECK(!s.add(over, false));
            CHECK(s.add(over, false));
            CHECK(colored(s.picture(1, ""), red));
            for (int i = 0; i < 4; ++i) CHECK(s.add(good(), true));
            CHECK(!s.add(good(), true));
        }
        std::puts("PASS configurable warning delay, threshold equality, recovery and independent counters");
    }
    {
        // The first seconds of a stream say nothing.
        Statistics s;
        bool shown = false;
        for (int i = 0; i < 4; ++i) CHECK(!(shown = s.add(lossy(), shown)));
        CHECK(s.add(lossy(), shown));
        Statistics never(Statistics::Show::never);
        for (int i = 0; i < 12; ++i) CHECK(!never.add(lossy(), false));
        Statistics nothing(Statistics::Show::always, Statistics::graphs);
        CHECK(!nothing.add(good(), false));
        // A still picture is sent less often. That is no fault.
        Statistics still;
        auto calm = good();
        calm.sent = calm.values[Statistics::Pictures] = 12;
        for (int i = 0; i < 12; ++i) CHECK(!still.add(calm, false));
        calm.values[Statistics::Pictures] = 7;
        still.add(calm, false);
        CHECK(still.add(calm, false));
        // More pictures than the screen can show, and what is normal when they follow each other fast.
        Statistics fast(Statistics::Show::problems, 15, 240);
        Statistics::Second quick{{30, 60, 0, 3, 1, 6, 5, 12, 80}, 240, 60};
        for (int i = 0; i < 12; ++i) CHECK(!fast.add(quick, false));
        quick.screen = 240;
        quick.values[Statistics::Pictures] = 238;
        quick.values[Statistics::Waiting] = 4;
        for (int i = 0; i < 12; ++i) CHECK(!fast.add(quick, false));
        quick.values[Statistics::Pictures] = 150;
        fast.add(quick, false);
        CHECK(fast.add(quick, false));
        // What isn't known is never wrong.
        Statistics::Style limits;
        limits.network = 50;
        limits.loss = 5;
        limits.jitter = 2;
        Statistics custom(Statistics::Show::problems, 15, 60, limits);
        for (int i = 0; i < 10; ++i) CHECK(!custom.add(lossy(), false));
        auto jitter = good();
        jitter.values[Statistics::Unsteady] = 3;
        CHECK(!custom.add(jitter, false) && custom.add(jitter, false));
        Statistics unknown;
        Statistics::Second none{{-1, -1, -1, -1, -1, -1, -1, -1, -1}, 0};
        for (int i = 0; i < 12; ++i) CHECK(!unknown.add(none, false));
        CHECK(!unknown.picture(1, "").isNull());
        std::puts("PASS starting, switched off, nothing chosen, a still picture and unknown values");
    }
    {
        // What a render on the other PC does: the average stays fine, but some pictures take far too long.
        Statistics s;
        auto render = good();
        render.values[Statistics::Host] = 11.5;
        render.slowest = 9;
        for (int i = 0; i < 12; ++i) CHECK(!s.add(render, false));
        render.slowest = 39.6;
        CHECK(!s.add(render, false) && s.add(render, false));
        s.picture(1, "").save(out.filePath("stutter.png"));
        // Who encodes is one more line, whatever else is shown. A change alone brings nothing up.
        const int without = s.picture(1, "").height();
        s.encodedBy("CPU");
        CHECK(s.picture(1, "").height() > without);
        s.picture(1, "").save(out.filePath("encoder.png"));
        Statistics who;
        who.encodedBy("GPU");
        for (int i = 0; i < 10; ++i) CHECK(!who.add(good(), false));
        who.encodedBy("CPU");
        CHECK(!who.add(good(), false));
        std::puts("PASS stutter behind a fine average, and who encodes");
    }
    {
        Statistics s(Statistics::Show::always, (1u << (Statistics::Count + 1)) - 1);
        bool shown = false;
        for (int i = 0; i < 75; ++i) {
            auto now = good();
            for (auto &value : now.values) value *= 1 + 0.12 * std::sin(i * 0.7);
            now.values[Statistics::Lost] = i > 50 && i < 58 ? 3.5 : 0.1;
            now.values[Statistics::Network] = i > 68 ? 44 : 4 + i % 3;
            CHECK((shown = s.add(now, shown)));
        }
        const auto all = s.picture(1, "1920 × 1080, HEVC 10-bit HDR"), large = s.picture(1.75, "1920 × 1080, HEVC 10-bit HDR");
        CHECK(all.width() < 700 && all.height() < 300 && large.width() > 1.5 * all.width());
        all.save(out.filePath("everything.png"));
        large.save(out.filePath("everything-large.png"));
        std::puts("PASS everything with graphs");
    }
    {
        // The colors are the chosen ones, and the background covers as much as it should.
        using Show = Statistics::Show;
        const Statistics::Style plain{"Consolas", 11, 0xffffff, 0xffab5c, 0}, solid{"Bahnschrift", 16, 0x8ef0b0, 0xff9ae0, 100};
        const auto none = Statistics::example(19, Show::always, 15, plain, 1), full = Statistics::example(19, Show::always, 15, solid, 1);
        CHECK(colored(none, 0xffab5c) && qAlpha(none.pixel(none.width() / 2, none.height() - 2)) == 0);
        CHECK(colored(full, 0xff9ae0) && colored(full, 0x8ef0b0) && full.height() > none.height());
        CHECK(qAlpha(full.pixel(full.width() / 2, full.height() - 2)) == 255);
        CHECK(!Statistics::example(5, Show::always, 0, {"No such font", 0, 0, 0, 100}, 0).isNull());
        none.save(out.filePath("bare.png"));
        full.save(out.filePath("solid.png"));
        // The example comes with one line, goes, comes with several, goes, and comes once more as with the shortcut.
        const auto heights = [](Show when) {
            std::vector<int> seen;
            for (int second = 0; second < 48; ++second)
                if (const int now = Statistics::example(second, when, 15, {}, 1).height(); seen.empty() || seen.back() != now) seen.push_back(now);
            return seen;
        };
        const auto wrong = heights(Show::problems), always = heights(Show::always), never = heights(Show::never);
        CHECK(wrong.size() == 13 && wrong[0] == 1 && wrong[1] > 1 && wrong[2] == 1 && wrong[3] > wrong[1] && wrong[4] == 1 && wrong[5] > wrong[3] && wrong[6] == 1);
        CHECK(std::ranges::min(always) > 1 && never.size() == 5);
        std::puts("PASS font, size, colors and background, and the example that comes and goes");
    }
}
