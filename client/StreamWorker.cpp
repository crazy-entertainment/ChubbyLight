#include "StreamWorker.h"
#include "ActivityWindow.h"
#include "Desktop.h"
#include "Statistics.h"
#include "backend/identitymanager.h"
#include "backend/nvcomputer.h"
#include "settings/mappingfetcher.h"
#include "streaming/session.h"
#include "streaming/input/input.h"
#include "streaming/streamutils.h"
#include <QDeadlineTimer>
#include <QDir>
#include <QFontMetrics>
#include <QGuiApplication>
#include <QScreen>
#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPainter>
#include <QRegularExpression>
#include <QThreadPool>
#include <openssl/crypto.h>
#include <openssl/pem.h>
#include <algorithm>
#include <atomic>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <thread>
#include <utility>
#include <SDL_syswm.h>
#include <windows.h>
#include <dwmapi.h>
#include <commctrl.h>

// Queued on the same reliable channel as the mouse, in InputStream.c.
extern "C" int LiSendPointerPresence(int inside);

#pragma comment(lib, "comctl32")
#pragma comment(lib, "dwmapi")

namespace chubby {
// Of this one stream. Set before Moonlight's threads start.
static QSslConfiguration tls = QSslConfiguration::defaultConfiguration();
static QString display, title, mirrorDisplay;
static std::atomic_bool mirror;
bool reflecting() { return mirror; }
static Statistics stats;
static std::mutex statsMutex;  // Moonlight switches them on one thread and measures on another.
static std::atomic<HWND> view;
// As in core/identity.cpp.
[[maybe_unused]] static const int isolated = OPENSSL_init_crypto(OPENSSL_INIT_NO_LOAD_CONFIG, nullptr);

static std::atomic_bool staying;

static bool report(char marker)
{
    DWORD written{};
    return WriteFile(GetStdHandle(STD_OUTPUT_HANDLE), &marker, 1, &written, nullptr) && written == 1;
}

static std::atomic<HWND> concealed;
static std::atomic_bool pictureShown, remoteEnd, connectionLost;
static bool ownDesktop = false;
static std::atomic_bool moving;  // To its own desktop.

static void setCloak(HWND window, BOOL cloak)
{
    DwmSetWindowAttribute(window, DWMWA_CLOAK, &cloak, sizeof(cloak));
}

static HWND rootWindow(SDL_Window *window)
{
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    return SDL_GetWindowWMInfo(window, &info) ? GetAncestor(info.info.win.window, GA_ROOT) : nullptr;
}

struct Activity {
    QString mouse, typing;
    std::optional<QPoint> at;
    ULONGLONG received = 0;
};

static Activity activity;
static std::mutex activityMutex;

static void receiveActivity(const QJsonObject &message)
{
    Activity next{message["mouseBy"].toString().left(128), message["typingBy"].toString().left(128), {}, GetTickCount64()};
    const auto at = message["at"].toArray();
    if (at.size() == 2) {
        const int x = at[0].toInt(-1), y = at[1].toInt(-1);
        if (x >= 0 && x <= 65535 && y >= 0 && y <= 65535) next.at = QPoint(x, y);
    }
    std::lock_guard lock(activityMutex);
    activity = std::move(next);
}

namespace {
class ActivityLabel {
public:
    ~ActivityLabel() { reset(); }

    void reset()
    {
        if (window) DestroyWindow(std::exchange(window, nullptr));
        visible = false;
        lastAlpha = 0;
    }

    void hide()
    {
        if (visible) ShowWindow(window, SW_HIDE);
        visible = false;
    }

    void show(HWND owner, const QString &text, const QRect &video, const std::optional<QPoint> &at, int alpha)
    {
        if (text.isEmpty() || !alpha || GetTickCount64() < retryAt) return hide();
        const int dpi = GetDpiForWindow(owner);
        const int margin = MulDiv(12, dpi, 96);
        const int width = std::min(video.width() - 2 * margin, MulDiv(240, dpi, 96));
        if (width < margin || video.height() < 4 * margin || !dpi) return hide();
        const bool changed = text != lastText || width != lastWidth || dpi != lastDpi;
        if (changed) {
            lastText = text;
            lastWidth = width;
            lastDpi = dpi;
            QFont font(QStringLiteral("Segoe UI"));
            font.setPixelSize(MulDiv(13, dpi, 96));
            font.setWeight(QFont::DemiBold);
            const QFontMetrics metrics(font);
            const int padding = MulDiv(8, dpi, 96);
            const auto label = metrics.elidedText(text, Qt::ElideRight, width - 2 * padding);
            image = QImage(metrics.horizontalAdvance(label) + 2 * padding, metrics.height() + padding,
                           QImage::Format_ARGB32_Premultiplied);
            image.fill(Qt::transparent);
            QPainter paint(&image);
            paint.setRenderHint(QPainter::Antialiasing);
            paint.setPen(Qt::NoPen);
            paint.setBrush(QColor(31, 27, 44, 241));
            paint.drawRoundedRect(image.rect(), padding, padding);
            paint.setFont(font);
            paint.setPen(QColor(223, 210, 255));
            paint.drawText(image.rect(), int(Qt::AlignCenter) | Qt::TextSingleLine, label);
        }
        if (image.isNull()) return hide();

        if (!window || GetWindow(window, GW_OWNER) != owner) {
            reset();
            // Follow the viewer's z-order and keep the labels out of capture.
            window = activityWindow(L"STATIC", owner);
            if (!window) {
                retryAt = GetTickCount64() + 1000;
                return;
            }
        }
        const int right = video.right() - margin - image.width() + 1;
        const int bottom = video.bottom() - margin - image.height() + 1;
        const auto beside = [margin](int point, int first, int last, int length) {
            const int after = point + margin;
            return std::clamp(after <= last ? after : point - margin - length, first, last);
        };
        const QPoint position = at ? QPoint(beside(at->x(), video.left(), right + margin, image.width()),
                                            beside(at->y(), video.top(), bottom + margin, image.height()))
                                   : QPoint(right, bottom);
        POINT origin{position.x(), position.y()};
        if (changed || alpha != lastAlpha) {
            HDC canvas = CreateCompatibleDC(nullptr);
            if (!canvas) { lastAlpha = 0; return hide(); }
            SIZE size{image.width(), image.height()};
            BITMAPINFO info{{sizeof(BITMAPINFOHEADER), size.cx, -size.cy, 1, 32, BI_RGB}};
            void *pixels;
            const HBITMAP bitmap = CreateDIBSection(canvas, &info, DIB_RGB_COLORS, &pixels, nullptr, 0);
            BOOL drawn = FALSE;
            if (bitmap) {
                std::memcpy(pixels, image.constBits(), size_t(image.sizeInBytes()));
                const auto previous = SelectObject(canvas, bitmap);
                POINT source{};
                BLENDFUNCTION blend{AC_SRC_OVER, 0, BYTE(alpha), AC_SRC_ALPHA};
                drawn = UpdateLayeredWindow(window, nullptr, &origin, &size, canvas, &source, 0, &blend, ULW_ALPHA);
                SelectObject(canvas, previous);
                DeleteObject(bitmap);
            }
            DeleteDC(canvas);
            if (!drawn) { lastAlpha = 0; return hide(); }
            lastAlpha = alpha;
        } else if (position != lastPosition) {
            SetWindowPos(window, nullptr, position.x(), position.y(), 0, 0, SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE);
        }
        lastPosition = position;
        if (!visible) ShowWindow(window, SW_SHOWNOACTIVATE);
        visible = true;
    }

private:
    HWND window = nullptr;
    ULONGLONG retryAt = 0;
    bool visible = false;
    int lastAlpha = 0, lastWidth = 0, lastDpi = 0;
    QString lastText;
    QPoint lastPosition;
    QImage image;
};

static ActivityLabel mouseLabel, typingLabel;
static SDL_Rect videoSize;
static HWND videoWindow;
static UINT_PTR activityTimer;
static QString lastTyping;
static ULONGLONG stoppedTyping;

static constexpr int activityExpiry = 2500, typingFade = 250;

static constexpr int pixelAt(int normalized, int pixels)
{
    return int((qint64(normalized) * (pixels - 1) + 32767) / 65535);
}

static_assert(pixelAt(0, 1920) == 0 && pixelAt(65535, 1920) == 1919 && pixelAt(32768, 1080) == 540);

static void CALLBACK updateActivity(HWND, UINT, UINT_PTR, DWORD)
{
    Activity latest;
    {
        std::lock_guard lock(activityMutex);
        latest = activity;
    }
    const auto now = GetTickCount64();
    const bool fresh = latest.received && now - latest.received < activityExpiry;
    if (fresh && !latest.typing.isEmpty()) {
        lastTyping = latest.typing;
        stoppedTyping = 0;
    } else if (!lastTyping.isEmpty() && !stoppedTyping) {
        stoppedTyping = fresh ? latest.received : latest.received + activityExpiry;
    }
    const int opacity = stoppedTyping && now >= stoppedTyping
        ? std::max(0, typingFade - int(std::min<ULONGLONG>(typingFade, now - stoppedTyping))) * 255 / typingFade : 255;
    if (!opacity) lastTyping.clear();
    const bool mouse = fresh && !latest.mouse.isEmpty() && latest.at;
    const HWND owner = videoWindow ? GetAncestor(videoWindow, GA_ROOT) : nullptr;
    RECT bounds{};
    POINT origin{};
    if (!pictureShown || concealed || moving || remoteEnd || (!mouse && lastTyping.isEmpty()) ||
        !owner || IsIconic(owner) || !IsWindowVisible(videoWindow) ||
        !GetClientRect(videoWindow, &bounds) || !ClientToScreen(videoWindow, &origin) || IsRectEmpty(&bounds)) {
        mouseLabel.hide();
        typingLabel.hide();
        return;
    }
    SDL_Rect shown{int(origin.x), int(origin.y), int(bounds.right), int(bounds.bottom)};
    StreamUtils::scaleSourceToDestinationSurface(&videoSize, &shown);
    const QRect video(shown.x, shown.y, shown.w, shown.h);
    if (mouse) {
        const QPoint at(video.x() + pixelAt(latest.at->x(), video.width()), video.y() + pixelAt(latest.at->y(), video.height()));
        mouseLabel.show(owner, QCoreApplication::translate("StreamWorker", "Mouse · %1").arg(latest.mouse), video, at, 255);
    } else mouseLabel.hide();
    // Only the worker that created the frame draws its typing label, even if another tile has focus.
    DWORD frameProcess = 0;
    GetWindowThreadProcessId(owner, &frameProcess);
    if (lastTyping.isEmpty() || frameProcess != GetCurrentProcessId()) return typingLabel.hide();
    QRect area = video;
    if (owner != videoWindow) {
        POINT corner{};
        if (!GetClientRect(owner, &bounds) || !ClientToScreen(owner, &corner) || IsRectEmpty(&bounds)) return typingLabel.hide();
        area = QRect(corner.x, corner.y, bounds.right, bounds.bottom);
    }
    typingLabel.show(owner, QCoreApplication::translate("StreamWorker", "%1 is typing").arg(lastTyping), area, {}, opacity);
}

static void stopActivity()
{
    videoWindow = nullptr;
    if (activityTimer) KillTimer(nullptr, std::exchange(activityTimer, 0));
    mouseLabel.reset();
    typingLabel.reset();
}
}

// Only a user close can go to the background. A service stop, SDL quit or lost connection must always end it.
static LRESULT CALLBACK viewerClose(HWND window, UINT message, WPARAM w, LPARAM l, UINT_PTR, DWORD_PTR)
{
    if (message == WM_CLOSE && !w && pictureShown && !remoteEnd) {
        const auto launcher = static_cast<HWND>(GetPropW(window, backgroundLauncher));
        if (launcher && PostMessageW(launcher, backgroundMessage, reinterpret_cast<WPARAM>(window), 0)) return 0;
    }
    return DefSubclassProc(window, message, w, l);
}

// Windows still composes a cloaked window, so the decoder can present into it before anyone sees it.
static void concealWindow(HWND window)
{
    if (!window) return;
    SetPropW(window, viewerWindow, window);
    SetWindowSubclass(window, viewerClose, 1, 0);
    if (pictureShown) return;
    setCloak(window, TRUE);
    concealed = window;
}

static void showConcealed(SDL_Window *window)
{
    concealWindow(rootWindow(window));
    // SDL2 forwards this SDL3 hint. Keep focus, and Esc to cancel, in the launcher until there is a picture.
    SDL_SetHint("SDL_WINDOW_ACTIVATE_WHEN_SHOWN", "0");
    SDL_ShowWindow(window);
    SDL_SetHint("SDL_WINDOW_ACTIVATE_WHEN_SHOWN", "1");
}

static bool selectedDisplay(QPoint origin)
{
    const auto device = monitorAt(origin);
    return display == device || display == monitorId(device);
}

static bool matchesDisplay(int index)
{
    if (display.isEmpty()) return true;
    SDL_Rect bounds;
    return SDL_GetDisplayBounds(index, &bounds) == 0 &&
           selectedDisplay({bounds.x, bounds.y});
}

// What Moonlight's input keeps to itself.
struct Viewer {
    static bool &absolute(SdlInputHandler &handler) { return handler.m_AbsoluteMouseMode; }
    // Moonlight only changes cursor visibility on crossing the edge of the video.
    static void cursor(SdlInputHandler &handler, bool inside)
    {
        if (!absolute(handler) || !handler.isCaptureActive()) return;
        handler.m_MouseWasInVideoRegion = inside;
        SDL_ShowCursor(inside ? handler.m_MouseCursorCapturedVisibilityState : SDL_ENABLE);
    }

    static SDL_Rect pictureIn(SdlInputHandler &handler, SDL_Window *window)
    {
        SDL_Rect picture{0, 0, handler.m_StreamWidth, handler.m_StreamHeight}, shown{};
        SDL_GetWindowSize(window, &shown.w, &shown.h);
        StreamUtils::scaleSourceToDestinationSurface(&picture, &shown);
        return shown;
    }

    // Button and wheel packets carry no position. Send the spot first, even when the mouse hasn't moved since another viewer used it.
    static bool pointAt(SdlInputHandler &handler, SDL_Window *window, int x, int y)
    {
        const auto shown = pictureIn(handler, window);
        const SDL_Point point{x, y};
        return SDL_PointInRect(&point, &shown) &&
               LiSendMousePositionEvent(short(x - shown.x), short(y - shown.y), short(shown.w), short(shown.h)) == 0;
    }

    // Puts the pointer to a place in the picture, given from 0 to 65535 each way.
    static void put(SdlInputHandler &handler, SDL_Window *window, Uint32 at)
    {
        const auto shown = pictureIn(handler, window);
        SDL_WarpMouseInWindow(window, shown.x + MulDiv(at >> 16, shown.w - 1, 65535), shown.y + MulDiv(at & 65535, shown.h - 1, 65535));
    }
};

static SdlInputHandler *input = nullptr;
// An SDL user event: data1 is set while a game on the other PC has captured the mouse. data2 points to where the pointer is there, if that is known.
static constexpr int gamePointer = 200;
// Only Automatic responds when the host reports a game capturing the pointer.
static bool automatic = false;

// The picture stands still for a moment when another encoder takes over on the other PC. Moonlight's own message says so, where it also warns of a slow
// connection. That one stays if it came in between.
static void announce(const QString &encoder)
{
    static QByteArray shown;
    const QByteArray text = encoder == "CPU" ? "GPU busy\nSwitching to CPU..." : encoder == "GPU" ? "Switching back to GPU..." : "";
    auto *session = Session::get();
    if (!session || text == shown) return;
    auto &overlay = session->getOverlayManager();
    if (!text.isEmpty()) {
        overlay.updateOverlayText(Overlay::OverlayStatusUpdate, text);
        overlay.setOverlayState(Overlay::OverlayStatusUpdate, true);
    } else if (shown == overlay.getOverlayText(Overlay::OverlayStatusUpdate)) overlay.setOverlayState(Overlay::OverlayStatusUpdate, false);
    shown = text;
}
// Whether the mouse should send positions from now on.
static std::optional<bool> absolute;
// Where the pointer of the other PC is, after a game let go of it.
static std::optional<Uint32> there;
static bool failed = false, displayGone = false;

static void quit()
{
    SDL_Event event{};
    event.type = SDL_QUIT;
    SDL_PushEvent(&event);
}

// What is held down, as the events that let go of it. When another window comes to the front, the release goes there, and
// Moonlight itself only thinks of the keys. A button would stay down on the other PC.
static std::map<std::tuple<Uint32, Sint64, int>, SDL_Event> held;

static void remember(SDL_Event event)
{
    const auto type = event.type;
    bool down = false;
    Sint64 device = 0;
    int part = 0;
    switch (type) {
    case SDL_MOUSEBUTTONDOWN:
    case SDL_MOUSEBUTTONUP:
        down = type == SDL_MOUSEBUTTONDOWN && event.button.which != SDL_TOUCH_MOUSEID && input->isCaptureActive();
        part = event.button.button;
        event.type = SDL_MOUSEBUTTONUP;
        break;
    case SDL_CONTROLLERBUTTONDOWN:
    case SDL_CONTROLLERBUTTONUP:
        down = type == SDL_CONTROLLERBUTTONDOWN;
        device = event.cbutton.which;
        part = event.cbutton.button;
        event.type = SDL_CONTROLLERBUTTONUP;
        event.cbutton.state = SDL_RELEASED;
        break;
    case SDL_CONTROLLERAXISMOTION:
        // Moonlight takes further movements out of the queue itself, so any axis may have moved.
        down = true;
        device = event.caxis.which;
        event.caxis.value = 0;
        break;
    case SDL_CONTROLLERTOUCHPADDOWN:
    case SDL_CONTROLLERTOUCHPADUP:
        down = type == SDL_CONTROLLERTOUCHPADDOWN;
        device = event.ctouchpad.which;
        part = event.ctouchpad.touchpad * 64 + event.ctouchpad.finger;
        event.type = SDL_CONTROLLERTOUCHPADUP;
        break;
    case SDL_FINGERDOWN:
    case SDL_FINGERUP:
        down = type == SDL_FINGERDOWN;
        device = event.tfinger.fingerId;
        event.type = SDL_FINGERUP;
        break;
    default: return;
    }
    const std::tuple source{event.type, device, part};
    if (down) held[source] = event;
    else held.erase(source);
}

static bool buttonHeld()
{
    return std::any_of(held.begin(), held.end(), [](const auto &item) { return item.second.type == SDL_MOUSEBUTTONUP; });
}

static void letGo()
{
    // Movements that still wait would undo this.
    SDL_FlushEvent(SDL_CONTROLLERAXISMOTION);
    for (auto &[source, event] : std::exchange(held, {})) {
        switch (event.type) {
        case SDL_MOUSEBUTTONUP: LiSendMouseButtonEvent(BUTTON_ACTION_RELEASE, event.button.button); break;
        case SDL_CONTROLLERBUTTONUP:
            if (event.cbutton.button == SDL_CONTROLLER_BUTTON_START) {
                // A long press switches the controller to mouse mode. This isn't one, so it starts anew.
                auto again = event;
                again.type = SDL_CONTROLLERBUTTONDOWN;
                again.cbutton.state = SDL_PRESSED;
                input->handleControllerButtonEvent(&again.cbutton);
            }
            input->handleControllerButtonEvent(&event.cbutton);
            break;
        case SDL_CONTROLLERAXISMOTION:
            for (event.caxis.axis = 0; event.caxis.axis < SDL_CONTROLLER_AXIS_MAX; ++event.caxis.axis)
                input->handleControllerAxisEvent(&event.caxis);
            break;
        case SDL_CONTROLLERTOUCHPADUP: input->handleControllerTouchpadEvent(&event.ctouchpad); break;
        case SDL_FINGERUP: LiSendTouchEvent(LI_TOUCH_EVENT_CANCEL_ALL, 0, 0, 0, 0, 0, 0, 0); break;
        }
    }
    input->raiseAllKeys();
}

// SDL can lose mouse focus without reporting a final motion at the edge.
// Ask for the latest position, since Moonlight batches queued motion events.
// The remote Windows pointer itself must stay where the user left it.
static void updatePointerPresence(SDL_Window *window, const SDL_Event &event)
{
    static bool shown = true;
    if (!pictureShown || concealed || moving || remoteEnd) return;
    const bool leave = event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_LEAVE;
    const bool enter = event.type == SDL_WINDOWEVENT && event.window.event == SDL_WINDOWEVENT_ENTER;
    const bool motion = event.type == SDL_MOUSEMOTION && event.motion.which != SDL_TOUCH_MOUSEID;
    const bool release = event.type == SDL_MOUSEBUTTONUP && event.button.which != SDL_TOUCH_MOUSEID;
    const bool desktop = Viewer::absolute(*input) && input->isCaptureActive() &&
        (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP) != SDL_WINDOW_FULLSCREEN;
    if (desktop && !enter && !leave && !motion && !release) return;
    if (!desktop && shown) return;
    bool inside = true;
    if (desktop) {
        int x, y;
        const Uint32 buttons = SDL_GetMouseState(&x, &y);
        // A drag still belongs to the picture until its last button goes up.
        if (buttons && buttonHeld()) return;
        inside = !leave && SDL_GetMouseFocus() == window && input->isMouseInVideoRegion(x, y);
        if (leave) Viewer::cursor(*input, false);
    }
    if (inside != shown && LiSendPointerPresence(inside) == 0) shown = inside;
}

// Only the uncovered picture under the pointer may react without keyboard focus.
// SDL can also report motion over a covered window, while dragging, or after the pointer has left.
static bool hover(SDL_Window *window, const SDL_Event &event)
{
    const bool wheel = event.type == SDL_MOUSEWHEEL;
    if (wheel) {
        if (event.wheel.which == SDL_TOUCH_MOUSEID) return false;
    } else if (event.type != SDL_MOUSEMOTION || event.motion.which == SDL_TOUCH_MOUSEID || event.motion.state) return false;
    if (!pictureShown || concealed || moving || remoteEnd || !videoWindow || absolute == false ||
        !Viewer::absolute(*input) || !input->isCaptureActive() ||
        (SDL_GetWindowFlags(window) & SDL_WINDOW_FULLSCREEN_DESKTOP) == SDL_WINDOW_FULLSCREEN) return false;
    int x, y;
    if (SDL_GetGlobalMouseState(&x, &y)) return false;
    POINT at{x, y};
    if (WindowFromPoint(at) != videoWindow || !ScreenToClient(videoWindow, &at)) return false;
    if (wheel) return Viewer::pointAt(*input, window, at.x, at.y);
    return input->isMouseInVideoRegion(at.x, at.y);
}

static Tools tools{
    {
        showConcealed,
        // Windows decides who has the keyboard. SDL only hears of it, and then ignoring all input would be wrong.
        [](SDL_Window *window) { return GetForegroundWindow() == rootWindow(window); },
        [](SDL_Window *, int &, int &) { return true; },
        [](SDL_Window *window, const SDL_Event &event) {
            // Device discovery keeps running in every viewer.
            const bool ours = (event.type >= SDL_KEYDOWN && event.type <= SDL_KEYUP) ||
                              (event.type >= SDL_MOUSEMOTION && event.type <= SDL_MOUSEWHEEL) ||
                              (event.type >= SDL_CONTROLLERAXISMOTION && event.type <= SDL_CONTROLLERBUTTONUP) ||
                              (event.type >= SDL_CONTROLLERTOUCHPADDOWN && event.type <= SDL_CONTROLLERSENSORUPDATE) ||
                              (event.type >= SDL_FINGERDOWN && event.type <= SDL_FINGERMOTION);
            // The universe can recurse. Key presses and mouse movements cannot.
            if (ours && mirror) {
                if (event.type == SDL_KEYDOWN && event.key.keysym.sym == SDLK_ESCAPE) quit();
                return true;
            }
            if (!ours || place.focused(window) || hover(window, event)) return false;
            // A second picture may never have had keyboard focus to lose.
            if (event.type == SDL_MOUSEMOTION && event.motion.which != SDL_TOUCH_MOUSEID && SDL_ShowCursor(SDL_QUERY) == SDL_DISABLE)
                Viewer::cursor(*input, false);
            return true;
        },
        // Positions stop at the edge of the picture, so a game that captures the mouse needs movements.
        [](const char *message) {
            const auto said = QJsonDocument::fromJson(message).object();
            if (const auto encoder = said["encoder"].toString(); !encoder.isEmpty()) {
                std::lock_guard lock(statsMutex);
                stats.encodedBy(encoder);
            }
            announce(said["switching"].toString());
            const auto game = said["game"];
            const auto at = said["pointer"].toArray();
            if (!automatic || !game.isBool()) return;
            SDL_Event event{};
            event.type = SDL_USEREVENT;
            event.user.code = gamePointer;
            event.user.data1 = reinterpret_cast<void *>(qintptr(game.toBool()));
            if (at.size() == 2) event.user.data2 = new Uint32(Uint32(qBound(0, at[0].toInt(), 65535)) << 16 | Uint32(qBound(0, at[1].toInt(), 65535)));
            if (SDL_PushEvent(&event) != 1) delete static_cast<Uint32 *>(event.user.data2);
        },
    },
    concealWindow,
    [] { return input && input->isCaptureActive() && Viewer::absolute(*input); },
    [](short x, short y, short width, short height) { LiSendMousePositionEvent(x, y, width, height); },
    [](short vertical, short horizontal) {
        if (vertical) LiSendHighResScrollEvent(vertical);
        if (horizontal) LiSendHighResHScrollEvent(horizontal);
    },
    [] { if (input) letGo(); },
    [] { failed = true; quit(); },
    false,
};
Place place = tools.base;

// Not while a button is held, and not in the background. Then it waits for the button or for the window.
static void switchMouse(SDL_Window *window)
{
    if (!absolute || buttonHeld() || !place.focused(window)) return;
    const bool wanted = *std::exchange(absolute, {});
    if (Viewer::absolute(*input) == wanted) return;
    const bool active = input->isCaptureActive();
    input->setCaptureActive(false);
    Viewer::absolute(*input) = wanted;
    // During the game the pointer here stood still. From now on its place counts, and the one over there would jump to it.
    if (active && wanted && there) Viewer::put(*input, window, *there);
    if (active || wanted) input->setCaptureActive(true);
}

// SDL may deliver Alt+Tab or Alt+F4 even when Windows acts on it here.
static bool staysHere(const SDL_Event &event)
{
    static SDL_Scancode kept = SDL_SCANCODE_UNKNOWN;
    if (event.type != SDL_KEYDOWN && event.type != SDL_KEYUP) return false;
    const auto key = event.key.keysym.scancode;
    if (event.type == SDL_KEYUP) return key == kept && std::exchange(kept, SDL_SCANCODE_UNKNOWN) == key;
    if ((key != SDL_SCANCODE_TAB && key != SDL_SCANCODE_F4) || !(event.key.keysym.mod & KMOD_ALT) || input->isSystemKeyCaptureActive()) return false;
    kept = key;
    return true;
}

// Windows hears every key again. While the user holds Ctrl or Win, for example on the way here from another desktop, it has to stay so.
// Otherwise it would never hear of their release, and they would stay down for good.
static bool keyboardGiven = false;

static void giveKeyboard(SDL_Window *window)
{
    SDL_SetWindowKeyboardGrab(window, SDL_FALSE);
    keyboardGiven = true;
}

static void takeKeyboard(SdlInputHandler &handler)
{
    if (!keyboardGiven) return;
    for (const int key : {VK_LWIN, VK_RWIN, VK_CONTROL}) if (GetAsyncKeyState(key) < 0) return;
    keyboardGiven = false;
    handler.updateKeyboardGrabState();
}

// Ctrl+Win and an arrow go to the next desktop of this PC, even if all other shortcuts go to the other one. SDL has kept them from
// Windows, so they are pressed again without it.
static bool turnsHere(const SDL_Event &event, SDL_Window *window)
{
    const auto key = event.key.keysym.scancode;
    if (event.type != SDL_KEYDOWN || event.key.repeat || (key != SDL_SCANCODE_LEFT && key != SDL_SCANCODE_RIGHT) || !desktop::entered() ||
        !(event.key.keysym.mod & KMOD_CTRL) || !(event.key.keysym.mod & KMOD_GUI) || !input->isSystemKeyCaptureActive()) return false;
    letGo();
    giveKeyboard(window);
    std::vector<unsigned short> held;
    for (const auto &[one, name] : {std::pair{KMOD_LGUI, VK_LWIN}, {KMOD_RGUI, VK_RWIN}, {KMOD_LCTRL, VK_LCONTROL}, {KMOD_RCTRL, VK_RCONTROL}})
        if (SDL_GetModState() & one) held.push_back(static_cast<unsigned short>(name));
    desktop::turn(key == SDL_SCANCODE_RIGHT, held);
    return true;
}

static HHOOK keyboard = nullptr;
static DWORD taken = 0;  // The key that is down and went to the other PC.

// A screenshot shows what the user looks at, so the PC in the picture takes it and has it in its clipboard. Windows acts on these
// keys before any window sees them, and SDL holds back other keys but not these.
static LRESULT CALLBACK screenshotKeys(int code, WPARAM message, LPARAM data)
{
    const auto key = reinterpret_cast<const KBDLLHOOKSTRUCT *>(data)->vkCode;
    const auto down = [](int name) { return GetAsyncKeyState(name) < 0; };
    if (code != HC_ACTION) return CallNextHookEx(nullptr, code, message, data);
    if (message == WM_KEYUP || message == WM_SYSKEYUP) {
        if (key != taken) return CallNextHookEx(nullptr, code, message, data);
        taken = 0;
        return 1;
    }
    // The Windows key is only down here if system shortcuts stay on this PC. Then the other one hasn't heard of it.
    const bool windows = down(VK_LWIN) || down(VK_RWIN);
    if (!input || !input->isCaptureActive() || (key != VK_SNAPSHOT && !(key == 'S' && windows && down(VK_SHIFT))))
        return CallNextHookEx(nullptr, code, message, data);
    if (std::exchange(taken, key) == key) return 1;  // Held down
    const auto held = SDL_GetModState();
    const char modifiers = (held & KMOD_SHIFT ? MODIFIER_SHIFT : 0) | (held & KMOD_CTRL ? MODIFIER_CTRL : 0) | (held & KMOD_ALT ? MODIFIER_ALT : 0) |
                           (key == VK_SNAPSHOT ? MODIFIER_EXTENDED : 0);
    const auto send = [](DWORD name, char action, char with) { LiSendKeyboardEvent(short(0x8000 | name), action, with); };
    if (windows) send(VK_LWIN, KEY_ACTION_DOWN, MODIFIER_EXTENDED);
    send(key, KEY_ACTION_DOWN, modifiers);
    send(key, KEY_ACTION_UP, modifiers);
    if (windows) {
        send(VK_LWIN, KEY_ACTION_UP, MODIFIER_EXTENDED);
        // Without any other key in between, letting go of the Windows key would open the Start menu here. This one does nothing.
        constexpr BYTE nothing = 0xE8;
        keybd_event(nothing, 0, 0, 0);
        keybd_event(nothing, 0, KEYEVENTF_KEYUP, 0);
    }
    return 1;
}

// Every key of this PC passes through it, so it is only there while the stream has the keyboard.
static void watchKeyboard(bool wanted)
{
    if (wanted == (keyboard != nullptr)) return;
    if (!wanted) UnhookWindowsHookEx(keyboard);
    keyboard = wanted ? SetWindowsHookExW(WH_KEYBOARD_LL, screenshotKeys, GetModuleHandleW(nullptr), 0) : nullptr;
    taken = 0;
}

static bool displayThere()
{
    for (int index = SDL_GetNumVideoDisplays(); index-- > 0;)
        if (matchesDisplay(index)) return true;
    return false;
}

bool handled(const SDL_Event &event, SDL_Window *window, SdlInputHandler &handler)
{
    input = &handler;
    static bool front = false;
    if (std::exchange(front, place.focused(window)) && !front) {
        letGo();
        giveKeyboard(window);
    }
    if (front) takeKeyboard(handler);
    watchKeyboard(front);
    // The shortcut that frees the mouse may come while a button is held.
    if (buttonHeld() && !handler.isCaptureActive()) letGo();
    const bool told = event.type == SDL_USEREVENT && event.user.code == gamePointer;
    if (told) {
        absolute = !event.user.data1;
        const std::unique_ptr<Uint32> at(static_cast<Uint32 *>(event.user.data2));
        there = at ? std::optional(*at) : std::nullopt;
    }
    switchMouse(window);
    updatePointerPresence(window, event);
    if (told) return true;
    if (event.type == SDL_DISPLAYEVENT && !displayThere()) {
        displayGone = true;
        quit();
        return true;
    }
    // It has to see a release even if that comes after another window is in front.
    if (staysHere(event) || turnsHere(event, window) || place.event(window, event)) return true;
    if (event.type == SDL_WINDOWEVENT && tools.captured()) {
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_LOST) Viewer::cursor(handler, false);
        if (event.window.event == SDL_WINDOWEVENT_FOCUS_GAINED) {
            int x, y;
            SDL_GetMouseState(&x, &y);
            Viewer::cursor(handler, SDL_GetMouseFocus() == window && handler.isMouseInVideoRegion(x, y));
        }
    }
    if (event.type == SDL_MOUSEBUTTONDOWN && event.button.which != SDL_TOUCH_MOUSEID && tools.captured() &&
        !Viewer::pointAt(handler, window, event.button.x, event.button.y)) return true;
    remember(event);
    return false;
}

static double scale()
{
    const auto dpi = GetDpiForWindow(view);
    return dpi ? dpi / 96.0 : 1;
}

void opened(SDL_Window *window)
{
    // Qt can move to the main screen while it connects, and Moonlight follows it.
    if (!matchesDisplay(SDL_GetWindowDisplayIndex(window))) {
        displayGone = true;
        quit();
        return;
    }
    view = rootWindow(window);
    // Loading the fonts takes a tenth of a second. Later that would hold up the video just when something is wrong.
    {
        std::lock_guard lock(statsMutex);
        QThreadPool::globalInstance()->start([same = stats] { same.picture(scale(), "0"); });
    }
    SDL_SetWindowTitle(window, qUtf8Printable(title));
    for (const auto &[kind, size] : {std::pair{ICON_BIG, SM_CXICON}, {ICON_SMALL, SM_CXSMICON}})
        SendMessageW(rootWindow(window), WM_SETICON, kind, reinterpret_cast<LPARAM>(LoadImageW(GetModuleHandleW(nullptr), L"IDI_ICON1",
            IMAGE_ICON, GetSystemMetrics(size), GetSystemMetrics(size), LR_SHARED)));
    place.show(window);
    // Check the actual window, not the saved destination. A projector can move or disappear.
    if (!mirrorDisplay.isEmpty()) {
        MONITORINFOEXW monitor{};
        monitor.cbSize = sizeof(monitor);
        if (GetMonitorInfoW(MonitorFromWindow(view, MONITOR_DEFAULTTONULL), &monitor) &&
            mirrorDisplay == QString::fromWCharArray(monitor.szDevice))
            mirror = SetPropW(view, mirrorWindow, view) != FALSE;
    }
    SDL_SysWMinfo info{};
    SDL_VERSION(&info.version);
    if (SDL_GetWindowWMInfo(window, &info)) {
        videoWindow = info.info.win.window;
        if (!activityTimer) activityTimer = SetTimer(nullptr, 0, 40, updateActivity);
    }
}

static int refreshRate()
{
    MONITORINFOEXW screen{};
    screen.cbSize = sizeof(screen);
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    return GetMonitorInfoW(MonitorFromWindow(view, MONITOR_DEFAULTTONEAREST), &screen) &&
           EnumDisplaySettingsW(screen.szDevice, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1 ? int(mode.dmDisplayFrequency) : 0;
}

void statistics(const VIDEO_STATS &recent)
{
    const auto each = [](double sum, double count) { return count > 0 ? sum / count : -1; };
    const double network = recent.lastRtt ? double(recent.lastRtt) : -1, host = each(recent.totalHostProcessingLatency / 10.0, recent.framesWithHostProcessingLatency);
    const double decoding = each(recent.totalDecodeTimeUs / 1000.0, recent.decodedFrames);
    const double waiting = each((recent.totalPacerTimeUs + recent.totalRenderTimeUs) / 1000.0, recent.renderedFrames);
    Statistics::Second now{{-1, recent.renderedFps, each(100.0 * recent.networkDroppedFrames, recent.totalFrames), network,
                            recent.lastRtt ? double(recent.lastRttVariance) : -1, host, decoding, waiting, recent.videoMegabitsPerSec}, recent.totalFps, refreshRate(),
                            recent.framesWithHostProcessingLatency ? recent.maxHostProcessingLatency / 10.0 : -1};
    // From the picture over there to the picture here. The way of the mouse and the screen itself come on top.
    if (network >= 0 && decoding >= 0 && waiting >= 0)
        now.values[Statistics::Delay] = network / 2 + std::max(host, 0.0) + each(recent.totalReassemblyTimeUs / 1000.0, recent.decodedFrames) + decoding + waiting;
    auto &overlay = Session::get()->getOverlayManager();
    const bool shown = overlay.isOverlayEnabled(Overlay::OverlayDebug);
    const bool wanted = [&] {
        std::lock_guard lock(statsMutex);
        return stats.add(now, shown);
    }();
    if (wanted != shown) overlay.setOverlayState(Overlay::OverlayDebug, wanted);
}

SDL_Surface *statisticsPicture()
{
    // Moonlight writes its own lines, too. The first one names the format.
    static const QRegularExpression format("(\\d+)x(\\d+) .*Codec: ([^)]*)");
    const auto found = format.match(QString::fromUtf8(Session::get()->getOverlayManager().getOverlayText(Overlay::OverlayDebug)));
    const auto about = found.hasMatch() ? found.captured(1) + QStringLiteral(" × ") + found.captured(2) + ", " + found.captured(3) : QString();
    const auto image = [&] {
        std::lock_guard lock(statsMutex);
        return stats.picture(scale(), about);
    }();
    auto *surface = SDL_CreateRGBSurfaceWithFormat(0, image.width(), image.height(), 32, SDL_PIXELFORMAT_ARGB8888);
    for (int y = 0; surface && y < image.height(); ++y)
        std::memcpy(static_cast<char *>(surface->pixels) + y * surface->pitch, image.constScanLine(y), size_t(image.width()) * 4);
    return surface;
}

namespace {
QJsonObject readRequest()
{
    const auto pipe = GetStdHandle(STD_INPUT_HANDLE);
    if (GetFileType(pipe) != FILE_TYPE_PIPE) return {};

    QByteArray line;
    // The service starts this program early, while the other PC still prepares. If nothing comes of it, it ends this
    // program or its pipe. Only a request that has begun must arrive in full.
    QDeadlineTimer deadline(QDeadlineTimer::Forever);
    while (!deadline.hasExpired()) {
        DWORD available = 0;
        if (!PeekNamedPipe(pipe, nullptr, 0, nullptr, &available, nullptr)) return {};
        if (!available) {
            Sleep(10);
            continue;
        }
        if (available > 65536 - line.size()) return {};
        char buffer[4096];
        DWORD count = 0;
        if (!ReadFile(pipe, buffer, qMin(available, DWORD(sizeof(buffer))), &count, nullptr) || !count)
            return {};
        if (line.isEmpty()) deadline.setRemainingTime(10000);
        line.append(buffer, count);
        const auto end = line.indexOf('\n');
        if (end < 0) continue;
        if (end != line.size() - 1 || available > count) return {};
        return QJsonDocument::fromJson(line).object();
    }
    return {};
}

bool validCertificate(const QSslCertificate &cert)
{
    const auto now = QDateTime::currentDateTimeUtc();
    return !cert.isNull() && cert.effectiveDate() <= now && now < cert.expiryDate();
}

bool matchesCertificate(const QSslCertificate &cert, const QSslKey &key)
{
    // The deployed Qt TLS backend uses Schannel, so its native handles aren't OpenSSL objects.
    const auto der = cert.toDer();
    const auto *bytes = reinterpret_cast<const unsigned char *>(der.constData());
    auto *certificate = d2i_X509(nullptr, &bytes, der.size());
    const auto privateDer = key.toDer();
    bytes = reinterpret_cast<const unsigned char *>(privateDer.constData());
    auto *privateKey = d2i_AutoPrivateKey(nullptr, &bytes, privateDer.size());
    const bool match = certificate && privateKey && X509_check_private_key(certificate, privateKey) == 1;
    EVP_PKEY_free(privateKey);
    X509_free(certificate);
    return match;
}

// The service has checked this file and keeps it from changing. It only uses libraries of Windows and those already loaded.
bool useFeature(const QJsonObject &shown)
{
    const auto name = shown["feature"].toString();
    if (name.isEmpty() || !std::all_of(name.begin(), name.end(), [](QChar c) { return c == ' ' || (c.isLetter() && c.unicode() < 128); })) return false;
    const auto file = QDir::toNativeSeparators(QCoreApplication::applicationDirPath() + "/../features/" + name + ".dll");
    const auto library = LoadLibraryExW(qUtf16Printable(QDir::cleanPath(file).replace('/', '\\')), nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    const auto take = library ? reinterpret_cast<TakePlace>(GetProcAddress(library, "takePlace")) : nullptr;
    return take && take(QJsonDocument(shown).toJson(QJsonDocument::Compact).constData(), tools, place);
}

bool configure(const QJsonObject &request, StreamingPreferences &prefs)
{
    const auto address = request["address"].toString();
    const QHostAddress ip(address);
    const int https = request["httpsPort"].toInt();
    const int width = request["width"].toInt();
    const int height = request["height"].toInt();
    const int fps = request["fps"].toInt();
    const int bitrate = request["bitrateKbps"].toInt();
    const auto name = request["name"].toString();
    display = request["display"].toString();
    title = name + " - ChubbyLight";
    const auto exclusive = request["exclusive"];
    const bool fullscreen = request["fullscreen"].toBool();
    const bool separateDesktop = request["desktop"].toBool();
    mirrorDisplay = request["mirrorDisplay"].toString();
    const auto fields = 15 + request.contains("shown") + request.contains("exclusive") + request.contains("mirrorDisplay");
    if (request.size() != fields || !request["display"].isString() || display.size() > 64 ||
        !request["shortcuts"].isBool() || name.isEmpty() || name.size() > 128 ||
        ip.protocol() != QAbstractSocket::IPv4Protocol || ip.toString() != address ||
        https < 1024 || https > 65535 ||
        width < 64 || width > 8192 || width % 2 || height < 64 || height > 8192 || height % 2 ||
        fps < 10 || fps > 480 || bitrate < 500 || bitrate > 500000 || !request["fullscreen"].isBool() || !request["desktop"].isBool() ||
        (!exclusive.isUndefined() && !exclusive.isBool()) || (exclusive.toBool() && (!fullscreen || separateDesktop)))
        return false;

    const QSslCertificate client(request["clientCert"].toString().toUtf8());
    const QSslKey key(request["clientKey"].toString().toUtf8(), QSsl::Rsa);
    if (!validCertificate(client) || key.isNull() || key.length() < 2048 || !matchesCertificate(client, key))
        return false;

    const auto playback = request["playback"].toObject();
    const int codec = playback["codec"].toInt(-1);
    const int decoder = playback["decoder"].toInt(-1);
    const int diagnostics = playback["diagnostics"].toInt(-1);
    const int values = playback["values"].toInt(-1);
    const int mouseMode = playback["mouseMode"].toInt(-1);
    const int delay = playback["statsDelay"].toInt(-1);
    if (mouseMode < 0 || mouseMode > 2 || delay < 1 || delay > 10) return false;
    if (playback.size() != 20 || values < 0 || values >= int(2 * Statistics::graphs) || codec < 0 || codec > 3 || decoder < 0 || decoder > 2 ||
        diagnostics < 0 || diagnostics > 2 || (codec == 1 && playback["hdr"].toBool())) return false;
    for (auto key : {"vsync","pacing","mute","hdr","multiController","gamepadMouse"})
        if (!playback[key].isBool()) return false;

    using P = StreamingPreferences;
    constexpr P::VideoCodecConfig codecs[] = {P::VCC_AUTO, P::VCC_FORCE_H264, P::VCC_FORCE_HEVC, P::VCC_FORCE_AV1};
    constexpr P::VideoDecoderSelection decoders[] = {P::VDS_AUTO, P::VDS_FORCE_HARDWARE, P::VDS_FORCE_SOFTWARE};
    prefs.videoCodecConfig = codecs[codec];
    prefs.videoDecoderSelection = decoders[decoder];
    const auto style = [&](const char *key) { return playback[key].toInt(); };
    stats = Statistics(Statistics::Show(diagnostics), unsigned(values), fps,
                       {playback["statsFont"].toString(), style("statsSize"), QRgb(style("statsText")), QRgb(style("statsAlarm")), style("statsBackground"),
                        style("statsNetwork"), style("statsLoss"), style("statsJitter"), delay});
    prefs.connectionWarnings = diagnostics != 0;
    prefs.showPerformanceOverlay = false;  // statistics() switches them on.
    prefs.enableHdr = playback["hdr"].toBool();
    prefs.enableVsync = playback["vsync"].toBool();
    prefs.framePacing = playback["pacing"].toBool();
    prefs.muteOnFocusLoss = playback["mute"].toBool();
    prefs.backgroundGamepad = false;
    prefs.multiController = playback["multiController"].toBool();
    prefs.gamepadMouse = playback["gamepadMouse"].toBool();
    // Automatic and Desktop start with positions. Game mode starts with relative motion.
    prefs.absoluteMouseMode = mouseMode != 2;
    automatic = mouseMode == 0;

    tls.setLocalCertificate(client);
    tls.setPrivateKey(key);
    prefs.width = width;
    prefs.height = height;
    videoSize = {0, 0, width, height};
    prefs.fps = fps;
    prefs.bitrateKbps = bitrate;
    tools.fullscreen = fullscreen;
    ownDesktop = separateDesktop;
    if (request.contains("shown") && !useFeature(request["shown"].toObject())) return false;
    if (exclusive.toBool() && !tools.fullscreen) return false;
    prefs.windowMode = tools.fullscreen ? P::WM_FULLSCREEN_DESKTOP : P::WM_WINDOWED;
    if (exclusive.toBool()) prefs.windowMode = P::WM_FULLSCREEN;
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    prefs.captureSysKeysMode = request["shortcuts"].toBool() ? StreamingPreferences::CSK_ALWAYS : StreamingPreferences::CSK_OFF;
    prefs.richPresence = false;
    prefs.quitAppAfter = false;
    return true;
}

// Reads what the service has to say while the stream runs.
void followService()
{
    std::thread([] {
        QByteArray line;
        char next;
        for (DWORD count; ReadFile(GetStdHandle(STD_INPUT_HANDLE), &next, 1, &count, nullptr) && count;) {
            if (next != '\n') {
                if (line.size() < 4096) line.append(next);
                continue;
            }
            const auto message = QJsonDocument::fromJson(line).object();
            if (message["stay"].toBool()) staying = true;
            if (message["activity"].isObject()) receiveActivity(message["activity"].toObject());
            // The other PC wrote this part.
            if (message["desktop"].isObject()) place.told(QJsonDocument(message["desktop"].toObject()).toJson(QJsonDocument::Compact).constData());
            line.clear();
        }
        receiveActivity({});
    }).detach();
}

int runSession(NvComputer &computer, NvApp &desktop, StreamingPreferences &prefs)
{
    QQuickWindow anchor;
    if (!display.isEmpty()) {
        QScreen *target = nullptr;
        for (auto screen : QGuiApplication::screens()) {
            if (selectedDisplay(screen->geometry().topLeft())) {
                target = screen;
                break;
            }
        }
        if (!target) return 5;
        anchor.setScreen(target);
    }
    Session session(&computer, desktop, &prefs);
    int result = 4;
    QObject::connect(&session, &Session::connectionStarted, &session, [&] {
        result = 0;
        report('C');
    });
    followService();
    QObject::connect(&session, &Session::displayLaunchError, &session, [&] { if (result == 0) result = connectionLost ? 6 : 4; });
    QObject::connect(&session, &Session::readyForDeletion, &session, &QCoreApplication::quit);
    if (!session.initialize(&anchor)) return 7;
    session.start();
    QCoreApplication::exec();
    stopActivity();
    QThreadPool::globalInstance()->waitForDone();
    if (displayGone) return 5;
    // Without a window there was never any input to handle.
    return failed || (!result && !input) ? 4 : result;
}
}

void reportFirstFrame()
{
    if (pictureShown.exchange(true)) return;
    const auto show = [window = concealed.exchange(nullptr)] {
        if (window) {
            if (ownDesktop) desktop::enter(window);
            setCloak(window, FALSE);
            SetForegroundWindow(window);
        }
        report('F');
        moving = false;
    };
    // Windows takes a tenth of a second for that, and the next pictures are already coming.
    if ((moving = ownDesktop)) std::thread(show).detach();
    else show();
}

// The other PC stopped sharing or disappeared. Its last picture must not stay up.
void connectionEnded(int error)
{
    connectionLost = error == ML_ERROR_NO_VIDEO_TRAFFIC || error == ML_ERROR_NO_VIDEO_FRAME || error == -1 || error > 0;
    remoteEnd = true;
}

void holdPicture(SDL_Window *window)
{
    stopActivity();
    // Moonlight's input is gone, and nobody answers Windows while this waits.
    watchKeyboard(false);
    for (; moving; Sleep(5)) SDL_PumpEvents();
    const HWND view = rootWindow(window);
    SDL_SetWindowKeyboardGrab(window, SDL_FALSE);
    desktop::leave(view, !remoteEnd);
    if (!pictureShown || remoteEnd) return;
    DWORD owner = 0;
    GetWindowThreadProcessId(view, &owner);
    if (!view || owner != GetCurrentProcessId() || !IsWindowVisible(view) || IsIconic(view)) return;
    report('E');
    // The launcher marks this window once the same picture is ready underneath.
    constexpr wchar_t covered[] = L"ChubbyLight.Covered";
    for (const auto until = GetTickCount64() + 300; !GetPropW(view, covered) && !remoteEnd && GetTickCount64() < until;)
        Sleep(5);
    RemovePropW(view, covered);
}

// True if the viewer has to wait: the other PC may show a stream itself, and then the shortcut means that one. The service
// says so within a moment. Without an answer, or pressed again, the viewer quits by itself.
bool reportEmergencyStop()
{
    static bool asked = false;
    if (std::exchange(asked, true)) {
        report('Z');
        return false;
    }
    if (!report('Q')) return false;
    std::thread([] {
        Sleep(1000);
        if (!staying) quit();
    }).detach();
    return true;
}

int streamDesktop()
{
    const auto request = readRequest();
    auto &prefs = *StreamingPreferences::get();
    const QSslCertificate pin(request["serverCert"].toString().toUtf8());
    if (!validCertificate(pin) || !configure(request, prefs)) return 2;

    tls.setCaCertificates({pin});
    tls.setPeerVerifyMode(QSslSocket::VerifyPeer);
    tls.setSslOption(QSsl::SslOptionDisableSessionSharing, true);
    // The host has no port without encryption. Moonlight only uses that one to see how it reaches the other PC.
    const auto port = quint16(request["httpsPort"].toInt());
    NvHTTP http(NvAddress(request["address"].toString(), port), port, pin, true);
    try {
        NvComputer computer(http, http.getServerInfo(NvHTTP::NVLL_NONE));
        if (computer.pairState != NvComputer::PS_PAIRED || computer.isNvidiaServerSoftware ||
            computer.activeHttpsPort != http.httpsPort() || computer.uuid.isEmpty()) return 3;
        computer.name = request["name"].toString();
        auto apps = http.getAppList();
        for (auto &app : apps) {
            if (app.name == "Desktop" && app.id > 0 && (!computer.currentGameId || computer.currentGameId == app.id))
                return runSession(computer, app, prefs);
        }
    } catch (const std::exception &) {
        return 3;
    }
    return 3;
}
}

// Moonlight keeps one identity for good. A viewer gets a new one from the service for every stream.
IdentityManager::IdentityManager() { }
IdentityManager *IdentityManager::get() { static IdentityManager one; return &one; }
QSslConfiguration IdentityManager::getSslConfig() { return chubby::tls; }
QString IdentityManager::getUniqueId() { return "0123456789ABCDEF"; }

// Moonlight fetches the newest list of controllers from its website at every start. We ship one and stay off the internet.
MappingFetcher::MappingFetcher(QObject *parent) : QObject(parent), m_Nam(nullptr) { }
void MappingFetcher::start() { }
void MappingFetcher::handleMappingListFetched(QNetworkReply *) { }
