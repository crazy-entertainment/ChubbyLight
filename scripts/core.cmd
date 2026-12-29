@echo off
setlocal
for %%i in ("%~dp0..\..\..") do set "WORK=%%~fi"
set "OUT=%WORK%\CreationsFinal\.devtools\ChubbyLight"
set "BUILD=%OUT%\m5\build"
if not exist "%BUILD%" mkdir "%BUILD%" || exit /b 1
set "TEMP=%BUILD%"
set "TMP=%BUILD%"
call "%WORK%\Creations\.devtools\VisualStudio2022\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
set "LIBS=%OUT%\deps\moonlight-v19"
set "PATH=%LIBS%\lib\x64;%PATH%"
cmake -S "%~dp0..\core" -B "%BUILD%" -G Ninja -DCMAKE_BUILD_TYPE=Release "-DCLIENT_DEPS=%LIBS%" "-DBOOST_SRC=%OUT%\build\sunshine\_deps\boost-src" "-DJSON_DIR=%OUT%\..\shared\msys64\ucrt64\include\nlohmann" || exit /b 1
cmake --build "%BUILD%" --parallel 8 || exit /b 1
ctest --test-dir "%BUILD%" --output-on-failure --parallel 8
exit /b %errorlevel%
