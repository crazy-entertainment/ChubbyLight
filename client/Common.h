#pragma once
#include <QPoint>
#include <QString>

// What the launcher and the viewer both know. The viewer is an optional feature, so neither may depend on the other.
namespace chubby {
// Marks on the windows of a viewer.
constexpr wchar_t viewerWindow[] = L"ChubbyLight.Viewer";
constexpr wchar_t mirrorWindow[] = L"ChubbyLight.Mirror";
// Only a viewer that keeps streaming on close knows which launcher to notify.
constexpr wchar_t backgroundLauncher[] = L"ChubbyLight.BackgroundLauncher";
constexpr unsigned backgroundMessage = 0x8000 + 21;  // WM_APP

QString programFiles();
// Where this copy of the program lies.
QString runtime();
// Only administrators can change an installed copy. The settings of the window belong to the signed-in user.
QString dataDir();
QString preferences();
QString streamSpeaker();
QString monitorAt(QPoint point);
QString monitorId(const QString &device);
}
