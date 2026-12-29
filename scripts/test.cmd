@echo off
setlocal
for %%i in ("%~dp0..\..\..") do set "WORK=%%~fi"
set "TOOLS=%WORK%\CreationsFinal\.devtools"
set "OUT=%TOOLS%\ChubbyLight\tests"
set "TEMP=%TOOLS%\ChubbyLight\tmp"
set "TMP=%TEMP%"
call "%WORK%\Creations\.devtools\VisualStudio2022\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
set "MEDIA=%TOOLS%\ChubbyLight\deps\qt-media"
set "PATH=%TOOLS%\shared\qt\6.12.0\msvc2022_64\bin;%MEDIA%\bin;%PATH%"
set "QT_PLUGIN_PATH=%MEDIA%\plugins"
set "QML_IMPORT_PATH=%MEDIA%\qml"
if not exist "%OUT%" mkdir "%OUT%"
cd /d "%OUT%" || exit /b 1
set QT_QPA_PLATFORM=offscreen
set QT_QUICK_BACKEND=software
set "QT_QPA_FONTDIR=%SystemRoot%\Fonts"
rem A feature's page is read as text, as the launcher reads it from the feature's file.
set QML_XHR_ALLOW_FILE_READ=1
qmltestrunner.exe -input "%~dp0..\tests\ui" -o ui-report.txt,txt
set RESULT=%ERRORLEVEL%
type ui-report.txt
exit /b %RESULT%
