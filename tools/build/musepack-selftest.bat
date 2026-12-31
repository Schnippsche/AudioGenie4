@echo off
rem The independent Python Musepack reference against the Musepack tools (mpcenc, mpcdec, mpcchap, mpc2sv8), ffprobe and mutagen: tools\check\musepack_reference.py --selftest.
rem Usage: tools\build\musepack-selftest.bat   (prints SKIP for what is not on the PATH or not installed)
setlocal
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
goto :run
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
:run
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\musepack_reference.py" --selftest
exit /b %ERRORLEVEL%
