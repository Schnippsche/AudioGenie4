@echo off
rem The reference of the whole file after a save in Monkey's Audio and WavPack files against mutagen: tools\check\around_audio_reference.py --selftest.
rem Usage: tools\build\around-audio-selftest.bat   (mutagen in one of the Python versions of the launcher, as for ape-tag-selftest.bat)
setlocal
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
goto :run
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
:run
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\around_audio_reference.py" --selftest
exit /b %ERRORLEVEL%
