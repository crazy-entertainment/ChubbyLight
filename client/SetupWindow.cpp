#include "SetupWindow.h"
#include "Common.h"
#include <QDir>
#include <QFutureWatcher>
#include <QJsonArray>
#include <QJsonDocument>
#include <QProcess>
#include <QQuickItem>
#include <QSettings>
#include <QStandardPaths>
#include <QSysInfo>
#include <QTemporaryDir>
#include <QThread>
#include <QtConcurrentRun>
#include <windows.h>
#include <tlhelp32.h>
#include <commdlg.h>

QString SetupWindow::home()
{
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QStringLiteral("/ChubbyLight");
}

QString SetupWindow::program()
{
    return chubby::programFiles() + "/ChubbyLight/current";
}

bool SetupWindow::isInstalled() { return QFileInfo::exists(program()); }
bool SetupWindow::known() { return !isInstalled() && QFileInfo::exists(QFileInfo(program()).absolutePath() + "/device"); }

// From what Runner.exe says, or empty if it can't.
int SetupWindow::installedFeatures(const QByteArray &answer)
{
    // The bits of Host and Viewer, see core/version.h. Every PC had both before they could be left out.
    constexpr int roles = 256 | 512;
    if (!answer.isEmpty()) {
        const auto lines = answer.split('\n');
        return lines.first().simplified().split(' ').value(1).toInt() | (lines.value(1).startsWith('~') ? 0 : roles);
    }
    // Windows' app list still knows the features when the program itself is damaged.
    const QSettings listed(R"(HKEY_LOCAL_MACHINE\SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall\ChubbyLight)", QSettings::NativeFormat);
    const auto before = listed.value("UninstallString").toString().section("--uninstall-system ", 1).section(' ', 0, 0).toInt();
    return before | (QFileInfo::exists(program() + "/host") ? roles : 0);
}

QVariantList SetupWindow::catalog()
{
    QFile file(chubby::runtime() + "/features.json");
    return file.open(QIODevice::ReadOnly) ? QJsonDocument::fromJson(file.readAll()).array().toVariantList() : QVariantList();
}

QString SetupWindow::handover() { return home() + "/handover"; }

static bool running(const wchar_t *name)
{
    const HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    PROCESSENTRY32W entry{sizeof(entry)};
    bool found = false;
    for (BOOL more = Process32FirstW(snapshot, &entry); more && !found; more = Process32NextW(snapshot, &entry)) found = !_wcsicmp(entry.szExeFile, name);
    CloseHandle(snapshot);
    return found;
}

int SetupWindow::installSystem(const QString &file, const QString &mask)
{
    const auto runner = program() + "/Runner.exe";
    const auto installed = [&] { QByteArray answer; return execute(runner, {"--check-features"}, &answer) ? QByteArray() : answer; };
    // Windows asks for permission here. Leave enough time to read the question.
    constexpr int patience = 900000;
    // An installed version takes the next one itself and checks it where nobody can change it any more. Older ones and a damaged one can't.
    if (!installed().contains("\n~")) return execute(file, {"--install-system", mask, "ChubbyLight"}, nullptr, {}, nullptr, patience);
    QByteArray wanted;
    if (execute(runner, {"--verify", mask, QDir::toNativeSeparators(file)}, &wanted)) return 1;
    if (const int code = execute(runner, {"--admit", mask, "ChubbyLight", QDir::toNativeSeparators(file)}, nullptr, {}, nullptr, patience)) return code;
    // The old version is replaced meanwhile, so nobody can tell how it went but the one that is there afterwards.
    for (int quarter = 0; quarter < patience / 250 && running(L"ChubbyLight-update.exe"); ++quarter) QThread::msleep(250);
    // The same version can be there again with the damage it had before.
    const auto now = installed();
    return now.split('\n').first() == wanted.split('\n').first() && !now.contains("\n-") ? 0 : 3;
}

QString SetupWindow::update(const QString &file, const QString &mask)
{
    switch (installSystem(file, mask)) {
    case 0: return {};
    case 2: return tr("Windows needs your permission to update ChubbyLight. Try again and choose Yes.");
    case 3: return tr("The new version doesn’t start on this PC, so the one before is back.");
    default: return tr("Can’t update ChubbyLight. Check the available space and try again.");
    }
}

bool SetupWindow::createShortcut()
{
    // Publish without overwriting an existing Start menu entry.
    const auto start = QStandardPaths::writableLocation(QStandardPaths::ApplicationsLocation);
    const auto executable = program() + "/client/ChubbyLight.exe";
    QTemporaryDir stage(home() + "/shortcut-XXXXXX");
    if (start.isEmpty() || !QDir().mkpath(start) || !stage.isValid()) return false;
    if (QFileInfo(start + "/ChubbyLight.lnk").symLinkTarget().compare(executable, Qt::CaseInsensitive) == 0) return true;
    const auto link = stage.filePath("ChubbyLight.lnk");
    return QFile::link(executable, link) && QFileInfo(link).symLinkTarget().compare(executable, Qt::CaseInsensitive) == 0
        && QFile::rename(link, start + "/ChubbyLight.lnk");
}

qint64 SetupWindow::built(const QByteArray &answer)
{
    const auto words = answer.mid(answer.indexOf('=')).split('\n').first().simplified().split(' ');
    return words.size() == 3 ? words[2].toLongLong() : 0;
}

int SetupWindow::execute(const QString &program, const QStringList &args, QByteArray *result,
                         const QByteArray &input, QString *failure, int timeout)
{
    QProcess child;
    child.setWorkingDirectory(QFileInfo(program).absolutePath());
    child.start(program, args);
    if (!child.waitForStarted()) {
        if (failure) *failure = tr("Windows couldn’t start ChubbyLight’s setup service. %1").arg(child.errorString());
        return -1;
    }
    if (!input.isEmpty()) {
        if (child.write(input) != input.size()) {
            if (failure) *failure = tr("Couldn’t send settings to the setup service.");
            return -1;
        }
        child.closeWriteChannel();
    }
    if (!child.waitForFinished(timeout) || child.exitStatus() != QProcess::NormalExit) {
        if (failure) *failure = tr("The setup service stopped responding. Close setup and open it again.");
        return -1;
    }
    if (!child.exitCode() && result) *result = child.readAllStandardOutput().trimmed();
    return child.exitCode();
}

SetupWindow::SetupWindow() : setupLock(home() + "/setup.lock") {}

bool SetupWindow::begin()
{
    // Different invitations have separate drafts but share one installed device profile.
    setupLock.setStaleLockTime(0);
    if (!QDir().mkpath(home()) || !setupLock.tryLock()) {
        const auto message = setupLock.error() == QLockFile::LockFailedError
            ? tr("Finish the other ChubbyLight setup first.")
            : tr("Check write access to the ChubbyLight folder.");
        MessageBoxW(nullptr, qUtf16Printable(message), L"ChubbyLight setup", MB_ICONWARNING);
        return false;
    }
    setTitle(tr("Set up ChubbyLight"));
    setFlags(Qt::Window | Qt::FramelessWindowHint);
    setColor(Qt::transparent);
    setResizeMode(QQuickView::SizeRootObjectToView);
    return true;
}

bool SetupWindow::load(const QString &page, QVariantMap initial)
{
    initial.insert("localName",QSysInfo::machineHostName());
    setInitialProperties(initial);
    setSource(QUrl("qrc:/ui/" + page + ".qml"));
    if (!rootObject()) return false;
    setMinimumSize(size());
    setMaximumSize(size());
    return true;
}

void SetupWindow::run(std::function<QString()> task, std::function<void()> complete)
{
    rootObject()->setProperty("busy",true);
    rootObject()->setProperty("errorText",QString());
    auto watcher = new QFutureWatcher<QString>(this);
    connect(watcher, &QFutureWatcher<QString>::finished, this, [this,watcher,complete] {
        const auto error = watcher->result();
        watcher->deleteLater();
        rootObject()->setProperty("busy",false);
        if (error.isEmpty()) complete();
        else rootObject()->setProperty("errorText",error);
    });
    watcher->setFuture(QtConcurrent::run(std::move(task)));
}

QString SetupWindow::chooseOutput(QWindow *owner, const QString &usual)
{
    wchar_t name[32768]{};
    usual.left(200).toWCharArray(name);
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = reinterpret_cast<HWND>(owner->winId());
    dialog.lpstrFilter = L"ChubbyLight (*.exe)\0*.exe\0";
    dialog.lpstrDefExt = L"exe";
    dialog.lpstrFile = name;
    dialog.nMaxFile = std::size(name);
    dialog.Flags = OFN_NOCHANGEDIR | OFN_PATHMUSTEXIST | OFN_NOREADONLYRETURN;
    return GetSaveFileNameW(&dialog) ? QString::fromWCharArray(name) : QString();
}

QString SetupWindow::chooseInput(QWindow *owner)
{
    wchar_t name[32768]{};
    OPENFILENAMEW dialog{};
    dialog.lStructSize = sizeof(dialog);
    dialog.hwndOwner = reinterpret_cast<HWND>(owner->winId());
    dialog.lpstrFilter = L"ChubbyLight (*.exe)\0*.exe\0";
    dialog.lpstrFile = name;
    dialog.nMaxFile = std::size(name);
    dialog.Flags = OFN_NOCHANGEDIR | OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST;
    return GetOpenFileNameW(&dialog) ? QString::fromWCharArray(name) : QString();
}
