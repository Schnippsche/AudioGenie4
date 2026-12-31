@echo off
rem The reference for writing MP4 files (tools\check\mp4_reference.py --selftest-write) against FFmpeg, ffprobe and mutagen.  Needs no build.
rem Usage: tools\build\mp4-write-selftest.bat
rem ffmpeg and ffprobe must be on the PATH; the interpreter is the first of 3.13, 3.12, 3.11, 3.10 that can import mutagen, else py -3.
setlocal
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
goto :run
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
:run
set "DIR=%TEMP%\ag4-mp4-write-%RANDOM%"
if exist "%DIR%" rmdir /s /q "%DIR%"
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\mp4_reference.py" --selftest-write "%DIR%"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%DIR%"
if "%RC%"=="0" (echo PASS) else (echo FAIL)
exit /b %RC%
