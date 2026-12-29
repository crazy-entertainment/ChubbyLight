@echo off
setlocal
call "%~dp0..\..\..\..\Creations\.devtools\VisualStudio2022\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
rem These programs ask for administrator rights from any folder. 0x800 loads libraries from System32 only. Their own
rem manifest keeps Windows from following one, or a .local folder, that another program left beside them.
set "SAFE=/DEPENDENTLOADFLAG:0x800 /MANIFEST:EMBED"
set "LIBS=bcrypt.lib advapi32.lib user32.lib gdi32.lib shell32.lib ole32.lib oleaut32.lib uuid.lib"
rc /nologo /i "%~dp0..\..\client\ui\art" /fo ChubbyLight.res "%~dp0..\..\client\ChubbyLight.rc" || exit /b 1
cl /nologo /utf-8 /std:c++20 /EHsc /W4 /WX /MT /O2 /I. "%~dp0..\..\packaging\package.cpp" "%~dp0..\..\packaging\windows_install.cpp" /Fe:Runner.exe ChubbyLight.res /link %SAFE% %LIBS% /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup || exit /b 1
cl /nologo /utf-8 /std:c++20 /EHsc /W4 /WX /MT /O2 /I. /DCHUBBY_PUBLISHER /Fo:Publisher.obj "%~dp0..\..\packaging\package.cpp" /Fe:Publisher.exe ChubbyLight.res /link %SAFE% bcrypt.lib advapi32.lib user32.lib gdi32.lib /SUBSYSTEM:WINDOWS /ENTRY:wmainCRTStartup
exit /b %errorlevel%
