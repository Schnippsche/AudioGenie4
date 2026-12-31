@echo off
rem Builds and tests AG4 on Linux inside WSL2.  Usage: tools\build\build-wsl.bat [debug|release]
rem AG4_WSL_HOME: another home directory inside WSL for the build trees (a second checkout needs its own).
setlocal
set "C=%~1"
if "%C%"=="" set "C=debug"
set "D=%AG4_WSL_DISTRO%"
if "%D%"=="" set "D=Ubuntu"
set "ROOT=%~dp0..\.."
for /f "delims=" %%i in ('wsl -d %D% -- wslpath -a "%ROOT%"') do set "LROOT=%%i"
set "E="
if not "%AG4_WSL_HOME%"=="" set "E=env HOME=%AG4_WSL_HOME%"
wsl -d %D% -- %E% sh "%LROOT%/tools/build/build-linux.sh" %C% %2
