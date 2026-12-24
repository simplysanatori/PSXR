@echo off
rem SPDX-License-Identifier: GPL-3.0-or-later
rem Runs a script of this folder in Git's bash with Visual Studio's x64 tools set up:
rem   scripts\pcvr\windows.bat scripts/pcvr/build.sh build app
rem The program and the PS1 core need LLVM's clang-cl, the PSP core and the libraries Visual Studio's cl.
setlocal enabledelayedexpansion
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
rem Visual Studio 2022 first, as build-dependencies.bat does.
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -version "[17,18)" -latest -property installationPath`) do set "VS=%%i"
if not defined VS for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -property installationPath`) do set "VS=%%i"
if not defined VS (
  echo windows.bat: no Visual Studio
  exit /b 1
)
call "%VS%\VC\Auxiliary\Build\vcvars64.bat" || exit /b 1
if exist "%ProgramFiles%\LLVM\bin\clang-cl.exe" set "PATH=%ProgramFiles%\LLVM\bin;%PATH%"
"%ProgramFiles%\Git\bin\bash.exe" %*
exit /b %ERRORLEVEL%
