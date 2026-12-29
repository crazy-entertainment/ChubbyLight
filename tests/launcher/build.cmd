@echo off
rem build.cmd <output folder> <folder containing nlohmann>
setlocal
call "%~dp0..\..\..\..\Creations\.devtools\VisualStudio2022\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1
if not exist "%~1" mkdir "%~1" || exit /b 1
cd /d "%~1" || exit /b 1
set TEMP=%CD%
set TMP=%CD%
cl /nologo /std:c++20 /EHsc /W4 /WX /MT /O2 /utf-8 /DNOMINMAX "/I%~2" "%~dp0fake_service.cpp" /Fe:FakeService.exe
