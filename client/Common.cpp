#include "Common.h"
#include <QCoreApplication>
#include <QCryptographicHash>
#include <QDir>
#include <QSettings>
#include <QStandardPaths>
#include <windows.h>
#include <shlobj.h>

namespace chubby {
QString programFiles()
{
    PWSTR path = nullptr;
    QString result;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_ProgramFiles, 0, nullptr, &path))) result = QDir::fromNativeSeparators(QString::fromWCharArray(path));
    CoTaskMemFree(path);
    return result;
}

QString runtime()
{
    return QDir::cleanPath(QCoreApplication::applicationDirPath() + "/..");
}

QString dataDir()
{
    const QFileInfo root(QFileInfo(runtime()).absolutePath());
    if (root.absolutePath().compare(programFiles(), Qt::CaseInsensitive) != 0) return root.absoluteFilePath();
    return QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + "/" + root.fileName();
}

QString preferences() { return dataDir() + "/preferences.ini"; }

QString streamSpeaker()
{
    return QSettings(preferences(), QSettings::IniFormat).value("streamSpeaker").toString();
}

QString monitorAt(QPoint point)
{
    const auto handle = MonitorFromPoint({point.x(), point.y()}, MONITOR_DEFAULTTONULL);
    MONITORINFOEXW info{};
    info.cbSize = sizeof(info);
    if (!handle || !GetMonitorInfoW(handle, &info)) return {};
    return QString::fromWCharArray(info.szDevice);
}

QString monitorId(const QString &device)
{
    if (device.isEmpty()) return {};
    DISPLAY_DEVICEW details{};
    details.cb = sizeof(details);
    for (DWORD index = 0; EnumDisplayDevicesW(qUtf16Printable(device), index, &details, EDD_GET_DEVICE_INTERFACE_NAME); ++index) {
        if (!(details.StateFlags & DISPLAY_DEVICE_ACTIVE) || !details.DeviceID[0]) continue;
        auto path = QString::fromWCharArray(details.DeviceID);
        return QString::fromLatin1(QCryptographicHash::hash(path.toUtf8(), QCryptographicHash::Sha256).toHex());
    }
    return {};
}
}
