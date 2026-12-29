@echo off
setlocal

set "ARCH=%~1"
if "%ARCH%"=="" set "ARCH=x64"

set "ROOT=%~dp0.."
set "OUTDIR=%ROOT%\dist\windows-%ARCH%"
if not exist "%OUTDIR%" mkdir "%OUTDIR%"

if /I "%ARCH%"=="x64" (
    set "VCARG=x64"
) else if /I "%ARCH%"=="arm64" (
    set "VCARG=amd64_arm64"
) else if /I "%ARCH%"=="x86" (
    set "VCARG=amd64_x86"
) else (
    echo Unsupported architecture: %ARCH% ^(use x64, arm64, or x86^)
    exit /b 1
)

if defined VSCMD_VER goto :compile

set "VCVARS="
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if exist "%VSWHERE%" (
    for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
        if exist "%%i\VC\Auxiliary\Build\vcvarsall.bat" set "VCVARS=%%i\VC\Auxiliary\Build\vcvarsall.bat"
    )
)

if not defined VCVARS (
    for %%v in (18 2022 2019) do (
        for %%e in (BuildTools Community Professional Enterprise) do (
            if not defined VCVARS if exist "C:\Program Files (x86)\Microsoft Visual Studio\%%v\%%e\VC\Auxiliary\Build\vcvarsall.bat" set "VCVARS=C:\Program Files (x86)\Microsoft Visual Studio\%%v\%%e\VC\Auxiliary\Build\vcvarsall.bat"
            if not defined VCVARS if exist "C:\Program Files\Microsoft Visual Studio\%%v\%%e\VC\Auxiliary\Build\vcvarsall.bat" set "VCVARS=C:\Program Files\Microsoft Visual Studio\%%v\%%e\VC\Auxiliary\Build\vcvarsall.bat"
        )
    )
)

if not defined VCVARS (
    echo ERROR: Visual Studio C++ Build Tools not found.
    exit /b 1
)

call "%VCVARS%" %VCARG% >nul
if errorlevel 1 exit /b 1

:compile
cl /nologo /utf-8 /std:c++17 /O2 /MT /W4 /EHsc /DUNICODE /D_UNICODE ^
    "%ROOT%\src\windows\main_win.cpp" ^
    /Fe:"%OUTDIR%\SnowfallOverlay.exe" ^
    /Fo:"%OUTDIR%\main_win.obj" ^
    /link /SUBSYSTEM:WINDOWS

set "ERR=%errorlevel%"
if exist "%OUTDIR%\main_win.obj" del /q "%OUTDIR%\main_win.obj"
exit /b %ERR%
