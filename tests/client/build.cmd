@echo off
rem build.cmd <output folder>. Tests the numbers over a stream and leaves pictures of them in the folder, with components-test.exe for Test-Components.ps1.
setlocal
set ROOT=%~dp0..\..\..\..
set QT=%ROOT%\CreationsFinal\.devtools\shared\qt\6.12.0\msvc2022_64
call "%ROOT%\Creations\.devtools\VisualStudio2022\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist "%~1" mkdir "%~1" || exit /b 1
cd /d "%~1" || exit /b 1
set TEMP=%CD%
set TMP=%CD%
cl /nologo /std:c++20 /EHsc /W4 /WX /MD /O2 /utf-8 /permissive- /Zc:__cplusplus /DNOMINMAX "/I%~dp0..\..\client" /external:W0 "/external:I%QT%\include" "/external:I%QT%\include\QtCore" "/external:I%QT%\include\QtGui" ^
    "%~dp0statistics_test.cpp" "%~dp0..\..\client\Statistics.cpp" /Fe:statistics-test.exe /link "/LIBPATH:%QT%\lib" Qt6Core.lib Qt6Gui.lib || exit /b 1
"%QT%\bin\moc.exe" "%~dp0..\..\client\Components.h" -o moc_Components.cpp || exit /b 1
cl /nologo /std:c++20 /EHsc /W4 /WX /MD /O2 /utf-8 /permissive- /Zc:__cplusplus /DNOMINMAX "/I%~dp0..\..\client" /external:W0 "/external:I%QT%\include" "/external:I%QT%\include\QtCore" "/external:I%QT%\include\QtNetwork" ^
    "%~dp0components_test.cpp" "%~dp0..\..\client\Components.cpp" moc_Components.cpp /Fe:components-test.exe /link "/LIBPATH:%QT%\lib" Qt6Core.lib Qt6Network.lib || exit /b 1
set PATH=%QT%\bin;%PATH%
set QT_QPA_PLATFORM=offscreen
set QT_QPA_FONTDIR=%SystemRoot%\Fonts
.\statistics-test.exe .
