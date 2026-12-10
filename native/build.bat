@echo off
rem Usage: build.bat [Debug|Release|RelWithDebInfo] [builddir] [--target <name>]
rem Finds Visual Studio (vswhere), enters the x64 dev environment, configures with Ninja and builds.
setlocal EnableDelayedExpansion
set "CONFIG=%~1"
if "%CONFIG%"=="" set "CONFIG=Release"

rem CMake ships outside PATH on this machine; prefer the known install, else whatever PATH has.
set "CMAKE=%ProgramFiles%\CMake\bin\cmake.exe"
if not exist "%CMAKE%" set "CMAKE=cmake"

rem vswhere must be expanded BEFORE the for block: %ProgramFiles(x86)% inside a parenthesised block breaks cmd's parser.
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" set "VSWHERE=%ProgramFiles%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (echo ERROR: vswhere.exe not found; install the Visual Studio Installer. & exit /b 1)

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSDIR=%%i"
if "%VSDIR%"=="" (echo ERROR: Visual Studio with C++ tools not found. Install Microsoft.VisualStudio.Workload.VCTools. & exit /b 1)

cd /d "%~dp0"
set "BUILDDIR=%~2"
if "%BUILDDIR%"=="" set "BUILDDIR=build\%CONFIG%"
if /i "%~3"=="--target" (set "TARGET=%~4") else (set "TARGET=")

call "%VSDIR%\VC\Auxiliary\Build\vcvars64.bat" >nul || exit /b 1

"%CMAKE%" -S . -B "%BUILDDIR%" -G Ninja -DCMAKE_BUILD_TYPE=%CONFIG% || exit /b 1
if "%TARGET%"=="" (
    "%CMAKE%" --build "%BUILDDIR%" || exit /b 1
) else (
    "%CMAKE%" --build "%BUILDDIR%" --target "%TARGET%" || exit /b 1
)
endlocal
