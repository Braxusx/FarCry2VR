@echo off
setlocal
if "%~1"=="" (
  echo Usage: %~nx0 NEW_STAGING_DIRECTORY
  exit /b 2
)
set "STAGE=%~f1"
if not defined PYTHON set "PYTHON=python"
"%PYTHON%" "%~dp0stage_jackalfix_vr.py" "%STAGE%" || exit /b 1
for /f "usebackq delims=" %%I in (`"%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VS=%%I"
if not defined VS exit /b 1
pushd "%STAGE%" || exit /b 1
premake5.exe vs2026 --with-version=2 || exit /b 1
"%VS%\MSBuild\Current\Bin\MSBuild.exe" -m build\FC2JackalFix.slnx /p:Configuration=Release /p:Platform=Win32 || exit /b 1
popd
