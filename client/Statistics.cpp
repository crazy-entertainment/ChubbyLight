#include "Statistics.h"
#include <QCoreApplication>
#include <QPainter>
#include <QPainterPath>
#include <algorithm>
#include <cmath>

namespace chubby {
namespace {
constexpr int minute = 60;

struct Look { const char *name, *unit; int digits; };
constexpr Look looks[Statistics::Count] = {
    {QT_TRANSLATE_NOOP("Statistics", "Total latency"), " ms", 0},
    {QT_TRANSLATE_NOOP("Statistics", "FPS"), "", 0},
    {QT_TRANSLATE_NOOP("Statistics", "Frame loss"), " %", 1},
    {QT_TRANSLATE_NOOP("Statistics", "Network latency"), " ms", 0},
    {QT_TRANSLATE_NOOP("Statistics", "Network jitter"), " ms", 0},
    {QT_TRANSLATE_NOOP("Statistics", "Host latency"), " ms", 1},
    {QT_TRANSLATE_NOOP("Statistics", "Decode latency"), " ms", 1},
    {QT_TRANSLATE_NOOP("Statistics", "Render latency"), " ms", 1},
    {QT_TRANSLATE_NOOP("Statistics", "Bitrate"), " Mbps", 1},
};

QString number(int value, double what, int digits)
{
    return what < 0 ? QStringLiteral("–") : QString::number(what, 'f', digits) + looks[value].unit;
}
}

double Statistics::normal(int value, const Second &when) const
{
    const int most = when.screen ? when.screen : fps;
    const double picture = 1000.0 / std::max(std::min(fps, most), 1);  // How long one picture stays, in milliseconds.
    switch (value) {
    case Delay: return std::round(30 + 1.5 * picture);
    case Pictures: return when.sent > 0 ? std::min(when.sent, double(when.screen ? when.screen : when.sent)) : -1;
    case Lost: return style.loss;
    case Network: return style.network;
    case Unsteady: return style.jitter;
    case Host: case Decoding: return std::max(10.0, std::round(picture));
    case Waiting: return std::round(2 * picture);
    default: return -1;
    }
}

// For a single picture on the host.
double Statistics::slowest() const { return std::max(20.0, std::round(1500.0 / std::max(fps, 1))); }

bool Statistics::add(const Second &now, bool shown)
{
    manual |= shown != expected;
    history.push_back(now);
    if (history.size() > minute) history.pop_front();
    if (warmup) --warmup;
    else for (int value = 0; value < Count; ++value) {
        const double limit = normal(value, now), what = now.values[value];
        const bool out = limit >= 0 && what >= 0 && (value == Pictures ? what < std::floor(limit * 0.9) : what > limit || (value == Host && now.slowest > slowest()));
        over[value] = out ? std::min(over[value] + 1, style.delay) : 0;
        if (over[value] >= style.delay) {
            bad[value] = stay;
            worst[value] = now;
        } else if (bad[value]) --bad[value];
    }
    if (manual) return expected = shown;
    bool any = show == Show::always && chosen & (graphs - 1);
    for (int value = 0; value < Count; ++value) any |= show == Show::problems && lately(value);
    return expected = any;
}

QImage Statistics::picture(double scale, const QString &about) const
{
    // Switched on by hand, or always there: what was chosen. Otherwise what is wrong.
    const bool all = manual || !expected || show == Show::always;
    std::vector<int> rows;
    for (int value = 0; value < Count; ++value) if (lately(value) || (all && chosen >> value & 1)) rows.push_back(value);
    const Second now = history.empty() ? Second{{-1, -1, -1, -1, -1, -1, -1, -1, -1}} : history.back();
    const auto text = [](const char *source) { return QCoreApplication::translate("Statistics", source); };
    // Who only sees what is wrong keeps reading that until it disappears, not the good value that came after it.
    const auto when = [&](int value) -> const Second & { return all ? now : worst[value]; };
    const auto usual = [&](int value) {
        const double limit = normal(value, when(value));
        // The average can be fine while single pictures are far too slow.
        if (value == Host && when(value).values[value] <= limit && when(value).slowest > slowest()) return text("max < %1").arg(number(value, slowest(), 0));
        return limit < 0 ? QString() : QStringLiteral("%1 %2").arg(value == Pictures ? "/" : "≤", number(value, limit, 0));
    };
    const auto current = [&](int value) {
        const auto &second = when(value);
        return number(value, second.values[value], looks[value].digits) + (value == Host && second.slowest >= 0 ? text(" (max %1)").arg(std::lround(second.slowest)) : QString());
    };
    const bool told = !encoder.isEmpty();

    QFont font(style.font);
    font.setPixelSize(std::max(8, int(std::lround(style.size * scale))));
    QFont strong = font;
    strong.setWeight(QFont::DemiBold);
    const QFontMetrics plain(font), bold(strong);
    const double unit = font.pixelSize() / 12.0;
    const auto px = [&](double size) { return int(std::lround(size * unit)); };
    const int gap = px(12), high = plain.height() + px(3), margin = px(9);
    const int graph = all && chosen & graphs ? px(152) : 0;
    const int rowHeight = graph ? std::max(high, px(26)) : high;
    // Wide enough for most numbers, or everything beside them would move with every digit.
    int names = 0, values = bold.horizontalAdvance("100.0 %"), normals = 0;
    for (const int value : rows) {
        names = std::max(names, plain.horizontalAdvance(text(looks[value].name)));
        values = std::max(values, bold.horizontalAdvance(current(value)));
        normals = std::max(normals, plain.horizontalAdvance(usual(value)));
    }
    if (told) names = std::max(names, plain.horizontalAdvance(text("Encoder")));
    const QString extra = all ? about : QString();
    const int width = std::max(names + gap + values + (normals ? gap + normals : 0) + (graph ? gap + graph : 0), plain.horizontalAdvance(extra));
    const int lines = std::max(int(rows.size()) + told + !extra.isEmpty(), 1);

    // A little away from the corner of the picture.
    const int away = px(8);
    QImage image(away + 2 * margin + width, away + 2 * px(6) + lines * high + int(rows.size()) * (rowHeight - high), QImage::Format_ARGB32_Premultiplied);
    image.fill(Qt::transparent);
    QPainter painter(&image);
    painter.setRenderHint(QPainter::Antialiasing);
    painter.setPen(Qt::NoPen);
    painter.setBrush(QColor(16, 17, 22, style.background * 255 / 100));
    painter.drawRoundedRect(QRectF(away, away, image.width() - away, image.height() - away), 7 * unit, 7 * unit);
    const int left = away + margin;
    int top = away + px(6);
    const auto shade = [](QRgb color, double strength) { QColor c = QColor::fromRgb(color); c.setAlphaF(float(strength)); return c; };
    const bool bare = style.background < 50;
    const double quiet = bare ? 0.85 : 0.55;
    const auto write = [&](const QFont &with, const QColor &color, int x, int wide, Qt::Alignment side, const QString &what) {
        painter.setFont(with);
        const QRect area(x, top, wide, high);
        if (bare) {
            painter.setPen(QColor(0, 0, 0, 200));
            for (const int right : {-1, 1}) for (const int down : {-1, 1}) painter.drawText(area.translated(right, down), side | Qt::AlignVCenter, what);
        }
        painter.setPen(color);
        painter.drawText(area, side | Qt::AlignVCenter, what);
    };
    for (const int value : rows) {
        const bool off = !all || wrong(value);
        write(font, shade(style.text, off || bare ? 1 : 0.75), left, names, Qt::AlignLeft, text(looks[value].name));
        write(strong, shade(off ? style.alarm : style.text, 1), left + names + gap, values, Qt::AlignRight, current(value));
        write(font, shade(style.text, quiet), left + names + gap + values + gap, normals, Qt::AlignLeft, usual(value));
        if (graph) {
            // The last minute, up to a little above what is normal or was the worst.
            const QRectF area(left + width - graph, top, graph, rowHeight - px(5));
            painter.fillRect(area, shade(style.text, 0.06));
            painter.setPen(QPen(shade(style.text, 0.18), 1));
            for (int i = 1; i < 4; ++i) {
                const auto x = area.left() + area.width() * i / 4;
                painter.drawLine(QPointF(x, area.top()), QPointF(x, area.bottom()));
            }
            const double limit = normal(value, now);
            double most = std::max(limit, 1.0);
            for (const auto &second : history) most = std::max(most, second.values[value]);
            const auto at = [&](double what) { return area.bottom() - area.height() * std::max(what, 0.0) / (most * 1.1); };
            if (limit >= 0) {
                painter.setPen(QPen(shade(style.text, 0.3), std::max(1.0, unit), Qt::DotLine));
                painter.drawLine(QPointF(area.left(), at(limit)), QPointF(area.right(), at(limit)));
            }
            QPainterPath line;
            for (size_t i = 0; i < history.size(); ++i) {
                const QPointF point(area.right() - (history.size() - 1 - i) * area.width() / (minute - 1), at(history[i].values[value]));
                i ? line.lineTo(point) : line.moveTo(point);
            }
            const auto ink = off ? style.alarm : style.text;
            painter.setPen(QPen(shade(ink, 0.95), 1.4 * unit));
            painter.drawPath(line);
            if (!history.empty()) {
                const auto end = line.currentPosition();
                painter.setBrush(shade(ink, 1));
                painter.drawEllipse(end, 1.6 * unit, 1.6 * unit);
                painter.setBrush(Qt::NoBrush);
                line.lineTo(area.bottomRight());
                line.lineTo(QPointF(line.elementAt(0).x, area.bottom()));
                painter.fillPath(line, shade(ink, 0.15));
            }
        }
        top += rowHeight;
    }
    if (told) {
        write(font, shade(style.text, bare ? 1 : 0.75), left, names, Qt::AlignLeft, text("Encoder"));
        write(strong, shade(style.text, 1), left + names + gap, values, Qt::AlignRight, encoder);
        top += high;
    }
    if (!extra.isEmpty()) write(font, shade(style.text, quiet), left, width, Qt::AlignLeft, extra);
    if (graph && !extra.isEmpty() && plain.horizontalAdvance(extra) + graph < width)
        write(font, shade(style.text, quiet), left + width - graph, graph, Qt::AlignRight, text("Last 60 s · 15 s per division"));
    painter.end();
    // Moonlight blends it over the video itself and expects plain colors.
    return image.convertToFormat(QImage::Format_ARGB32);
}

QImage Statistics::example(int second, Show when, unsigned which, const Style &how, double scale)
{
    // Over and over: one value is wrong, then several are, then someone presses the shortcut. In between everything is fine.
    constexpr int round = 24;
    Statistics some(when, which, 60, how);
    some.encodedBy("GPU");
    bool shown = false;
    for (int step = -minute; step <= second % round; ++step) {
        const double wave = std::sin((second - second % round + step) * 0.7);
        const bool one = step == 1 || step == 2, several = step == 9 || step == 10, pressed = step > 19 - how.delay && step <= 19;
        if (when != Show::always && (step == 17 || step == 22)) shown = !shown;
        shown = some.add({{19 + 2 * wave, several ? 41 + 3 * wave : 60, one ? 3.4 + wave : 0, several || pressed ? 38 + 6 * wave : 3 + wave,
                           several ? 16 + 3 * wave : 1 + wave / 2, 5 + wave, 1.4 + wave / 5, 9 + wave, 18 + 4 * wave}, 60, 60, several ? 38 + 3 * wave : 7 + wave}, shown);
    }
    if (shown) return some.picture(scale, "1920 × 1080, HEVC");
    QImage nothing(1, 1, QImage::Format_ARGB32);
    nothing.fill(Qt::transparent);
    return nothing;
}
}
