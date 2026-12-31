@echo off
rem Everything the project checks, one step after the other, one table.  Usage: tools\build\check-all.bat [-Quick] [-Only <regex>] [-NoLinux] [-Docker]
rem See check-all.ps1 for the options and for the roots of the file system tests.  The exit code is the number of FAILed steps.
"%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe" -NoProfile -ExecutionPolicy Bypass -File "%~dp0check-all.ps1" %*
exit /b %ERRORLEVEL%
