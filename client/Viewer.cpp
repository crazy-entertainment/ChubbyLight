// The feature "Viewer": Moonlight as a library. The launcher's program loads it, see view() in Launcher.cpp.
#include "Start.h"
#include "StreamWorker.h"
#include <QGuiApplication>
#include <QSettings>
#include <SDL.h>
#include <cstdio>

int moonlightMain(int argc, char *argv[]);  // Moonlight's main(), see client.pri.

namespace chubby {
int run(QGuiApplication &)
{
    // Moonlight's own settings always start from their defaults. None of our programs owns a saved Moonlight profile.
    QSettings::setDefaultFormat(QSettings::IniFormat);
    QSettings::setPath(QSettings::IniFormat, QSettings::UserScope, ":/");
    QSettings::setPath(QSettings::IniFormat, QSettings::SystemScope, ":/");
    return streamDesktop();
}
}

// The playback devices by the names under which Moonlight opens them, one per line.
static int listSpeakers()
{
    SDL_SetMainReady();
    if (SDL_InitSubSystem(SDL_INIT_AUDIO)) return 1;
    const auto count = SDL_GetNumAudioDevices(0);
    for (int i = 0; i < count; ++i) if (const auto name = SDL_GetAudioDeviceName(i, 0)) std::printf("%s\n", name);
    SDL_QuitSubSystem(SDL_INIT_AUDIO);
    return std::fflush(stdout);
}

extern "C" __declspec(dllexport) int openViewer(int argc, char *argv[])
{
    if (!qstrcmp(argv[1], "--speakers")) return listSpeakers();
    const int result = moonlightMain(argc, argv);
    // Moonlight leaves this to the end of its program, which comes too late for a library.
    SDL_Quit();
    return result;
}
