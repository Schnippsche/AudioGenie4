@echo off
rem The APE tag reference (APEv1 and APEv2) against mutagen: checks the reference's bytes with mutagen.apev2 in both directions and the key rules
rem with tools\check\ape_tag_reference.py --selftest.  Usage: tools\build\ape-tag-selftest.bat
rem The script needs mutagen in one of the Python versions of the launcher: the first of 3.13, 3.12, 3.11, 3.10 that can import it, else py -3.
setlocal
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
goto :run
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
:run
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\ape_tag_reference.py" --selftest
exit /b %ERRORLEVEL%
