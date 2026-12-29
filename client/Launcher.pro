# ChubbyLight.exe: the launcher and Setup. Nothing of Moonlight is in here, see client.pri for the feature "Viewer".
include(../../globaldefs.pri)
QT += quick quickcontrols2 concurrent opengl network
CONFIG += c++20 qtquickcompiler
CONFIG -= debug_and_release embed_manifest_exe
QMAKE_CXXFLAGS += /utf-8
# Windows treats the program as before, whether it shows the launcher or a stream.
QMAKE_LFLAGS += /MANIFEST:embed /MANIFESTINPUT:$$PWD/../Moonlight.exe.manifest
TARGET = ChubbyLight
RC_ICONS = $$PWD/ui/art/ChubbyLight.ico
QMAKE_TARGET_COMPANY = ChubbyLight
QMAKE_TARGET_DESCRIPTION = ChubbyLight
QMAKE_TARGET_PRODUCT = ChubbyLight
HEADERS += Common.h Components.h SetupWindow.h Setup.h Home.h Singularity.h Statistics.h Desktop.h Welcome.h
SOURCES += Launcher.cpp Common.cpp Components.cpp SetupWindow.cpp Setup.cpp Home.cpp Singularity.cpp Desktop.cpp Statistics.cpp Welcome.cpp ../qrcodegen/qrcodegen.cpp
RESOURCES += setup.qrc ui.qrc
LIBS += -lcomdlg32 -lshell32 -lwtsapi32 -lole32 -ladvapi32 -ldwmapi -luser32 -lgdi32
# Moonlight's protection against overlays that crash other programs. Windows has to load it together with the program.
INCLUDEPATH += ../../AntiHooking
LIBS += -L$$(CHUBBY_ANTIHOOKING) -lAntiHooking
