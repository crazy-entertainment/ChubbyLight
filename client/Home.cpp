#include "Home.h"
#include "Desktop.h"
#include "Common.h"
#include "Setup.h"
#include "Singularity.h"
#include "Statistics.h"
#include <QJSValue>
#include <QFutureWatcher>
#include <QtConcurrentRun>
#include <QCloseEvent>
#include <QGuiApplication>
#include <QPainter>
#include <QDir>
#include <QJsonDocument>
#include <QJsonObject>
#include <QJsonArray>
#include <QLocalServer>
#include <QLocalSocket>
#include <QQuickImageProvider>
#include <QQuickItem>
#include <QQmlEngine>
#include <QSettings>
#include <QStandardPaths>
#include <QScreen>
#include <QUuid>
#include <QSysInfo>
#include <QCryptographicHash>
#include <QDesktopServices>
#include <QWinEventNotifier>
#include <wtsapi32.h>
#include <dwmapi.h>
#include <windowsx.h>
#include <algorithm>
#include <vector>
#include <memory>

namespace {
const auto trayMessage = WM_APP + 20;
using chubby::dataDir, chubby::preferences, chubby::programFiles, chubby::runtime;
const char *numbers[] = {"resolution", "fps", "bitrate", "previewRefresh", "previewBlur"};

const QString startupKey = QStringLiteral("HKEY_CURRENT_USER\\Software\\Microsoft\\Windows\\CurrentVersion\\Run");
const QString menuKey = QStringLiteral("HKEY_CURRENT_USER\\Software\\Classes\\AllFilesystemObjects\\shell\\ChubbyLight");

QString startupCommand()
{
    return QStringLiteral("\"%1\" --tray").arg(QDir::toNativeSeparators(QCoreApplication::applicationFilePath()));
}

DWORD foregroundProcess()
{
    DWORD process = 0;
    GetWindowThreadProcessId(GetForegroundWindow(), &process);
    return process;
}

// Stay directly behind another window without taking its focus.
void placeBehind(QWindow *window, HWND front)
{
    SetWindowPos(reinterpret_cast<HWND>(window->winId()), front, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE);
}

bool coversMonitor(HWND window, QString &device)
{
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    RECT bounds;
    if (!GetMonitorInfoW(MonitorFromWindow(window, MONITOR_DEFAULTTONEAREST), &info) || !GetWindowRect(window, &bounds)) return false;
    device = QString::fromWCharArray(info.szDevice);
    return EqualRect(&bounds, &info.rcMonitor);
}
}

// Previews from other PCs. Qt loads image data in a URL on its lowest-priority thread, which a busy PC can hold up
// for seconds. Handing them over directly keeps the transition immediate, and lets us forget them just as fast.
class Pictures final : public QQuickImageProvider {
public:
    Pictures() : QQuickImageProvider(Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override
    {
        const auto image = images.value(id);
        if (size) *size = image.size();
        return image;
    }
    QHash<QString, QImage> images;
};

// Shows in Settings what the statistics over a stream will look like.
class StatisticsExample final : public QQuickImageProvider {
public:
    StatisticsExample() : QQuickImageProvider(Image) {}
    QImage requestImage(const QString &id, QSize *size, const QSize &) override
    {
        const auto part = id.split('/');  // As ui/StatisticsPanel.qml puts them together.
        if (part.size() != 13) return {};
        const auto image = chubby::Statistics::example(part[0].toInt(), chubby::Statistics::Show(part[1].toInt()), part[2].toUInt(),
            {QUrl::fromPercentEncoding(part[12].toUtf8()), part[3].toInt(), part[4].toUInt(), part[5].toUInt(), part[6].toInt(),
             part[8].toInt(), part[9].toInt(), part[10].toInt(), part[11].toInt()}, part[7].toDouble());
        if (size) *size = image.size();
        return image;
    }
};

static const auto pictureUrl = QStringLiteral("image://preview/");

static QVariantMap mapOf(const QVariant &value)
{
    return value.metaType() == QMetaType::fromType<QJSValue>() ? value.value<QJSValue>().toVariant().toMap() : value.toMap();
}

bool Home::installed()
{
    wchar_t path[32768];
    const auto length = GetModuleFileNameW(nullptr, path, std::size(path));
    if (!length || length >= std::size(path)) return false;
    const auto dir = QFileInfo(QString::fromWCharArray(path, length)).absolutePath() + "/../";
    return QFileInfo::exists(dir + "Runner.exe") || QFileInfo::exists(dir + "ChubbyService.exe");
}

// Hands parts of the service's status to the page, which calls them by the same names. What isn't in there gets empty. What
// didn't change keeps its objects, or every tile would be built anew.
static void pass(QObject *page, const QJsonObject &status, std::initializer_list<const char *> names)
{
    for (const auto name : names) {
        auto before = page->property(name);
        if (before.metaType() == QMetaType::fromType<QJSValue>()) before = before.value<QJSValue>().toVariant();
        auto now = status[QLatin1String(name)].toVariant();
        if (!before.isNull()) now.convert(before.metaType());
        if (now != before) page->setProperty(name, now);
    }
}

static QString installationId()
{
    return QString::fromLatin1(QCryptographicHash::hash(runtime().toUtf8(), QCryptographicHash::Sha256).toHex());
}

static QString filePipe()
{
    DWORD session = 0;
    ProcessIdToSessionId(GetCurrentProcessId(), &session);
    return "ChubbyLight-files-" + QString::number(session) + "-" + installationId();
}

static bool validRecipient(const QString &id)
{
    return id.size() == 64 && std::all_of(id.cbegin(), id.cend(), [](QChar c) {
        return (c >= '0' && c <= '9') || (c >= 'A' && c <= 'F');
    });
}

static QJsonObject fileOffer(QString path, const QString &to)
{
    path = QDir::fromNativeSeparators(path);
    const bool drive = path.size() >= 3 && path[0].toUpper() >= 'A' && path[0].toUpper() <= 'Z' && path.mid(1, 2) == ":/";
    const auto share = path.indexOf('/', 2);
    const bool unc = path.startsWith("//") && share > 2 && share + 1 < path.size() && path[share + 1] != '/' &&
                     !path.startsWith("//./") && !path.startsWith("//?/");
    if ((!drive && !unc) || path.size() > 32767 || !validRecipient(to)) return {};
    for (const auto c : QStringView(path).mid(drive ? 2 : 0))
        if (c.unicode() < 32 || QStringView(u"<>:\"|?*").contains(c)) return {};
    return {{"path",path},{"to",to}};
}

static QJsonObject fileOffer(const QStringList &args)
{
    if (args.size() == 4 && args[1] == "--file-to") return fileOffer(args[3], args[2]);
    return {};
}

static bool presentFile(QQuickItem *root, const QJsonObject &offer)
{
    QVariant accepted;
    return !offer.isEmpty() && QMetaObject::invokeMethod(root, "offerFiles", Q_RETURN_ARG(QVariant, accepted),
        Q_ARG(QVariant, QStringList{offer["path"].toString()}), Q_ARG(QVariant, offer["to"].toString())) && accepted.toBool();
}

Home::Home(bool trayOnly)
{
    const auto name = QStringLiteral("Local\\ChubbyLight-") + installationId();
    // Explorer starts one process per selected path. Only the launcher's signed-in user may add to the selection.
    const auto offer = fileOffer(QCoreApplication::arguments());
    reopen = CreateEventW(nullptr, FALSE, FALSE, qUtf16Printable(name));
    if (reopen && GetLastError() == ERROR_ALREADY_EXISTS) {
        if (!offer.isEmpty()) {
            QLocalSocket socket;
            const auto pipe = filePipe();
            for (int n = 0; n < 40; ++n) {
                socket.connectToServer(pipe);
                if (socket.waitForConnected(100)) break;
                socket.abort();
                Sleep(50);
            }
            if (socket.write(QJsonDocument(offer).toJson(QJsonDocument::Compact) + '\n') < 0 ||
                !socket.waitForReadyRead(5000) || socket.readAll() != "ok")
                MessageBoxW(nullptr, L"Couldn’t pass this selection to ChubbyLight.", L"ChubbyLight", MB_ICONWARNING);
            socket.disconnectFromServer();
        }
        if (!trayOnly) SetEvent(reopen);
        return;
    }
    if (reopen) {
        auto listener = new QWinEventNotifier(reopen,this);
        connect(listener, &QWinEventNotifier::activated, this, &Home::reveal);
    }
    setTitle("ChubbyLight");
    // Windows still resizes, snaps and shades the window. The page draws the buttons, so they fit the round corner.
    setFlags(Qt::Window | Qt::CustomizeWindowHint | Qt::WindowSystemMenuHint |
             Qt::ExpandedClientAreaHint | Qt::NoTitleBarBackgroundHint);
    setColor(QColor("#101116"));
    setResizeMode(QQuickView::SizeRootObjectToView);
    setMinimumSize({900,640});
    resize(QSize(1280,800).boundedTo(screen()->availableSize()));
    QVariantMap initial{{"localName",QSysInfo::machineHostName()}};
    QSettings startup(startupKey, QSettings::NativeFormat);
    initial["startOnSignIn"] = startup.value("ChubbyLight").toString() == startupCommand();
    QSettings prefs(preferences(), QSettings::IniFormat);
    initial["animationsEnabled"] = prefs.value("animationsEnabled", true).toBool();
    QVariantMap choices;
    for (const auto &key : prefs.childKeys()) choices[key] = prefs.value(key);
    initial["choices"] = choices;
    for (const auto name : numbers) if (prefs.contains(name)) initial[name] = prefs.value(name).toInt();
    initial["playback"] = QJsonDocument::fromJson(prefs.value("playback").toByteArray()).object().toVariantMap();
    initial["presets"] = QJsonDocument::fromJson(prefs.value("monitors").toByteArray()).object().toVariantMap();
    initial["statisticsPictures"] = QStringLiteral("image://statistics/");
    initial["catalog"] = Setup::catalog();
    initial["licenses"] = QUrl::fromLocalFile(runtime() + "/licenses");
    // The service says so as well, but by then the first page is already there.
    initial["hosts"] = QFileInfo::exists(runtime() + "/features/Host/ChubbyHost.exe");
    initial["views"] = QFileInfo::exists(runtime() + "/features/Viewer/Viewer.dll");
    setInitialProperties(initial);
    pictures = new Pictures;
    engine()->addImageProvider("preview", pictures);  // The engine owns it.
    engine()->addImageProvider("statistics", new StatisticsExample);
    setSource(QUrl("qrc:/ui/Home.qml"));
    auto root = rootObject();
    if (!root) return;
    auto attach = [this](QScreen *screen) {
        connect(screen, &QScreen::geometryChanged, this, &Home::updateScreens);
        connect(screen, &QScreen::availableGeometryChanged, this, &Home::lookAround);
        connect(screen, &QScreen::refreshRateChanged, this, &Home::updateScreens);
    };
    for (auto screen : QGuiApplication::screens()) attach(screen);
    updateScreens();
    connect(qGuiApp, &QGuiApplication::screenAdded, this, [this,attach](QScreen *screen) {
        attach(screen);
        updateScreens();
    });
    connect(qGuiApp, &QGuiApplication::screenRemoved, this, &Home::updateScreens);
    connect(this, &QWindow::screenChanged, this, [this](QScreen *screen) {
        rootObject()->setProperty("here", screen ? chubby::monitorAt(screen->geometry().topLeft()) : QString());
    });
    connect(root, SIGNAL(connectRequested(QVariant)), this, SLOT(connectRequested(QVariant)));
    connect(root, SIGNAL(previewRequested(QString,bool,QString)), this, SLOT(previewRequested(QString,bool,QString)));
    connect(root, SIGNAL(wakeRequested(QString)), this, SLOT(wakeRequested(QString)));
    connect(root, SIGNAL(networkRequested()), this, SLOT(networkRequested()));
    connect(root, SIGNAL(startupRequested(bool)), this, SLOT(startupRequested(bool)));
    connect(root, SIGNAL(pauseRequested(bool)), this, SLOT(pauseRequested(bool)));
    connect(root, SIGNAL(hostingRequested(int)), this, SLOT(pauseHosting(int)));
    connect(root, SIGNAL(previewModeRequested(QString)), this, SLOT(previewModeRequested(QString)));
    connect(root, SIGNAL(ruleRequested(QString,QString,QString)), this, SLOT(ruleRequested(QString,QString,QString)));
    connect(root, SIGNAL(answerRequested(QString,QString,bool,bool,QString)), this, SLOT(answerRequested(QString,QString,bool,bool,QString)));
    connect(root, SIGNAL(joinRequested(bool)), this, SLOT(joinRequested(bool)));
    connect(root, SIGNAL(hiveRequested(QVariant)), this, SLOT(hiveRequested(QVariant)), Qt::QueuedConnection);
    connect(root, SIGNAL(welcomeRequested(QVariant)), this, SLOT(welcomeRequested(QVariant)));
    connect(root, SIGNAL(guestAnswered(QString,bool)), this, SLOT(answerGuest(QString,bool)));
    connect(&welcome, &Welcome::ready, this, [root](const QVariantMap &shown) { root->setProperty("welcome",shown); });
    connect(&welcome, &Welcome::served, this, [this](int port) { send({{"op","welcome"},{"page",port}}); });
    connect(root, SIGNAL(featuresRequested(QVariant)), this, SLOT(changeFeatures(QVariant)));
    connect(root, SIGNAL(featuresExported()), this, SLOT(exportFeatures()));
    connect(root, SIGNAL(componentsRequested(QString,int,bool)), this, SLOT(fetchComponents(QString,int,bool)));
    // What it prepared the last time. Setup may still use it, and then it stays until the next start.
    QDir(Setup::handover()).removeRecursively();
    connect(root, SIGNAL(credentialSubmitted(QString)), this, SLOT(credentialSubmitted(QString)));
    connect(root, SIGNAL(disconnectRequested()), this, SLOT(disconnectRequested()));
    connect(root, SIGNAL(featureAllowed(QString,QString,bool)), this, SLOT(allowFeature(QString,QString,bool)));
    connect(root, SIGNAL(featureStopped(QString,bool)), this, SLOT(stopFeature(QString,bool)));
    connect(root, SIGNAL(featureReceive(QString,QString,int)), this, SLOT(receiveFeature(QString,QString,int)));
    connect(root, SIGNAL(featureRequested(QString,QString)), this, SLOT(runFeature(QString,QString)));
    connect(root, SIGNAL(listSpeakers()), this, SLOT(listSpeakers()));
    connect(root, SIGNAL(chooseSpeaker(QString)), this, SLOT(chooseSpeaker(QString)));
    root->setProperty("speaker", chubby::streamSpeaker());
    connect(root, SIGNAL(featureSession(QString,QString,bool)), this, SLOT(featureSession(QString,QString,bool)));
    // Apply each click immediately. Coalesce disk writes when comparing notification styles.
    saveChoices.setSingleShot(true);
    saveChoices.setInterval(250);
    connect(root, SIGNAL(choicesChanged()), &saveChoices, SLOT(start()));
    connect(&saveChoices, &QTimer::timeout, this, &Home::saveSettings);
    connect(root, SIGNAL(lookAround()), this, SLOT(lookAround()));
    connect(root, SIGNAL(revealRequested()), this, SLOT(reveal()));
    connect(root, SIGNAL(showViewer(QString)), this, SLOT(showViewer(QString)));
    connect(root, SIGNAL(disconnectViewer(QString)), this, SLOT(disconnectViewer(QString)));
    connect(root, SIGNAL(stopAllRequested()), this, SLOT(stopAllRequested()));
    connect(root, SIGNAL(stopSharingRequested()), this, SLOT(stopSharingRequested()));
    connect(root, SIGNAL(closeRequested()), this, SLOT(hideWindow()));
    connect(root, SIGNAL(hostOptionsRequested(QVariant)), this, SLOT(hostOptionsRequested(QVariant)));
    connect(root, SIGNAL(previewsChanged()), this, SLOT(dropPictures()));
    connect(root, SIGNAL(snapshotsChanged()), this, SLOT(dropPictures()));
    connect(root, SIGNAL(stagePicturesChanged()), this, SLOT(dropPictures()));
    connect(root, SIGNAL(ownPictureChanged()), this, SLOT(dropPictures()));
    connect(root, SIGNAL(ownPictureRequested()), this, SLOT(ownPictureRequested()));
    if (auto ribbon = layer("ribbon")) {
        connect(ribbon, &QWindow::visibleChanged, this, &Home::orderRibbon, Qt::QueuedConnection);
        connect(ribbon, SIGNAL(aheadChanged()), this, SLOT(orderRibbon()), Qt::QueuedConnection);
    }
    if (auto dimmer = layer("dimmer")) connect(dimmer, &QWindow::visibleChanged, this, &Home::orderDimmer, Qt::QueuedConnection);
    departure.setInterval(10);
    connect(&departure, &QTimer::timeout, this, &Home::finishReturn);

    tray.cbSize = sizeof(tray);
    tray.hWnd = reinterpret_cast<HWND>(winId());
    shapeWindow();
    WTSRegisterSessionNotification(tray.hWnd, NOTIFY_FOR_THIS_SESSION);
    tray.uID = 1;
    tray.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE;
    tray.uCallbackMessage = trayMessage;
    tray.hIcon = static_cast<HICON>(LoadImageW(GetModuleHandleW(nullptr), L"IDI_ICON1", IMAGE_ICON,
                                                GetSystemMetrics(SM_CXSMICON), GetSystemMetrics(SM_CYSMICON), 0));
    wcscpy_s(tray.szTip, L"ChubbyLight");
    trayReady = Shell_NotifyIconW(NIM_ADD, &tray);
    if (trayReady) QGuiApplication::setQuitOnLastWindowClosed(false);

    service.setProgram(runtime() + "/ChubbyService.exe");
    service.setArguments({"run", dataDir() + "/device"});
    connect(&service, &QProcess::errorOccurred, this, [this,root](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            poll.stop();
            root->setProperty("errorText",tr("ChubbyLight can’t start its service. Open your ChubbyLight.exe again to repair it."));
        }
    });
    service.setWorkingDirectory(runtime());
    connect(&service, &QProcess::readyReadStandardOutput, this, &Home::readStatus);
    connect(&service, &QProcess::started, this, [this,root] {
        poll.setInterval(500);
        send({{"op","watch"}});
        sendAndRefresh({{"op","startup"},{"enabled",root->property("startOnSignIn").toBool()}});
    });
    connect(&service, &QProcess::finished, this, [this,root](int code) {
        root->setProperty("serviceReady",false);
        root->setProperty("interrupted",false);
        poll.setInterval(5000);
        const bool reveal = playing && !cancelledToTray && !isVisible();
        updateShortcut(false);
        playing = requested = false;
        root->setProperty("watching",QString());
        root->setProperty("busy",false);
        root->setProperty("presented",false);
        if (reveal) restore();
        welcome.close();
        if (!guest.isEmpty()) root->setProperty("welcome",QVariantMap{{"failed","page"}});
        pass(root, {}, {"computers","hive","welcomed","knocking","incoming","streams","viewers","challenge","joining","retryJoin"});
        attempt.clear();
        output.clear();
        root->setProperty("failure",QVariant());
        // service_unavailable in service/windows_service.h.
        root->setProperty("errorText",code == 3
            ? tr("ChubbyLight’s Windows service isn’t answering. Trying again. If another Windows user set ChubbyLight up on this PC, only they can use it. Otherwise restart this PC.")
            : tr("Check your network and close any other copy of ChubbyLight."));
    });
    connect(&poll, &QTimer::timeout, this, [this] {
        if (service.state() == QProcess::NotRunning) service.start();
        else if (!service.bytesToWrite()) send({{"op","status"}});
    });
    poll.start(500);
    QTimer::singleShot(1500, this, &Home::warmUp);
    service.start();
    if (!trayOnly || !trayReady) show();
}

void Home::closeSessions()
{
    for (auto *session : std::as_const(sessions)) {
        session->disconnect(this);
        session->closeWriteChannel();
        session->waitForFinished(2000);
    }
    sessions.clear();
}

Home::~Home()
{
    poll.stop();
    if (auto listener = findChild<QWinEventNotifier *>()) listener->setEnabled(false);
    saveSettings();
    updateShortcut(false);
    if (tray.hWnd) WTSUnRegisterSessionNotification(tray.hWnd);
    if (trayReady) Shell_NotifyIconW(NIM_DELETE,&tray);
    if (tray.hIcon) DestroyIcon(tray.hIcon);
    closeSessions();
    service.disconnect(this);
    service.closeWriteChannel();
    if (service.state() != QProcess::NotRunning) service.waitForFinished(12000);
    if (reopen) CloseHandle(reopen);
}

// Windows only animates and snaps a window that says it has these buttons. Its border is light by default.
void Home::shapeWindow()
{
    const auto style = GetWindowLongPtrW(tray.hWnd, GWL_STYLE);
    SetWindowLongPtrW(tray.hWnd, GWL_STYLE, style | WS_MINIMIZEBOX | WS_MAXIMIZEBOX | WS_THICKFRAME);
    const COLORREF border = RGB(0x30, 0x31, 0x3d), frame = RGB(0x10, 0x11, 0x16);
    const BOOL dark = TRUE;
    DwmSetWindowAttribute(tray.hWnd, DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof(dark));
    DwmSetWindowAttribute(tray.hWnd, DWMWA_BORDER_COLOR, &border, sizeof(border));
    DwmSetWindowAttribute(tray.hWnd, DWMWA_CAPTION_COLOR, &frame, sizeof(frame));
}

// Qt exposes the current desktop size. The display's preferred mode comes from
// the target, even when Windows uses a lower mode or scales the desktop.
static QMap<QString, QSize> preferredModes()
{
    QMap<QString, QSize> result;
    UINT32 count = 0, modes = 0;
    if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &count, &modes) != ERROR_SUCCESS) return result;
    std::vector<DISPLAYCONFIG_PATH_INFO> paths(count);
    std::vector<DISPLAYCONFIG_MODE_INFO> info(modes);
    if (QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &count, paths.data(), &modes, info.data(), nullptr) != ERROR_SUCCESS)
        return result;
    for (UINT32 i = 0; i < count; ++i) {
        const auto &path = paths[i];
        DISPLAYCONFIG_SOURCE_DEVICE_NAME source{};
        source.header = {DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME, sizeof(source), path.sourceInfo.adapterId, path.sourceInfo.id};
        DISPLAYCONFIG_TARGET_PREFERRED_MODE mode{};
        mode.header = {DISPLAYCONFIG_DEVICE_INFO_GET_TARGET_PREFERRED_MODE, sizeof(mode), path.targetInfo.adapterId, path.targetInfo.id};
        if (DisplayConfigGetDeviceInfo(&source.header) != ERROR_SUCCESS || DisplayConfigGetDeviceInfo(&mode.header) != ERROR_SUCCESS)
            continue;
        QSize size(int(mode.width), int(mode.height));
        if (path.targetInfo.rotation == DISPLAYCONFIG_ROTATION_ROTATE90 || path.targetInfo.rotation == DISPLAYCONFIG_ROTATION_ROTATE270)
            size.transpose();
        const auto name = QString::fromWCharArray(source.viewGdiDeviceName);
        // A mirrored desktop may span panels with different native sizes.
        result[name] = result.contains(name) && result.value(name) != size ? QSize() : size;
    }
    return result;
}

// A stream scales into the Windows desktop. A faster mode at a different
// desktop size would require switching modes, which the viewer never does.
static void addRefreshRates(const QString &device, QVariantMap &display)
{
    const auto name = reinterpret_cast<LPCWSTR>(device.utf16());
    DEVMODEW active{};
    active.dmSize = sizeof(active);
    if (!EnumDisplaySettingsW(name, ENUM_CURRENT_SETTINGS, &active) || active.dmDisplayFrequency <= 1 ||
        (active.dmDisplayFlags & DM_INTERLACED)) return;
    display.insert("refreshHz", int(active.dmDisplayFrequency));
    DWORD maximum = 0;
    DEVMODEW mode{};
    mode.dmSize = sizeof(mode);
    for (DWORD i = 0; EnumDisplaySettingsW(name, i, &mode); ++i) {
        if (mode.dmPelsWidth == active.dmPelsWidth && mode.dmPelsHeight == active.dmPelsHeight &&
            mode.dmBitsPerPel == active.dmBitsPerPel && !(mode.dmDisplayFlags & DM_INTERLACED))
            maximum = qMax(maximum, mode.dmDisplayFrequency);
    }
    if (maximum >= active.dmDisplayFrequency) display.insert("maxHz", int(maximum));
}

void Home::updateScreens()
{
    const auto native = preferredModes();
    QVariantList screens;
    for (auto monitor : QGuiApplication::screens()) {
        const auto device = chubby::monitorAt(monitor->geometry().topLeft());
        if (device.isEmpty()) continue;
        // DISPLAY numbers can change. Persist quality by monitor interface, never enumeration order.
        const auto id = chubby::monitorId(device);
        if (id.isEmpty() && !monitor->property("sessionId").isValid())
            monitor->setProperty("sessionId", "session-" + QUuid::createUuid().toString(QUuid::WithoutBraces));
        const auto key = id.isEmpty() ? monitor->property("sessionId").toString() : id;
        int number = device.section("DISPLAY", -1).toInt();
        if (!number) number = int(screens.size()) + 1;
        const auto title = monitor->model().isEmpty() ? tr("Monitor %1").arg(number) : monitor->model();
        MONITORINFO info{sizeof(info)};
        const auto origin = monitor->geometry().topLeft();
        GetMonitorInfoW(MonitorFromPoint({origin.x(), origin.y()}, MONITOR_DEFAULTTONEAREST), &info);
        const auto &bounds = info.rcMonitor;
        // Windows arranges physical pixels. Qt places windows in its own scaled area.
        QVariantMap display{{"device",device}, {"key",key}, {"route",id.isEmpty() ? device : id},
                                   {"nativeWidth",native.value(device).width()}, {"nativeHeight",native.value(device).height()},
                                   {"title",title}, {"number",number}, {"primary",bool(info.dwFlags & MONITORINFOF_PRIMARY)},
                                   {"bounds",QRectF(bounds.left, bounds.top, bounds.right - bounds.left, bounds.bottom - bounds.top)},
                                   {"area",QRectF(monitor->geometry())}};
        addRefreshRates(device, display);
        screens.append(display);
    }
    if (rootObject()->property("displays").toList() != screens) rootObject()->setProperty("displays",screens);
    rootObject()->setProperty("here",screen() ? chubby::monitorAt(screen()->geometry().topLeft()) : QString());
}

void Home::saveSettings()
{
    saveChoices.stop();
    if (!rootObject()) return;
    QSettings prefs(preferences(), QSettings::IniFormat);
    prefs.setValue("animationsEnabled",rootObject()->property("animationsEnabled"));
    const auto choices = mapOf(rootObject()->property("savedChoices"));
    for (auto item = choices.cbegin(); item != choices.cend(); ++item) prefs.setValue(item.key(),item.value());
    for (const auto name : numbers) prefs.setValue(name,rootObject()->property(name));
    prefs.setValue("playback",rootObject()->property("savedPlayback").toString().toUtf8());
    prefs.setValue("monitors",rootObject()->property("savedPresets").toString().toUtf8());
}

void Home::send(const QJsonObject &command)
{
    if (service.state() == QProcess::Running)
        service.write(QJsonDocument(command).toJson(QJsonDocument::Compact) + '\n');
}

void Home::sendAndRefresh(const QJsonObject &command)
{
    send(command);
    send({{"op","status"}});
}

void Home::connectRequested(QVariant value)
{
    saveSettings();
    if (service.state() != QProcess::Running) return;
    stopped = playing = false;
    rootObject()->setProperty("presented",false);
    sessionId.clear();
    requested = true;
    updateShortcut(true);
    rootObject()->setProperty("busy",true);
    auto request = QJsonObject::fromVariantMap(mapOf(value));
    keepStreaming = request.take("keepStreaming").toBool();
    request.insert("op","connect");
    sendAndRefresh(request);
}

void Home::previewRequested(QString id, bool all, QString screen)
{
    send({{"op","preview"},{"id",id},{"all",all},{"screen",screen}});
}

// Windows shows whether the network is public or private there, and lets the user change it.
void Home::networkRequested()
{
    QDesktopServices::openUrl(QUrl("ms-settings:network-status"));
}

void Home::wakeRequested(QString id)
{
    sendAndRefresh({{"op","wake"},{"id",id}});
}

void Home::startupRequested(bool enabled)
{
    QSettings startup(startupKey, QSettings::NativeFormat);
    const auto command = startupCommand();
    const auto existing = startup.value("ChubbyLight");
    if (existing.isNull() || existing.toString() == command) {
        if (enabled) startup.setValue("ChubbyLight", command);
        else startup.remove("ChubbyLight");
        startup.sync();
    }
    const bool registered = startup.value("ChubbyLight").toString() == command;
    if (startup.status() != QSettings::NoError || registered != enabled) {
        commandError = tr("Can’t change startup. Check ChubbyLight in Windows startup apps.");
        rootObject()->setProperty("errorText",commandError);
    } else {
        commandError.clear();
        rootObject()->setProperty("startOnSignIn",registered);
        // The service starts with Windows too, so this PC can be reached before anyone signs in.
        send({{"op","startup"},{"enabled",registered}});
    }
}

void Home::pauseRequested(bool enabled)
{
    sendAndRefresh({{"op","pause"},{"enabled",enabled}});
}

// A feature brings its page along as data in its own file. The service checked that file and keeps it from changing.
void Home::showFeatures(const QVariantMap &files)
{
    for (auto item = files.cbegin(); item != files.cend(); ++item) {
        if (features.contains(item.key())) continue;
        features.insert(item.key(), item.value());
        // A page can need libraries of its own. They lie in a folder with the name of the feature.
        const auto own = runtime() + "/features/" + item.key();
        if (QFileInfo::exists(own)) {
            engine()->addImportPath(own + "/qml");
            QCoreApplication::addLibraryPath(own);
            for (const auto &library : QDir(own).entryInfoList({"*.dll"}, QDir::Files))
                LoadLibraryExW(qUtf16Printable(QDir::toNativeSeparators(library.absoluteFilePath())), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
        }
        const auto file = runtime() + "/features/" + item.value().toString();
        const auto module = LoadLibraryExW(qUtf16Printable(QDir::toNativeSeparators(file)), nullptr,
                                           LOAD_LIBRARY_AS_DATAFILE | LOAD_LIBRARY_AS_IMAGE_RESOURCE);
        const auto found = module ? FindResourceW(module, L"PAGE", RT_RCDATA) : nullptr;
        if (found) {
            const auto text = QString::fromUtf8(static_cast<const char *>(LockResource(LoadResource(module, found))),
                                                SizeofResource(module, found));
            QMetaObject::invokeMethod(rootObject(), "addFeature", Q_ARG(QVariant, item.key()), Q_ARG(QVariant, text));
        }
        if (module) FreeLibrary(module);
    }
    if (featuresLoaded) return;
    featuresLoaded = true;
    connect(rootObject(), SIGNAL(fileMenuChanged()), this, SLOT(updateFileMenu()));
    connect(rootObject(), SIGNAL(fileRecipientsChanged()), this, SLOT(updateFileMenu()));
    updateFileMenu();
    if (fileServer && fileServer->isListening()) presentFile(rootObject(), fileOffer(QCoreApplication::arguments()));
}

// Explorer reads submenu icons from disk. Reuse the same icon for every online device.
static QString onlineIcon()
{
    const auto path = dataDir() + "/online.ico";
    if (!QFileInfo::exists(path)) {
        QImage dot(32, 32, QImage::Format_ARGB32);
        dot.fill(Qt::transparent);
        QPainter painter(&dot);
        painter.setRenderHint(QPainter::Antialiasing);
        painter.setPen(Qt::NoPen);
        painter.setBrush(QColor(33, 190, 117));
        painter.drawEllipse(6, 6, 20, 20);
        painter.end();
        if (!dot.save(path, "ICO")) return {};
    }
    return QDir::toNativeSeparators(path);
}

void Home::updateFileMenu()
{
    const auto title = rootObject()->property("fileMenu").toString();
    if (title.isEmpty()) {
        if (fileServer) fileServer->close();
    } else if (!fileServer) {
        fileServer = new QLocalServer(this);
        fileServer->setSocketOptions(QLocalServer::UserAccessOption);
        connect(fileServer, &QLocalServer::newConnection, this, [this] {
            while (auto socket = fileServer->nextPendingConnection()) {
                socket->setReadBufferSize(128 * 1024);
                connect(socket, &QLocalSocket::disconnected, socket, &QObject::deleteLater);
                QTimer::singleShot(5000, socket, &QObject::deleteLater);
                const auto receive = [this,socket] {
                    if (!socket->canReadLine()) return;
                    auto line = socket->readLine();
                    line.chop(1);
                    const auto proposal = QJsonDocument::fromJson(line).object();
                    const auto offer = fileOffer(proposal["path"].toString(), proposal["to"].toString());
                    if (fileServer->isListening() && presentFile(rootObject(), offer)) socket->write("ok");
                    socket->disconnectFromServer();
                };
                connect(socket, &QLocalSocket::readyRead, socket, receive);
                receive();
            }
        });
    }
    if (!title.isEmpty() && !fileServer->isListening() && !fileServer->listen(filePipe())) {
        commandError = tr("Couldn’t receive selections from File Explorer.");
        rootObject()->setProperty("errorText", commandError);
        return;
    }
    if (QDir(runtime()) != QDir(programFiles() + "/ChubbyLight/current")) return;
    if (title.isEmpty()) {
        const auto removed = RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\AllFilesystemObjects\\shell\\ChubbyLight");
        if (removed != ERROR_SUCCESS && removed != ERROR_FILE_NOT_FOUND && removed != ERROR_PATH_NOT_FOUND)
            commandError = tr("Couldn’t remove the File Explorer menu.");
    } else {
        QSettings menu(menuKey, QSettings::NativeFormat);
        const auto exe = QDir::toNativeSeparators(QCoreApplication::applicationFilePath());
        menu.setValue("MUIVerb", title);
        menu.setValue("Icon", "\"" + exe + "\"");
        menu.setValue("MultiSelectModel", "Player");
        menu.setValue("SubCommands", QStringLiteral(""));
        menu.remove("command");
        menu.beginGroup("shell");
        auto obsolete = menu.childGroups();
        menu.endGroup();
        const auto dot = onlineIcon();
        const auto recipients = QJsonDocument::fromJson(rootObject()->property("fileRecipients").toString().toUtf8()).array();
        for (qsizetype n = 0; n < recipients.size(); ++n) {
            const auto recipient = recipients.at(n).toObject();
            const auto id = recipient["id"].toString();
            auto label = recipient["name"].toString().simplified().left(128);
            if (!validRecipient(id) || label.isEmpty()) continue;
            // An at-sign at the start of a shell verb is treated as a resource reference.
            if (label.startsWith('@')) label.prepend(QChar(0x00a0));
            label.replace("&", "&&");
            const auto key = "shell/" + QString::number(n).rightJustified(6, '0') + "-" + id;
            obsolete.removeAll(key.mid(6));
            menu.setValue(key + "/MUIVerb", label);
            if (recipient["online"].toBool() && !dot.isEmpty()) menu.setValue(key + "/Icon", dot);
            else menu.remove(key + "/Icon");
            menu.setValue(key + "/MultiSelectModel", "Player");
            menu.setValue(key + "/command/Default", "\"" + exe + "\" --file-to " + id + " \"%1\"");
        }
        for (const auto &key : obsolete) menu.remove("shell/" + key);
        menu.sync();
        if (menu.status() != QSettings::NoError) commandError = tr("Couldn’t update the File Explorer menu.");
    }
}

void Home::allowFeature(QString id, QString name, bool enabled)
{
    sendAndRefresh({{"op","allowFeature"},{"id",id},{"feature",name},{"enabled",enabled}});
}

void Home::receiveFeature(QString id, QString name, int mask)
{
    sendAndRefresh({{"op","receiveFeature"},{"feature",name},{"id",id},{"mask",mask}});
}

void Home::stopFeature(QString name, bool stopped)
{
    sendAndRefresh({{"op","stopFeature"},{"feature",name},{"enabled",stopped}});
}

void Home::chooseSpeaker(QString name)
{
    if (!name.isEmpty() && !speakerNames.contains(name)) return;
    QSettings(preferences(), QSettings::IniFormat).setValue("streamSpeaker", name);
    rootObject()->setProperty("speaker", name);
}

void Home::listSpeakers()
{
    if (rootObject()->property("loadingSpeakers").toBool()) return;
    rootObject()->setProperty("loadingSpeakers", true);
    auto *listing = new QFutureWatcher<QStringList>(this);
    connect(listing, &QFutureWatcher<QStringList>::finished, this, [this, listing] {
        speakerNames = listing->result();
        rootObject()->setProperty("speakers", speakerNames);
        rootObject()->setProperty("loadingSpeakers", false);
        listing->deleteLater();
    });
    listing->setFuture(QtConcurrent::run([] {
        // Only the viewer knows them under the names it needs.
        QProcess viewer;
        viewer.start(QCoreApplication::applicationFilePath(), {"--speakers"});
        if (!viewer.waitForFinished(15000) || viewer.exitCode()) return QStringList();
        return QString::fromUtf8(viewer.readAllStandardOutput()).split('\n', Qt::SkipEmptyParts);
    }));
}

void Home::runFeature(QString name, QString argument)
{
    if (!features.contains(name)) return;
    auto program = new QProcess(this);
    connect(program, &QProcess::errorOccurred, this, [this, program, name, argument](QProcess::ProcessError error) {
        if (error != QProcess::FailedToStart) return;
        rootObject()->setProperty("errorText", tr("Couldn’t start %1.").arg(name));
        QMetaObject::invokeMethod(rootObject(), "featureDone", Q_ARG(QVariant, name), Q_ARG(QVariant, QString()), Q_ARG(QVariant, argument));
        program->deleteLater();
    });
    connect(program, &QProcess::finished, this, [this, program, name, argument] {
        QMetaObject::invokeMethod(rootObject(), "featureDone", Q_ARG(QVariant, name),
                                  Q_ARG(QVariant, QString::fromUtf8(program->readAllStandardOutput()).trimmed()), Q_ARG(QVariant, argument));
        program->deleteLater();
    });
    program->start(runtime() + "/features/" + features[name].toString(), {argument});
}

// A feature can report progress until the page accepts or cancels. Closing stdin is cancellation.
void Home::featureSession(QString name, QString start, bool sendResult)
{
    if (start.isEmpty()) {
        if (auto *program = sessions.value(name)) {
            if (sendResult) program->write("send\n");
            program->closeWriteChannel();
        }
        return;
    }
    if (!features.contains(name) || sessions.contains(name)) return;
    auto *program = new QProcess(this);
    sessions.insert(name, program);
    const auto event = [this, name](const QString &line) {
        QMetaObject::invokeMethod(rootObject(), "featureEvent", Q_ARG(QVariant, name), Q_ARG(QVariant, line));
    };
    const auto read = [program, event] {
        while (program->canReadLine()) event(QString::fromUtf8(program->readLine()).trimmed());
    };
    const auto finish = [this, name, program, event, read] {
        read();
        sessions.remove(name);
        program->deleteLater();
        event(QStringLiteral(""));
    };
    connect(program, &QProcess::readyReadStandardOutput, this, read);
    connect(program, &QProcess::finished, this, finish);
    connect(program, &QProcess::errorOccurred, this, [finish](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) finish();
    });
    program->start(runtime() + "/features/" + features[name].toString(), {"--session", start});
}

void Home::previewModeRequested(QString mode)
{
    send({{"op","previewMode"},{"mode",mode}});
}

void Home::pauseHosting(int hours)
{
    sendAndRefresh({{"op","pauseHosting"},{"hours",hours}});
}

void Home::ruleRequested(QString id, QString rule, QString password)
{
    sendAndRefresh({{"op","setRule"},{"id",id},{"rule",rule},{"password",password}});
}

void Home::answerRequested(QString id, QString certificate, bool allow, bool joining, QString password)
{
    sendAndRefresh({{"op","answer"},{"id",id},{"certificate",certificate},{"allow",allow},{"joining",joining},{"password",password}});
}

void Home::joinRequested(bool retry)
{
    sendAndRefresh({{"op",retry ? "retryJoin" : "cancelJoin"},{"attempt",attempt}});
}

void Home::hiveRequested(QVariant value)
{
    const auto command = QJsonObject::fromVariantMap(mapOf(value));
    const auto op = command.value("op").toString();
    if (service.state() != QProcess::Running || exporting || !output.isEmpty()) return;
    if (op == "copy" || op == "replace") {
        output = Setup::chooseOutput(this);
        if (output.isEmpty()) return;
        if (QFileInfo::exists(output) || service.state() != QProcess::Running) {
            output.clear();
            commandError = tr("Check the connection and choose a new file name.");
            return;
        }
    }
    sendAndRefresh({{"op","manage"},{"command",command}});
}

void Home::exportFile(const QJsonObject &response)
{
    if (output.isEmpty()) return;
    const auto ticket = response.value("ticket").toString();
    const auto revision = response.value("revision").toString();
    // Each PC chooses its features when it opens the file, so there are none in it.
    pack(std::exchange(output, QString()), "0", response.value("invitation").toString().toUtf8(), [this,ticket,revision](bool good) {
        if (!good) commandError = tr("Couldn’t create the installer. The previous invitation still works.");
        else if (!ticket.isEmpty()) {
            QJsonObject command{{"op","published"},{"revision",revision},{"ticket",ticket}};
            sendAndRefresh({{"op","manage"},{"command",command}});
        }
    });
}

void Home::pack(const QString &file, const QString &mask, const QByteArray &invitation, std::function<void(bool)> done)
{
    exporting = true;
    rootObject()->setProperty("exporting",true);
    auto watcher = new QFutureWatcher<bool>(this);
    connect(watcher, &QFutureWatcher<bool>::finished, this, [this,watcher,done] {
        exporting = false;
        rootObject()->setProperty("exporting",false);
        done(watcher->result());
        watcher->deleteLater();
    });
    watcher->setFuture(QtConcurrent::run([file, mask, invitation] { return Welcome::pack(mask, file, invitation); }));
}

static QString installedMask(QObject *root)
{
    return QString::number(mapOf(root->property("version")).value("features").toInt());
}

// For PCs without internet, with everything that this one has.
void Home::exportFeatures()
{
    if (exporting) return;
    const auto file = Setup::chooseOutput(this, "ChubbyLight-features.exe");
    if (file.isEmpty()) return;
    pack(file, installedMask(rootObject()), {}, [this,file](bool good) {
        if (good) return notifyTray(tr("Saved %1.").arg(QFileInfo(file).fileName()));
        commandError = tr("Couldn’t save the features. Choose a new file name and check the free space.");
        rootObject()->setProperty("errorText",commandError);
    });
}

// Our releases have every feature of a version. Someone can also pick a file that does.
void Home::fetchComponents(QString list, int mask, bool choose)
{
    const auto file = choose ? Setup::chooseInput(this) : QString();
    if (choose && file.isEmpty()) return;
    // It goes with everything else in there if this ends in the middle of it.
    if (!QDir().mkpath(Setup::handover())) return;
    components = std::make_unique<Components>(runtime() + "/Runner.exe",Setup::handover());
    components->add(file);
    if (!choose) for (const auto &address : Components::releases(list)) components->add(address);
    connect(components.get(), &Components::finished, this, [this,list,mask,choose](QVariantMap result) {
        if (result.isEmpty()) result["file"] = components->result();
        result.insert({{"list",list}, {"features",mask}, {"chosen",choose}});
        rootObject()->setProperty("components",result);
    });
    components->collect(mask,list);
}

// Setup goes on from here: it shows what will happen, gets what is missing and asks Windows. It can't run from the folder it replaces, so it gets a
// copy of this version.
void Home::changeFeatures(QVariant value)
{
    if (exporting) return;
    const auto change = QJsonDocument(QJsonObject::fromVariantMap(mapOf(value))).toJson(QJsonDocument::Compact);
    const auto file = Setup::handover() + "/ChubbyLight.exe";
    QDir(Setup::handover()).removeRecursively();
    if (!QDir().mkpath(Setup::handover())) return;
    rootObject()->setProperty("preparing",true);
    pack(file, installedMask(rootObject()), {}, [this,file,change](bool good) {
        rootObject()->setProperty("preparing",false);
        QProcess setup;
        auto environment = QProcessEnvironment::systemEnvironment();
        environment.insert("CHUBBYLIGHT_CHANGE", QString::fromUtf8(change));
        setup.setProcessEnvironment(environment);
        setup.setProgram(file);
        setup.setWorkingDirectory(Setup::handover());
        if (good && setup.startDetached()) return;
        commandError = tr("Couldn’t prepare the change. Check the free space on this PC.");
        rootObject()->setProperty("errorText",commandError);
    });
}

// Without a kind of device the page is closed again.
void Home::welcomeRequested(QVariant value)
{
    const auto request = mapOf(value);
    guest = request.value("guest").toString();
    welcome.close();
    rootObject()->setProperty("welcome",QVariantMap());
    if (guest.isEmpty()) return send({{"op","welcome"}});
    sendAndRefresh({{"op","welcome"},{"phone",guest == "phone"},{"command",QJsonObject{{"op","copy"},{"revision",request.value("revision").toString()},{"password",request.value("password").toString()}}}});
}

void Home::answerGuest(QString id, bool yes)
{
    sendAndRefresh({{"op","welcome"},{"guest",id},{"yes",yes}});
}

void Home::credentialSubmitted(QString value)
{
    send({{"op","credential"},{"attempt",attempt},{"challenge",rootObject()->property("challenge").toString()},
          {"value",value}});
}

void Home::showViewer(QString session)
{
    send({{"op","showViewer"},{"session",session}});
}

void Home::disconnectViewer(QString session)
{
    returnFrom(session);
    sendAndRefresh({{"op","disconnect"},{"session",session}});
}

void Home::disconnectRequested()
{
    stopped = true;
    rootObject()->setProperty("interrupted",false);
    if (!sessionId.isEmpty()) disconnectViewer(sessionId);
}

void Home::stopSharingRequested()
{
    send({{"op","stopSharing"}});
}

void Home::stopAllRequested()
{
    stopped = true;
    requested = false;
    rootObject()->setProperty("interrupted",false);
    returnFrom({});
    send({{"op","disconnectAll"}});
}

void Home::updateShortcut(bool needed)
{
    if (!needed) {
        if (shortcutRegistered) UnregisterHotKey(tray.hWnd,1);
        shortcutRegistered = shortcutUnavailable = false;
        return;
    }
    if (shortcutRegistered) return;
    shortcutRegistered = RegisterHotKey(tray.hWnd, 1, MOD_CONTROL | MOD_SHIFT | MOD_ALT | MOD_NOREPEAT, 'Q');
    if (!shortcutRegistered && !shortcutUnavailable && trayReady) {
        notifyTray(tr("Ctrl+Shift+Alt+Q is unavailable. Use Disconnect all in the tray menu."));
    }
    shortcutUnavailable = !shortcutRegistered;
}

void Home::notifyTray(const QString &text)
{
    auto notice = tray;
    notice.uFlags = NIF_INFO;
    wcscpy_s(notice.szInfoTitle, L"ChubbyLight");
    wcsncpy_s(notice.szInfo, qUtf16Printable(text), _TRUNCATE);
    Shell_NotifyIconW(NIM_MODIFY, &notice);
}

void Home::lookAround()
{
    QRectF place, room = QGuiApplication::primaryScreen()->availableGeometry();
    RECT icon;
    const NOTIFYICONIDENTIFIER ours{sizeof(ours), tray.hWnd, tray.uID, {}};
    if (trayReady && SUCCEEDED(Shell_NotifyIconGetRect(&ours, &icon))) for (const auto screen : QGuiApplication::screens()) {
        // Qt keeps the corner of a screen as Windows has it and scales what is in it.
        const auto area = screen->geometry();
        const auto scale = screen->devicePixelRatio();
        const QRectF there((icon.left - area.x()) / scale + area.x(), (icon.top - area.y()) / scale + area.y(), (icon.right - icon.left) / scale, (icon.bottom - icon.top) / scale);
        if (!QRectF(area).contains(there.center())) continue;
        place = there;
        room = screen->availableGeometry();
    }
    rootObject()->setProperty("trayIcon", place);
    rootObject()->setProperty("trayArea", room);
    QUERY_USER_NOTIFICATION_STATE state = QUNS_ACCEPTS_NOTIFICATIONS;
    SHQueryUserNotificationState(&state);
    // A stream of ours can fill the screen, too. There a message is welcome.
    const auto front = foregroundProcess();
    const auto streams = rootObject()->property("streams").toList();
    const bool stream = std::any_of(streams.cbegin(), streams.cend(), [front](const QVariant &one) {
        const auto windows = one.toMap().value("windows").toList();
        return std::any_of(windows.cbegin(), windows.cend(), [front](const QVariant &process) { return process.toUInt() == front; });
    });
    rootObject()->setProperty("undisturbed", state == QUNS_RUNNING_D3D_FULL_SCREEN || state == QUNS_PRESENTATION_MODE || state == QUNS_NOT_PRESENT || (state == QUNS_BUSY && !stream));
    LASTINPUTINFO last{sizeof(last), 0};
    GetLastInputInfo(&last);
    rootObject()->setProperty("idle", int(GetTickCount() - last.dwTime));
}

void Home::readStatus()
{
    auto root = rootObject();
    while (service.canReadLine()) {
        const auto result = QJsonDocument::fromJson(service.readLine()).object();
        if (result["stale"].toBool()) continue;
        if (result["changed"].toBool()) {
            // A picture appeared or is about to close. Ask right away instead of waiting for the next poll.
            send({{"op","status"}});
            continue;
        }
        if (!result.value("ok").toBool()) {
            const auto refusal = result.value("reason").toString();
            const bool adding = result.value("management").toBool() && !guest.isEmpty();
            if (result.value("management").toBool()) {
                output.clear();
                root->setProperty("refusal",refusal);
                // It says so beside the password.
                if (adding) root->setProperty("welcome",QVariantMap{{"failed",refusal == "rights" ? "rights" : "password"}});
            }
            if (adding || (refusal == "password" && root->property("incoming").toList().value(0).toMap().value("joining").toBool())) continue;
            const auto pauseError = result.value("pauseError").toString();
            commandError = pauseError == "restart" ? tr("Can’t detect a Windows restart. Hosting is paused until you resume it.")
                         : !pauseError.isEmpty() ? tr("Can’t save sharing settings. Check free space and write access before restarting.")
                         : result.value("published").toBool() ? tr("The Hive changed. Discard that file and create a new copy.")
                         : refusal == "password" ? tr("That isn’t the password of your Hive. Nothing has changed.")
                         : refusal == "rights" ? tr("Only an administrator of your Hive can do that.")
                         : result.value("management").toBool() ? tr("Your Hive has just changed. Look at it again before you change something.")
                                                                : tr("Couldn’t save this change or start the connection.");
            root->setProperty("errorText",commandError);
            if (!pauseError.isEmpty() && trayReady && !isActive()) notifyTray(commandError);
            if (result["privacyUnsaved"].toBool()) commandError.clear();
            if (result["launchFailed"].toBool()) {
                root->setProperty("browsing",true);
                root->setProperty("busy",false);
                requested = false;
            }
            continue;
        }
        if (!result.contains("computers")) {
            commandError.clear();
            if (result.contains("session")) {
                sessionId = result["session"].toString();
                requested = false;
                if (stopped) disconnectViewer(sessionId);
            }
            if (result.contains("showViewer")) activateViewer(viewerWindows(result.toVariantMap()));
            if (result.contains("invitation")) exportFile(result);
            if (result.contains("welcome") && !guest.isEmpty()) welcome.open(result["welcome"].toObject(), guest == "phone");
            continue;
        }
        if (result["networkChanged"].toBool()) {
            root->setProperty("serviceReady",false);
            requested = false;
            commandError.clear();
        }
        pass(root, result, {"computers","hosts","views"});
        showFeatures(result["features"].toVariant().toMap());
        const auto activity = [this,root](const QString &title, const QString &text, const QString &peer = {}, const QString &viewer = {}) {
            if (!QMetaObject::invokeMethod(root, "notifyActivity", Q_ARG(QVariant,title), Q_ARG(QVariant,text),
                                           Q_ARG(QVariant,peer), Q_ARG(QVariant,viewer))) notifyTray(text);
        };
        if (trayReady) {
            QMap<QString, QString> now;
            for (const QJsonValue pc : result["computers"].toArray()) {
                if (pc["viewing"].toBool()) now.insert(pc["id"].toString(), pc["name"].toString());
            }
            for (const auto &[id, name] : now.asKeyValueRange())
                if (!audience.contains(id)) activity(tr("Screen sharing"), tr("%1 is viewing your screen.").arg(name), {}, id);
            for (const auto &[id, name] : audience.asKeyValueRange())
                if (!now.contains(id)) activity(tr("Screen sharing"), tr("%1 disconnected.").arg(name), {}, id);
            audience.swap(now);
        }
        if (result.contains("preview")) showPreview(result["preview"].toVariant().toMap(), "receivePreview");
        if (result.contains("opening")) showPreview(result["opening"].toVariant().toMap(), "receiveOpening");
        const auto hive = result["hive"].toVariant().toMap();
        const auto incoming = result["incoming"].toVariant().toList();
        const auto previous = root->property("incoming").toList();
        const auto streams = result["streams"].toVariant().toList();
        pass(root, result, {"hive","welcomed","knocking","version","joining","retryJoin","incoming","streams"});
        // A phone has what it needs once its code is used. A new PC still gets its features from the page, until someone leaves "Add device".
        if (const auto progress = result["welcomed"].toString(); !progress.isEmpty() && progress != "open" && (guest == "phone" || progress != "used")) welcome.close();
        if (trayReady && !incoming.isEmpty() && previous.value(0) != incoming.first() && !isActive()) {
            QVariant text;
            QMetaObject::invokeMethod(root, "requestText", Q_RETURN_ARG(QVariant, text), Q_ARG(QVariant, incoming.first()));
            notifyTray(text.toString());
        }
        QVariantMap active;
        for (const auto &item : streams) {
            const auto stream = item.toMap();
            const auto session = stream.value("session").toString();
            if (stream.value("closing").toBool() && stream.value("playing").toBool() && session != returned) returnFrom(session);
            if (!stopped && session == sessionId) active = stream;
        }
        // A status sent before the launch acknowledgement can still describe the previous PC.
        if (requested) continue;
        attempt = result["attempt"].toString();
        pass(root, result, {"defaultRule","challenge","credentialRejected"});
        const auto destination = active.value("peer").toString();
        const bool live = active.value("playing").toBool();
        const auto error = result["error"].toString();
        const int viewers = result["viewers"].toInt();
        pass(root, result, {"viewers","paused","pauseMinutes","previewMode","hostOptions","channels"});
        // Someone at this PC should notice when another PC starts to work here.
        QVariantList now;
        for (const auto &item : result["channels"]["working"].toArray()) {
            const auto work = item.toObject();
            now.append(QVariantMap{{"feature",work["feature"].toString()}, {"peer",work["peer"].toString()},
                                  {"action",work["action"].toString()}, {"summary",work["summary"].toString()}});
        }
        for (const auto &work : now) {
            QVariant text;
            if (!trayReady || working.contains(work)) continue;
            QMetaObject::invokeMethod(root, "arrivalText", Q_RETURN_ARG(QVariant, text), Q_ARG(QVariant, work));
            if (!text.toString().isEmpty()) activity(tr("Remote activity"), text.toString(), work.toMap().value("peer").toString());
        }
        working = now;
        const bool pending = std::any_of(incoming.cbegin(), incoming.cend(), [](const QVariant &item) {
            return !item.toMap().value("joining").toBool();
        });
        root->setProperty("desktopInactive",error == "desktop-inactive");
        if (playing && !live && !stopped && !cancelledToTray && !root->property("browsing").toBool() &&
            ((result["networkChanged"].toBool() && error != "shutdown") || error == "desktop-inactive" ||
             error == "unavailable" || error == "client-6" || error == "client-5"))
            root->setProperty("interrupted",true);
        updateShortcut(viewers || !streams.isEmpty() || pending || root->property("interrupted").toBool());
        root->setProperty("serviceReady",true);
        const bool reveal = playing && !live && streams.isEmpty() && !cancelledToTray &&
                            !root->property("browsing").toBool() && !isVisible();
        if (live && !playing) {
            // Pass the viewer focus only if the user hasn't moved on to another program.
            const auto windows = viewerWindows(active);
            if (keepStreaming) for (const auto window : windows)
                SetPropW(window, chubby::backgroundLauncher, tray.hWnd);
            if (foregroundProcess() == GetCurrentProcessId()) activateViewer(windows);
            if (windows.size() == 1 && GetPropW(windows.front(), chubby::mirrorWindow)) {
                // Give the real mirror a few trips around the network. Then break just the new link.
                QTimer::singleShot(1800, this, [this, window = windows.front(), session = sessionId] {
                    if (session != sessionId || stopped || !GetPropW(window, chubby::mirrorWindow)) return;
                    auto scene = chubby::captureMirror(window);
                    disconnectRequested();
                    if (scene) scene();
                });
            }
            root->setProperty("presented",true);
            if (trayReady) hide();
        }
        playing = live;
        root->setProperty("watching",live ? destination : QString());
        root->setProperty("busy", !live && !destination.isEmpty());
        if (!live) root->setProperty("presented",false);
        if (reveal) {
            restore();
            QMetaObject::invokeMethod(root, "land", Q_ARG(QVariant, lastPeer));
        }
        if (live) lastPeer = destination;
        if (!live && !destination.isEmpty()) root->setProperty("connecting",true);
        QString message;
        // From outside, through Tailscale, a PC sees others without a network at home.
        const auto computers = result["computers"].toArray();
        const bool anyone = std::any_of(computers.cbegin(), computers.cend(), [](const auto &pc) { return pc.toObject()["online"].toBool(); });
        const auto publicNetwork = tr("Windows treats this network as public, so no other PC gets in here. At home, set it to private.");
        if (result["storageBlocked"].toBool()) message = tr("Access is paused. Check free space and write access on this PC.");
        else if (hive.value("conflict").toBool()) message = tr("Access is paused. Review the conflicting rules in My Hive.");
        else if (result["bindFailed"].toBool()) message = tr("Can’t start network sharing. Close other copies of ChubbyLight. Retrying automatically.");
        else if (result["offline"].toBool() || (result["closed"] == "none" && !anyone)) message = tr("Offline. Connect to your home network to see other PCs.");
        else if (error == "limited") message = tr("Too many attempts. Wait a minute and try again.");
        else if (error == "join-denied") message = tr("Joining wasn’t approved. Check your invitation.");
        else if (error == "join-timeout") message = tr("The invitation request expired.");
        else if (error == "join-cancelled" || !result["joining"].toString().isEmpty()) message.clear();
        else if (!result["active"].toBool()) message = tr("Waiting for a member PC to come online.");
        else if (error == "client-5") message = tr("The selected monitor is no longer connected. Choose another monitor.");
        else if (error == "client-7") message = tr("Video setup failed on this PC. Try Automatic for the codec and decoder, or turn off HDR.");
        else if (error.startsWith("feature:")) {
            QVariant text;
            QMetaObject::invokeMethod(root, "featureFailure", Q_RETURN_ARG(QVariant, text),
                                      Q_ARG(QVariant, error.section(':', 1, 1)), Q_ARG(QVariant, error.section(':', 2)));
            message = text.toString();
        }
        else if (error == "screens-changing") message = tr("The other PC is still changing its screens. Try again in a moment.");
        else if (error == "screen-missing") message = tr("That screen is no longer available. Choose another on the other PC.");
        else if (error == "layout-busy") message = tr("The display setup is busy. Reopen the screen picker and try again.");
        else if (error == "desktop-inactive") message = tr("Sign in or unlock the other PC, then try again.");
        else if (error == "shutdown") message = tr("The other PC stopped streaming.");
        else if (error == "denied") message = tr("This PC isn’t accepting streams.");
        else if (!error.isEmpty() && error != "ended") message = tr("Couldn’t connect. Check the other PC and try again.");
        // It may be right, in a cafe for example, so anything else comes first.
        else if (result["closed"] == "public") message = publicNetwork;
        else if (shortcutUnavailable) message = trayReady
            ? tr("Ctrl+Shift+Alt+Q is unavailable. Use Disconnect all in the tray menu.")
            : tr("Ctrl+Shift+Alt+Q is unavailable. Pause hosting to stop incoming streams.");
        // A failed stream belongs to its PC. Everything else describes this one.
        QVariant failure;
        if (!message.isEmpty() && !result["errorPeer"].toString().isEmpty()) {
            failure = QVariantMap{{"peer",result["errorPeer"].toString()},{"session",result["errorSession"].toString()},{"text",message}};
            message.clear();
        }
        if (root->property("failure") != failure) root->setProperty("failure",failure);
        if (const auto damaged = result["damagedFeatures"].toVariant().toStringList(); (message.isEmpty() || message == publicNetwork) && !damaged.isEmpty())
            message = tr("%1 is off because its file is damaged. Open your ChubbyLight.exe again to repair it.").arg(damaged.join(", "));
        if (!commandError.isEmpty()) message = commandError;
        if (result["privacyUnsaved"].toBool()) {
            message = tr("Hosting is paused but the setting couldn’t be saved. Check free space and write access before restarting.");
            if (!commandError.isEmpty()) message += "\n" + commandError;
        }
        root->setProperty("errorText",message);
        root->setProperty("publicNetwork",message == publicNetwork);
    }
}

void Home::reveal()
{
    if (playing) rootObject()->setProperty("browsing",true);
    restore();
}

void Home::restore()
{
    chubby::desktop::settle();
    cancelledToTray = false;
    if (windowState() == Qt::WindowMaximized) showMaximized();
    else showNormal();
    // Windows may consume the first show request when the launcher started hidden.
    if (!IsWindowVisible(tray.hWnd)) ShowWindow(tray.hWnd, SW_RESTORE);
    raise();
    requestActivate();
}

// The page refers to a picture by the name it gets here.
QString Home::keep(const QImage &image)
{
    if (image.isNull()) return {};
    const auto key = QString::number(++pictureCount);
    pictures->images.insert(key, image);
    return pictureUrl + key;
}

// A part of the screen, exactly as it looks right now.
static QImage screenPicture(const RECT &area)
{
    const int width = area.right - area.left, height = area.bottom - area.top;
    QImage image(width, height, QImage::Format_RGB32);
    const HDC screen = GetDC(nullptr), memory = CreateCompatibleDC(screen);
    BITMAPINFO info{};
    info.bmiHeader = {sizeof(BITMAPINFOHEADER), width, -height, 1, 32, BI_RGB};
    void *bits = nullptr;
    const HBITMAP bitmap = CreateDIBSection(screen, &info, DIB_RGB_COLORS, &bits, nullptr, 0);
    const HGDIOBJ old = bitmap ? SelectObject(memory, bitmap) : nullptr;
    const bool copied = old && BitBlt(memory, 0, 0, width, height, screen, area.left, area.top, SRCCOPY) && GdiFlush();
    if (copied) memcpy(image.bits(), bits, size_t(image.sizeInBytes()));
    if (old) SelectObject(memory, old);
    if (bitmap) DeleteObject(bitmap);
    DeleteDC(memory);
    ReleaseDC(nullptr, screen);
    return copied ? image : QImage();
}

// The main screen, as others see it. Not while this window would only show itself again.
void Home::ownPictureRequested()
{
    MONITORINFO main{sizeof(main)};
    RECT mine{}, common{};
    if (!GetMonitorInfoW(MonitorFromPoint({}, MONITOR_DEFAULTTOPRIMARY), &main) ||
        (IsWindowVisible(tray.hWnd) && GetWindowRect(tray.hWnd, &mine) && IntersectRect(&common, &mine, &main.rcMonitor))) return;
    rootObject()->setProperty("ownPicture", keep(screenPicture(main.rcMonitor).scaledToWidth(240, Qt::SmoothTransformation)));
}

// Qt says so just before the window appears. After a stream, its last picture still covers the screen.
void Home::showEvent(QShowEvent *event)
{
    if (leaving.isEmpty() && rootObject()) ownPictureRequested();
    QQuickView::showEvent(event);
}

// What a stream shows at this moment, just before its window closes. Taken from the screen, as only that has the picture.
QImage Home::lastPicture(HWND window)
{
    RECT area{};
    POINT origin{};
    if (!GetClientRect(window, &area) || !ClientToScreen(window, &origin) || area.right < 16 || area.bottom < 16) return {};
    // Something else in front would end up in the tile.
    for (const int x : {1, 2, 3})
        for (const int y : {1, 2, 3})
            if (GetAncestor(WindowFromPoint({origin.x + area.right * x / 4, origin.y + area.bottom * y / 4}), GA_ROOT) != window) return {};
    return screenPicture({origin.x, origin.y, origin.x + area.right, origin.y + area.bottom});
}

// The service has already checked size and format, and built each bitmap itself.
void Home::showPreview(QVariantMap preview, const char *receiver)
{
    QVariantMap urls;
    const auto images = preview.value("images").toMap();
    for (auto item = images.cbegin(); item != images.cend(); ++item) {
        const auto data = QByteArray::fromBase64(item.value().toString().section(',', 1).toLatin1());
        const auto image = QImage::fromData(data, "BMP");
        if (const auto url = keep(image); !url.isEmpty()) urls.insert(item.key(), url);
    }
    preview["images"] = urls;
    QMetaObject::invokeMethod(rootObject(), receiver, Q_ARG(QVariant, preview));
    dropPictures();
}

// Forget every picture the launcher no longer refers to. Access to a PC can end at any time.
void Home::dropPictures()
{
    QSet<QString> used{arriving, rootObject()->property("ownPicture").toString()};
    for (const auto &pc : mapOf(rootObject()->property("previews")))
        for (const auto &url : pc.toMap().value("images").toMap()) used.insert(url.toString());
    for (const auto &kept : mapOf(rootObject()->property("snapshots"))) used.insert(kept.toMap().value("image").toString());
    for (const auto &url : rootObject()->property("stagePictures").toList()) used.insert(url.toString());
    pictures->images.removeIf([&](const auto &item) { return !used.contains(pictureUrl + item.key()); });
}

QWindow *Home::layer(const char *name) const
{
    return rootObject()->findChild<QWindow *>(name);
}

// The first picture outside this window needs its own graphics device, which can take seconds on a cold start.
// Create it early with a single invisible pixel, so the first stream doesn't have to wait.
void Home::warmUp()
{
    const auto curtain = layer("curtain");
    if (!curtain || curtain->isVisible() || exitCode >= 0) return;
    curtain->setProperty("_q_showWithoutActivating", true);
    auto ready = std::make_shared<int>(0);
    for (const auto name : {"curtain", "ribbon"})
        connect(qobject_cast<QQuickWindow *>(layer(name)), &QQuickWindow::frameSwapped, this, [this,curtain,ready] {
            if (++*ready < 2) return;
            rootObject()->setProperty("warming", false);
            if (leaving.isEmpty()) curtain->setProperty("_q_showWithoutActivating", QVariant());
        }, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    rootObject()->setProperty("warming", true);
}

// In front of everything, or right in front of the opening picture once someone has turned to another program.
void Home::orderRibbon()
{
    const auto ribbon = layer("ribbon");
    if (!ribbon->isVisible()) return;
    const auto handle = reinterpret_cast<HWND>(ribbon->winId());
    const bool ahead = ribbon->property("ahead").toBool();
    constexpr UINT order = SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE;
    SetWindowPos(handle, ahead ? HWND_TOPMOST : HWND_NOTOPMOST, 0, 0, 0, 0, order);
    if (ahead) return;
    const auto curtain = layer("curtain");
    const HWND before = GetWindow(curtain->isVisible() ? reinterpret_cast<HWND>(curtain->winId()) : tray.hWnd, GW_HWNDPREV);
    if (before && before != handle && !(GetWindowLongPtrW(before, GWL_EXSTYLE) & WS_EX_TOPMOST)) SetWindowPos(handle, before, 0, 0, 0, 0, order);
}

// Windows keeps the launcher in front of its own dimmed background.
void Home::orderDimmer()
{
    if (auto dimmer = layer("dimmer"); dimmer && dimmer->isVisible()) placeBehind(dimmer, tray.hWnd);
}

// The service names the processes of a still-live session. Never pick a window by its title.
QList<HWND> Home::viewerWindows(const QVariantMap &stream)
{
    struct Search { DWORD process; QList<HWND> found; } search{};
    for (const auto &id : stream.value("windows").toList()) {
        search.process = id.toUInt();
        EnumWindows([](HWND window, LPARAM data) -> BOOL {
            auto &search = *reinterpret_cast<Search *>(data);
            DWORD owner = 0;
            GetWindowThreadProcessId(window, &owner);
            // Windows can put an input indicator in front of the actual viewer in the same process.
            if (owner != search.process || !IsWindowVisible(window) || !GetPropW(window, chubby::viewerWindow)) return TRUE;
            search.found.append(window);
            return FALSE;
        }, reinterpret_cast<LPARAM>(&search));
    }
    return search.found;
}

void Home::activateViewer(const QList<HWND> &windows)
{
    // Finish with the first screen, which carries the sound.
    for (auto window = windows.crbegin(); window != windows.crend(); ++window) {
        if (IsIconic(*window)) {
            DWORD_PTR restored;
            SendMessageTimeoutW(*window, WM_SYSCOMMAND, SC_RESTORE, 0, SMTO_ABORTIFHUNG, 500, &restored);
        }
        if (!SetForegroundWindow(*window)) FlashWindow(*window, TRUE);
    }
}

// A closing viewer holds its last picture until it sees this mark, or for 300 ms.
void Home::letClose(const QList<HWND> &windows)
{
    for (auto window : windows) SetPropW(window, L"ChubbyLight.Covered", reinterpret_cast<HANDLE>(1));
}

// An empty session stands for all of them. Only the last picture on screen shrinks back into its tile.
QString Home::returnFrom(const QString &session)
{
    AllowSetForegroundWindow(ASFW_ANY);  // A stream on a desktop of its own goes there to close it.
    QVariantMap last;
    bool others = false;
    for (const auto &item : rootObject()->property("streams").toList()) {
        const auto stream = item.toMap();
        if (!stream.value("playing").toBool()) continue;
        const auto id = stream.value("session").toString();
        if (session.isEmpty() ? last.isEmpty() || id == sessionId : id == session) last = stream;
        else others |= !session.isEmpty() && !stream.value("closing").toBool();
    }
    if (last.isEmpty()) return {};
    const auto peer = last.value("peer").toString();
    const auto windows = viewerWindows(last);
    // One on a desktop of its own comes back from there first. Then it says that it closes.
    if (!windows.isEmpty() && GetPropW(windows.first(), chubby::desktop::away)) return peer;
    returned = last.value("session").toString();
    if (others) letClose(windows);
    else beginReturn(last, windows);
    return peer;
}

void Home::beginReturn(const QVariantMap &stream, const QList<HWND> &windows)
{
    if (!leaving.isEmpty() || windows.isEmpty() || IsIconic(windows.first()) || cancelledToTray || (isVisible() && isActive()))
        return letClose(windows);
    leaving = windows;
    handedOver = false;
    chubby::desktop::follow(reinterpret_cast<HWND>(winId()), windows.first());
    QString device;
    const bool full = coversMonitor(windows.first(), device);
    QVariant allowed;
    QMetaObject::invokeMethod(rootObject(), "canKeepFrame", Q_RETURN_ARG(QVariant, allowed), Q_ARG(QVariant, stream.value("peer")));
    if (allowed.toBool()) arriving = keep(lastPicture(windows.first()));
    // The viewer still shows its last picture. Prepare the same one directly behind it.
    const auto curtain = layer("curtain");
    for (auto window : {static_cast<QWindow *>(this), curtain}) {
        window->setProperty("_q_showWithoutActivating", true);
        placeBehind(window, leaving.first());
    }
    QMetaObject::invokeMethod(rootObject(), "cover", Q_ARG(QVariant, stream.value("peer")), Q_ARG(QVariant, full ? device : QString()), Q_ARG(QVariant, arriving));
    arriving.clear();
    dropPictures();
    if (windowState() == Qt::WindowMaximized) showMaximized();
    else showNormal();
    placeBehind(this, leaving.first());
    const auto picture = qobject_cast<QQuickWindow *>(curtain->isVisible() ? curtain : this);
    placeBehind(picture, leaving.first());
    connect(picture, &QQuickWindow::frameSwapped, this, &Home::handOver, Qt::ConnectionType(Qt::QueuedConnection | Qt::SingleShotConnection));
    // The viewer waits 300 ms at most. Never let a skipped frame hold up the return.
    QTimer::singleShot(200, this, &Home::handOver);
}

void Home::handOver()
{
    if (handedOver || leaving.isEmpty()) return;
    handedOver = true;
    DwmFlush();
    letClose(leaving);
    if (exitCode >= 0) quitService();
    departureEnd = GetTickCount64() + 4000;
    departure.start();
}

void Home::finishReturn()
{
    if (GetTickCount64() < departureEnd &&
        std::any_of(leaving.cbegin(), leaving.cend(), [](HWND window) { return IsWindow(window) && IsWindowVisible(window); })) return;
    departure.stop();
    leaving.clear();
    // The service may list this session until the other PC has confirmed the end.
    if (returned == sessionId) stopped = true;
    for (auto window : {static_cast<QWindow *>(this), layer("curtain")}) window->setProperty("_q_showWithoutActivating", QVariant());
    QMetaObject::invokeMethod(rootObject(), "uncover");
    if (exitCode >= 0) finishExit();
    raise();
    requestActivate();
}

void Home::hostOptionsRequested(QVariant value)
{
    sendAndRefresh({{"op","hostOptions"},{"options",QJsonObject::fromVariantMap(mapOf(value))}});
}

void Home::hideWindow()
{
    if (exitCode >= 0) return;
    if (playing) cancelledToTray = true;
    else if (requested || rootObject()->property("busy").toBool() || rootObject()->property("interrupted").toBool()) {
        cancelledToTray = true;
        disconnectRequested();
    }
    saveSettings();
    if (trayReady) hide();
    else QCoreApplication::quit();
}

void Home::closeEvent(QCloseEvent *event)
{
    event->ignore();
    hideWindow();
}

void Home::exitFromTray(bool restart)
{
    if (exitCode >= 0 || exporting || !output.isEmpty()) return;
    const auto peer = returnFrom({});
    exitCode = restart ? RestartRequested : 0;
    poll.stop();
    service.disconnect(this);
    auto root = rootObject();
    root->setEnabled(false);
    if (leaving.isEmpty() && (!peer.isEmpty() || !root->property("atTile").toBool())) {
        restore();
        QMetaObject::invokeMethod(root, "returnToTile", Q_ARG(QVariant,peer));
    }
    connect(root, SIGNAL(atTileChanged()), this, SLOT(finishExit()));
    // Keep the viewer alive until the return frame is in place. Session cleanup can block, so leave it to the destructor.
    if (leaving.isEmpty() || handedOver) quitService();
    finishExit();
}

void Home::quitService()
{
    send({{"op","farewell"},{"leaving",true}});
    send({{"op","quit"}});
    service.closeWriteChannel();
}

void Home::finishExit()
{
    if (leaving.isEmpty() && rootObject()->property("atTile").toBool()) QCoreApplication::exit(exitCode);
}

void Home::menu()
{
    if (exitCode >= 0) return;
    enum { Open = 1, Privacy, StopAll, Quit, Resume, Hour1, Hour2, Hour3, Hour4, UntilRestart,
           HostSettings, StopSharing, Restart, StopFeature, Disconnect = StopFeature + 32 };
    HMENU items = CreatePopupMenu();
    if (!items) return;
    const auto root = rootObject();
    const bool paused = root->property("paused").toBool();
    const UINT availability = root->property("serviceReady").toBool() ? MF_ENABLED : MF_GRAYED;
    const bool viewing = playing || requested || root->property("playing").toBool();
    AppendMenuW(items, MF_STRING, Open, L"Open ChubbyLight");
    SetMenuDefaultItem(items, Open, FALSE);
    AppendMenuW(items, MF_STRING | (viewing && !playing ? MF_GRAYED : 0), HostSettings, L"Host settings");
    AppendMenuW(items, MF_SEPARATOR, 0, nullptr);
    const bool timed = root->property("pauseMinutes").toInt() != 0;
    if (paused || timed) {
        AppendMenuW(items, MF_STRING | availability, Resume, L"Resume hosting");
    } else if (HMENU durations = CreatePopupMenu()) {
        AppendMenuW(durations, MF_STRING, Hour1, L"1 hour");
        AppendMenuW(durations, MF_STRING, Hour2, L"2 hours");
        AppendMenuW(durations, MF_STRING, Hour3, L"3 hours");
        AppendMenuW(durations, MF_STRING, Hour4, L"4 hours");
        AppendMenuW(durations, MF_STRING, UntilRestart, L"Until Windows restarts");
        AppendMenuW(durations, MF_STRING, Privacy, L"Until I resume");
        if (!AppendMenuW(items, MF_POPUP | availability, reinterpret_cast<UINT_PTR>(durations), L"Pause hosting"))
            DestroyMenu(durations);
    }
    if (root->property("viewers").toInt()) AppendMenuW(items, MF_STRING, StopSharing, L"Disconnect current viewers");
    const auto stoppable = root->property("stoppable").toList();
    for (int index = 0; index < stoppable.size(); ++index)
        AppendMenuW(items, MF_STRING, StopFeature + index, qUtf16Printable(stoppable.at(index).toMap().value("title").toString()));
    AppendMenuW(items, MF_SEPARATOR, 0, nullptr);
    // Keep each menu action bound to the session the user saw when the menu opened.
    const auto streams = root->property("streams").toList();
    for (int index = 0; index < streams.size(); ++index) {
        const auto stream = streams.at(index).toMap();
        const auto label = (stream.value("playing").toBool() ? tr("Disconnect from %1") : tr("Cancel connection to %1"))
            .arg(stream.value("name").toString().replace('&',"&&"));
        AppendMenuW(items, MF_STRING, Disconnect + index, qUtf16Printable(label));
    }
    if (shortcutRegistered || shortcutUnavailable) AppendMenuW(items, MF_STRING, StopAll, L"Disconnect all");
    const UINT canExit = exporting || !output.isEmpty() ? MF_GRAYED : MF_ENABLED;
    AppendMenuW(items, MF_STRING | canExit, Restart, L"Restart");
    AppendMenuW(items, MF_STRING | canExit, Quit, L"Quit");
    POINT cursor;
    GetCursorPos(&cursor);
    SetForegroundWindow(tray.hWnd);
    const int action = TrackPopupMenu(items, TPM_RETURNCMD | TPM_RIGHTBUTTON, cursor.x, cursor.y, 0, tray.hWnd, nullptr);
    DestroyMenu(items);
    if (action == Open || action == HostSettings) {
        if (playing) root->setProperty("browsing",true);
        if (action == HostSettings) QMetaObject::invokeMethod(root, "openHost");
        else root->setProperty("panel", QString());
        restore();
    } else if (action == Resume) {
        if (timed) pauseHosting(0);
        if (paused) pauseRequested(false);
    } else if (action == Privacy) pauseRequested(true);
    else if (action >= Hour1 && action <= UntilRestart) pauseHosting(action == UntilRestart ? -1 : action - Resume);
    else if (action == StopSharing) stopSharingRequested();
    else if (action >= StopFeature && action - StopFeature < stoppable.size())
        stopFeature(stoppable.at(action - StopFeature).toMap().value("feature").toString(), true);
    else if (action >= Disconnect && action - Disconnect < streams.size())
        disconnectViewer(streams.at(action - Disconnect).toMap().value("session").toString());
    else if (action == StopAll) stopAllRequested();
    else if (action == Quit || action == Restart) exitFromTray(action == Restart);
}

bool Home::nativeEvent(const QByteArray &type, void *message, qintptr *result)
{
    const auto msg = static_cast<MSG *>(message);
    static const UINT taskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    if (taskbarCreated && msg->message == taskbarCreated) {
        trayReady = Shell_NotifyIconW(NIM_ADD, &tray);
        if (!trayReady) reveal();
    } else if (msg->message == WM_WTSSESSION_CHANGE &&
               (msg->wParam == WTS_SESSION_LOCK || msg->wParam == WTS_CONSOLE_DISCONNECT ||
                msg->wParam == WTS_REMOTE_DISCONNECT)) {
        if (!sessions.isEmpty()) {
            QMetaObject::invokeMethod(rootObject(), "interruptFeatures");
            for (auto *session : std::as_const(sessions)) session->closeWriteChannel();
        }
        send({{"op",msg->wParam == WTS_SESSION_LOCK ? "sessionLocked" : "sessionInactive"}});
    } else if (msg->message == chubby::backgroundMessage && exitCode < 0) {
        *result = 0;
        const auto source = reinterpret_cast<HWND>(msg->wParam);
        if (GetPropW(source, chubby::backgroundLauncher) != tray.hWnd) return true;
        for (const auto &item : rootObject()->property("streams").toList()) {
            const auto stream = item.toMap();
            if (stream.value("closing").toBool()) continue;
            const auto windows = viewerWindows(stream);
            if (!windows.contains(source)) continue;
            // One click puts every window of this session away. Resume restores the same windows.
            for (auto window : windows) ShowWindowAsync(window, SW_MINIMIZE);
            reveal();
            break;
        }
        return true;
    } else if (msg->message == trayMessage) {
        if (msg->lParam == WM_LBUTTONUP || msg->lParam == NIN_BALLOONUSERCLICK) reveal();
        if (msg->lParam == WM_RBUTTONUP) menu();
    } else if (msg->message == WM_HOTKEY && msg->wParam == 1) {
        // In front of a stream it may mean one that the other PC shows. Anywhere else it means everything.
        bool watching = false;
        for (const auto &item : rootObject()->property("streams").toList())
            watching |= viewerWindows(item.toMap()).contains(GetForegroundWindow());
        if (watching) send({{"op","disconnectAll"},{"shortcut",true}});
        else stopAllRequested();
    }
    else if (msg->message == WM_NCCALCSIZE && msg->wParam) {
        // The page fills the window up to Windows' thin border. Qt leaves one more pixel, which Windows then paints white.
        auto &area = reinterpret_cast<NCCALCSIZE_PARAMS *>(msg->lParam)->rgrc[0];
        const UINT dpi = GetDpiForWindow(msg->hwnd);
        const bool full = IsZoomed(msg->hwnd);
        const int frame = GetSystemMetricsForDpi(SM_CXSIZEFRAME, dpi) + GetSystemMetricsForDpi(SM_CXPADDEDBORDER, dpi), side = full ? frame : frame - 1;
        area.left += side;
        area.right -= side;
        area.bottom -= side;
        if (full) area.top += frame;
    }
    else if (msg->message == WM_NCHITTEST) {
        // The free strip at the top is the title bar. Windows then moves, snaps and maximizes the window by itself.
        RECT frame{};
        GetWindowRect(msg->hwnd, &frame);
        const double scale = devicePixelRatio();
        const int edge = windowState() == Qt::WindowMaximized ? 0 : int(6 * scale);
        const int x = GET_X_LPARAM(msg->lParam) - frame.left, y = GET_Y_LPARAM(msg->lParam) - frame.top;
        if (!rootObject() || y < edge || y >= rootObject()->property("header").toInt() * scale || x < edge ||
            x >= rootObject()->property("headerWidth").toDouble() * scale) return QQuickView::nativeEvent(type,message,result);
        *result = HTCAPTION;
        return true;
    }
    else if (msg->message == WM_QUERYENDSESSION) {
        // Whoever watches this PC learns why the picture ends. Give the service a moment to say so.
        send({{"op","farewell"},{"leaving",true}});
        service.waitForBytesWritten(300);
        Sleep(400);
        return QQuickView::nativeEvent(type,message,result);
    } else if (msg->message == WM_ENDSESSION) {
        if (msg->wParam) saveSettings();
        else send({{"op","farewell"},{"leaving",false}});
    } else return QQuickView::nativeEvent(type,message,result);
    *result = 0;
    return true;
}
