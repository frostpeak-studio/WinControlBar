@echo off
setlocal
cd /d "%~dp0"

set "ARCH=%~1"
if "%ARCH%"=="" set "ARCH=x64"

if /I "%ARCH%"=="arm64" (
    set "DOTNET_PLAT=ARM64"
    set "DOTNET_RID=win-arm64"
) else (
    set "DOTNET_PLAT=x64"
    set "DOTNET_RID=win-x64"
)

echo ========================================
echo  1/2 Building WinControlBar.Hook.dll (%ARCH%)
echo ========================================
call "src\WinControlBar.Hook\build_hook.bat" %ARCH%
if errorlevel 1 exit /b 1

echo ========================================
echo  2/2 Publishing WinControlBar.App (%DOTNET_PLAT% / %DOTNET_RID%)
echo ========================================
dotnet publish "src\WinControlBar.App\WinControlBar.App.csproj" -c Release -r %DOTNET_RID% --self-contained true -p:Platform=%DOTNET_PLAT%
if errorlevel 1 exit /b 1

echo ========================================
echo  BUILD COMPLETE (%ARCH%)!
echo ========================================
