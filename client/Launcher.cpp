#include "Common.h"
#include "Home.h"
#include "Setup.h"
#include <QGuiApplication>
#include <QIcon>
#include <QStyleHints>
#include <windows.h>
#include "antihookingprotection.h"

// The viewer is an optional feature with a folder of its own. It runs in a process of this program, so it finds Qt beside it, and Windows and the
// graphics driver see the same program with and without it.
static int view(int argc, char *argv[])
{
    wchar_t path[32768];
    const auto length = GetModuleFileNameW(nullptr, path, std::size(path));
    if (!length || length >= std::size(path)) return 2;
    std::wstring folder(path, length);
    for (int up = 0; up < 2; ++up) folder.resize(folder.rfind(L'\\'));
    folder += L"\\features\\Viewer";
    // For what its libraries load later, by name.
    SetDllDirectoryW(folder.c_str());
    const auto library = LoadLibraryExW((folder + L"\\Viewer.dll").c_str(), nullptr, LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const auto open = library ? reinterpret_cast<int (*)(int, char **)>(GetProcAddress(library, "openViewer")) : nullptr;
    const int result = open ? open(argc, argv) : 2;
    // Everything has been put back by now. An ordinary exit would destroy what is left of the library while Windows holds the lock of its
    // loader, after the threads that belong to it are gone.
    TerminateProcess(GetCurrentProcess(), UINT(result));
    return result;
}

int main(int argc, char *argv[])
{
    AntiHookingDummyImport();
    if (argc == 2 && (!qstrcmp(argv[1], "--chubby-stream") || !qstrcmp(argv[1], "--speakers"))) return view(argc, argv);
    const bool setup = argc == 4 && !qstrcmp(argv[1], "--setup");
    const bool hidden = (argc == 2 && !qstrcmp(argv[1], "--tray")) || (argc == 4 && !qstrcmp(argv[1], "--file-to"));
    if (!setup && (!Home::installed() || (argc != 1 && !hidden))) return 2;
    // The transitions between the launcher and a stream count on one thread for both events and pictures.
    qputenv("QSG_RENDER_LOOP", "basic");
    QGuiApplication app(argc, argv);
    // Windows would answer for a damaged program of ours with a window of its own and hold everything up until someone closes it.
    SetErrorMode(SEM_FAILCRITICALERRORS);
    app.setWindowIcon(QIcon(":/ui/art/ChubbyLight.svg"));
    // Our pages are always dark. A light Windows theme must not recolor menus and caption buttons.
    app.styleHints()->setColorScheme(Qt::ColorScheme::Dark);
    if (setup) {
        Setup window(app.arguments().at(2), app.arguments().at(3));
        if (!window.rootObject()) return window.status() == QQuickView::Error ? 1 : 0;
        window.show();
        return app.exec();
    }
    for (bool quiet = hidden; ; quiet = false) {
        Home window(quiet);
        if (!window.rootObject()) return window.status() == QQuickView::Error ? 1 : 0;
        const int result = app.exec();
        if (result != Home::RestartRequested) return result;
    }
}
