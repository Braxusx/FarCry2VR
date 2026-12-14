@echo off
setlocal
set "MOD_TITLE=Far Cry 2 Jackal Fix"
set "MOD_NAME=FC2JackalFix"
title %MOD_TITLE% - Build
cd /d "%~dp0"
echo.
echo   %MOD_TITLE%
echo   ====================
echo.

rem Use "build.bat debug" for the debug build
set "CONFIG=Release"
if /i "%~1"=="debug" set "CONFIG=Debug"
rem premake reads FC2DIR with a trailing slash, so it is never set here
set "GAMEDIR=%ProgramFiles(x86)%\Steam\steamapps\common\Far Cry 2"
if defined FC2DIR set "GAMEDIR=%FC2DIR%"
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

rem Toolchain
echo [1/3] Toolchain
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find MSBuild\**\Bin\MSBuild.exe`) do set "MSBUILD=%%i"
if not defined MSBUILD (
    echo       Visual Studio with the C++ workload was not found.
    echo       Install Visual Studio Community and tick "Desktop development with C++".
    goto :fail
)
where git >nul 2>nul || (echo       git was not found: https://git-scm.com/download/win & goto :fail)
echo       %MSBUILD%

rem Project
echo [2/3] Project
if not exist external\SDL\include\SDL3\SDL.h (
    echo       fetching submodules ...
    git submodule update --init --recursive || goto :fail
)
rem premake stamps the time into every file's defines, so it only runs when the file list or premake5.lua changes
set "LIST=build\sources.txt"
set "REGEN="
if not exist build mkdir build
(for %%F in (premake5.lua) do echo %%~tzF) > "%LIST%.new"
dir /b /s /a-d source data\bin\plugins >> "%LIST%.new"
fc /b "%LIST%.new" "%LIST%" >nul 2>nul || set "REGEN=1"
if not exist build\%MOD_NAME%.vcxproj set "REGEN=1"
if defined REGEN (
    premake5.exe vs2026 >nul || goto :fail
    move /y "%LIST%.new" "%LIST%" >nul
    echo       project generated, full build
) else (
    del "%LIST%.new"
    echo       project up to date
)

rem Build
echo [3/3] %CONFIG% build
"%MSBUILD%" build\%MOD_NAME%.vcxproj /nologo /m /v:m /p:Configuration=%CONFIG% /p:Platform=Win32 || goto :fail

echo.
echo   %MOD_TITLE% built.
echo   bin\%MOD_NAME%.asi
if not exist "%GAMEDIR%\bin\FarCry2.exe" (
    echo   Game not found, copy it to bin\plugins in the game folder or set FC2DIR.
    echo.
    goto :done
)
echo   copied to %GAMEDIR%\bin\plugins
echo.
if defined CI exit /b 0
choice /c YN /n /m "  Play now? [Y/N] "
if not errorlevel 2 (start "" /d "%GAMEDIR%\bin" "%GAMEDIR%\bin\FarCry2.exe") else (pause)
exit /b 0

:done
if not defined CI pause
exit /b 0

:fail
echo.
echo   BUILD FAILED. Read the last message above.
echo.
if not defined CI pause
exit /b 1
