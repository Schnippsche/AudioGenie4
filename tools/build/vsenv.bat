@echo off
rem Sets up the Visual Studio build environment (compiler, linker, CMake, Ninja) for one architecture.
rem Usage: call tools\build\vsenv.bat <x64|x86|arm64>      Not run with setlocal: the environment stays set in the caller.
rem Finds the newest Visual Studio with the C++ tools through vswhere (the hosted runners have the Enterprise edition, the development machine
rem the Community edition).  AG4_VCVARSALL (the full path of vcvarsall.bat) overrides the search.
rem No parenthesized blocks around paths: %ProgramFiles(x86)% contains a closing parenthesis that would end such a block.
set "AG4_VCVARS="
if defined AG4_VCVARSALL set "AG4_VCVARS=%AG4_VCVARSALL%"
if not defined AG4_VCVARS call :find
if not defined AG4_VCVARS if exist "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat" set "AG4_VCVARS=C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvarsall.bat"
if not defined AG4_VCVARS echo vsenv: no Visual Studio with the C++ tools was found 1>&2
if not defined AG4_VCVARS exit /b 1
call "%AG4_VCVARS%" %1 >nul
exit /b %ERRORLEVEL%

:find
set "AG4_VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%AG4_VSWHERE%" exit /b 0
set "PATH=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer;%PATH%"
for /f "usebackq delims=" %%I in (`"%AG4_VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "AG4_VCVARS=%%I\VC\Auxiliary\Build\vcvarsall.bat"
exit /b 0
