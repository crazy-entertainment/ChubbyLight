# Moonlight's app.pro includes this last. It changes what app.pro has set up for Moonlight into the feature "Viewer", a library.
# Launcher.pro builds the program that loads it.
TEMPLATE = lib
CONFIG += shared skip_target_version_ext
DEFINES += CHUBBY_HOUSEHOLD SDL_MAIN_HANDLED= main=moonlightMain
TARGET = Viewer
# The manifest belongs to the program.
QMAKE_LFLAGS -= /MANIFEST:embed /MANIFESTINPUT:$${_PRO_FILE_PWD_}/Moonlight.exe.manifest
RC_ICONS = $$PWD/ui/art/ChubbyLight.ico
QMAKE_TARGET_COMPANY = ChubbyLight
QMAKE_TARGET_DESCRIPTION = ChubbyLight
QMAKE_TARGET_PRODUCT = ChubbyLight

HEADERS += $$PWD/ActivityWindow.h $$PWD/Start.h $$PWD/StreamWorker.h $$PWD/Statistics.h $$PWD/Place.h $$PWD/Desktop.h $$PWD/Common.h
SOURCES += $$PWD/Viewer.cpp $$PWD/StreamWorker.cpp $$PWD/Desktop.cpp $$PWD/Statistics.cpp $$PWD/Common.cpp
RESOURCES += $$PWD/viewer.qrc
LIBS += -lshell32 -lole32 -ladvapi32

# Moonlight's own interface, command line, pairing and Discord status stay out of the program.
RESOURCES -= qml.qrc resources.qrc
TRANSLATIONS =
SOURCES -= $$find(SOURCES, ^gui/) $$find(SOURCES, ^cli/)
HEADERS -= $$find(HEADERS, ^gui/) $$find(HEADERS, ^cli/)
unused = identitymanager autoupdatechecker computerseeker computermanager nvpairingmanager boxartmanager systemproperties
for(name, unused) {
    SOURCES -= backend/$${name}.cpp
    HEADERS -= backend/$${name}.h
}
CONFIG -= discord-rpc
DEFINES -= HAVE_DISCORD
SOURCES -= settings/mappingfetcher.cpp
LIBS -= -ldiscord-rpc -lqmdnsengine -L$$OUT_PWD/../qmdnsengine/release/ -L$$OUT_PWD/../qmdnsengine/debug/
INCLUDEPATH -= $$_PRO_FILE_PWD_/../qmdnsengine/qmdnsengine/src/include $$_PRO_FILE_PWD_/../qmdnsengine
