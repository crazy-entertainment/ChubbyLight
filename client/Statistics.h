#pragma once
#include <QImage>
#include <QString>
#include <array>
#include <deque>

namespace chubby {
// The numbers over a stream. Unless someone wants to see them all the time, they only appear while something is wrong, and then only
// those that are. Each says beside it what would be normal.
class Statistics {
public:
    // In the order they are shown in. The launcher counts the same way, see "values" in ui/Home.qml.
    enum Value { Delay, Pictures, Lost, Network, Unsteady, Host, Decoding, Waiting, Bitrate, Count };
    static constexpr unsigned graphs = 1u << Count;
    enum class Show { never, problems, always };
    struct Second {
        std::array<double, Count> values;  // Negative if it isn't known.
        double sent = 0;                   // How many pictures the other PC sent,
        int screen = 0;                    // and how many this screen can show. 0 if that isn't known.
        double slowest = -1;               // The longest that a single one took on the host. A stream stutters long before the average says so.
    };
    struct Style {
        QString font = QStringLiteral("Bahnschrift");
        int size = 12;  // In pixels, on a screen without scaling.
        QRgb text = 0xf6f5fc, alarm = 0xff6b6b;
        int background = 90;  // In percent. With little or none the letters get an outline.
        int network = 25, loss = 1, jitter = 10, delay = 2;
    };
    explicit Statistics(Show when = Show::problems, unsigned which = 15, int rate = 60, Style how = {})
        : show(when), chosen(which), fps(rate), style(std::move(how)) {}

    // Whether they belong on the picture now. Whoever switches them by hand keeps that until the stream ends.
    bool add(const Second &now, bool shown);
    // "GPU" or "CPU", as the other PC says it.
    void encodedBy(const QString &who) { encoder = who; }
    // For a picture that is this much larger than usual. "about" is one more line for those who want to see everything.
    QImage picture(double scale, const QString &about) const;
    // What they would look like in this second of a made-up stream in which a few things go wrong, to choose the style by.
    static QImage example(int second, Show when, unsigned which, const Style &how, double scale);

private:
    // The most that is fine. For the pictures it is how many there should be, and a few less are fine, too.
    double normal(int value, const Second &when) const;
    double slowest() const;
    // Out of line right now, or until a moment ago and still there to be read.
    bool wrong(int value) const { return bad[value] == stay; }
    bool lately(int value) const { return bad[value] > 0; }
    static constexpr int stay = 5;
    Show show;
    unsigned chosen;
    int fps;
    Style style;
    std::deque<Second> history;
    std::array<int, Count> over{};  // Consecutive seconds outside each limit.
    std::array<int, Count> bad{};   // Seconds left to display a confirmed warning.
    std::array<Second, Count> worst{};  // The last second in which a value was out of line.
    QString encoder;
    int warmup = 3;  // The first seconds of a stream say nothing.
    bool expected = false, manual = false;
};
}
