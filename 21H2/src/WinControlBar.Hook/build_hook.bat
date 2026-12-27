@echo off
setlocal
set "ARCH=%~1"
if "%ARCH%"=="" set "ARCH=x64"

if /I "%ARCH%"=="arm64" (
    set "VSCMD_ARCH=arm64"
    set "OUT_SUB=arm64"
) else (
    set "VSCMD_ARCH=amd64"
    set "OUT_SUB=x64"
)

call "C:\Program Files (x86)\Microsoft Visual Studio\2022\BuildTools\Common7\Tools\VsDevCmd.bat" -arch=%VSCMD_ARCH% -host_arch=amd64 >nul
if errorlevel 1 exit /b 1

set "SRC_DIR=%~dp0"
set "OUT_DIR=%~dp0..\..\build\native\%OUT_SUB%"
if not exist "%OUT_DIR%" mkdir "%OUT_DIR%"

pushd "%SRC_DIR%"
echo === Building WinControlBar.Hook.dll (%OUT_SUB%, UTF-8) ===
cl /nologo /std:c++20 /utf-8 /EHsc /O2 /LD /MD /DUNICODE /D_UNICODE ^
    /Fo"%OUT_DIR%\\" ^
    config.cpp hook_tap.cpp ^
    /link /DEF:WinControlBar.Hook.def /OUT:"%OUT_DIR%\WinControlBar.Hook.dll"
set ERR=%ERRORLEVEL%
popd
if %ERR% neq 0 exit /b %ERR%
echo === Built %OUT_DIR%\WinControlBar.Hook.dll ===
