@echo off
setlocal
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo vswhere.exe not found. Run scripts\setup-toolchain.ps1 -Install first.
    exit /b 1
)
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSINSTALL=%%i"
if not defined VSINSTALL (
    echo Visual Studio C++ Build Tools not found.
    exit /b 1
)
call "%VSINSTALL%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

if exist "%ProgramFiles%\CMake\bin\cmake.exe" set "PATH=%ProgramFiles%\CMake\bin;%PATH%"
if exist "%LOCALAPPDATA%\Microsoft\WinGet\Links\ninja.exe" set "PATH=%LOCALAPPDATA%\Microsoft\WinGet\Links;%PATH%"

set "PRESET=%~1"
if "%PRESET%"=="" set "PRESET=x64-debug"

pushd "%~dp0.."
cmake --preset %PRESET% || exit /b 1
cmake --build --preset %PRESET% || exit /b 1
if "%PRESET%"=="x64-debug" (
    ctest --preset %PRESET% --output-on-failure || exit /b 1
)
popd
