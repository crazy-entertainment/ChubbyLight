@echo off
setlocal
for %%i in ("%~dp0..\..\..") do set "WORK=%%~fi"
set "TOOLS=%WORK%\CreationsFinal\.devtools"
set "OUT=%TOOLS%\ChubbyLight"
set "SRC=%OUT%\src\moonlight"
set "RUN=%OUT%\run-launcher"
set "VIEWER=%OUT%\run-viewer"
set "UI=%SRC%\app\chubby\ui"
if not defined CHUBBY_JOBS set CHUBBY_JOBS=2
call "%WORK%\Creations\.devtools\VisualStudio2022\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
set "PATH=%TOOLS%\shared\qt\6.12.0\msvc2022_64\bin;%PATH%"
set "BUILD=%OUT%\client-household"
if not exist "%BUILD%" mkdir "%BUILD%"
cd /d "%BUILD%" || exit /b 1
qmake "%SRC%\moonlight-qt.pro" CONFIG+=release || exit /b 1
"%TOOLS%\shared\jom\jom.exe" -j%CHUBBY_JOBS% release || exit /b 1
rem The viewer is a feature with a folder of its own. ChubbyLight.exe loads it.
if not exist "%VIEWER%" mkdir "%VIEWER%"
copy /y app\release\Viewer.dll "%VIEWER%\" || exit /b 1
for /r "%SRC%\libs\windows\lib\x64" %%f in (*.dll) do if /i not "%%~nxf"=="discord-rpc.dll" if /i not "%%~nxf"=="avformat-63.dll" copy /y "%%f" "%VIEWER%\" >nul || exit /b 1
if not exist "%RUN%" mkdir "%RUN%"
copy /y AntiHooking\release\AntiHooking.dll "%RUN%\" || exit /b 1
set "CHUBBY_ANTIHOOKING=%BUILD%\AntiHooking\release"
if not exist "%OUT%\launcher" mkdir "%OUT%\launcher"
cd /d "%OUT%\launcher" || exit /b 1
qmake "%SRC%\app\chubby\Launcher.pro" CONFIG+=release || exit /b 1
"%TOOLS%\shared\jom\jom.exe" -j%CHUBBY_JOBS% || exit /b 1
copy /y ChubbyLight.exe "%RUN%\" || exit /b 1
windeployqt --release --qmldir "%UI%" --qmlimporttimeout 180000 --no-translations --compiler-runtime --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler "%RUN%\ChubbyLight.exe" || exit /b 1
if not exist "%OUT%\preparer" mkdir "%OUT%\preparer"
cd /d "%OUT%\preparer" || exit /b 1
qmake "%SRC%\app\chubby\Prepare.pro" CONFIG+=release || exit /b 1
"%TOOLS%\shared\jom\jom.exe" -j%CHUBBY_JOBS% || exit /b 1
