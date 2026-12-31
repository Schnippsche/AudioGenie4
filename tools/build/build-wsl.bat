@echo off
rem Builds and tests AG4 on Linux inside WSL2.  Usage: tools\build\build-wsl.bat [debug|release]
setlocal
set "C=%~1"
if "%C%"=="" set "C=debug"
set "D=%AG4_WSL_DISTRO%"
if "%D%"=="" set "D=Ubuntu"
set "ROOT=%~dp0..\.."
for /f "delims=" %%i in ('wsl -d %D% -- wslpath -a "%ROOT%"') do set "LROOT=%%i"
wsl -d %D% -- sh "%LROOT%/tools/build/build-linux.sh" %C% %2
