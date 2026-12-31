@echo off
rem The FLAC test builder against ffprobe and the reference decoder: exports the synthetic files with the hidden test and checks them with
rem tools\check\flac_reference.py --selftest.  Usage: tools\build\flac-selftest.bat [x64|x86] [debug|release]  (build first)
rem The script skips ffprobe (a line starting with SKIP) when it is not on the PATH, and `flac -t` (run in WSL, distribution Ubuntu) when WSL or
rem `flac` is not available; the python reference of the files runs in any case.
rem Then --selftest-write: FLAC files made by ffmpeg and metaflac (WSL), edited and saved through the C API of ag4.dll (x64 only: the interpreter is
rem 64 bit) and checked against the reference model, `flac -t`, `metaflac`, mutagen and ffprobe.  The interpreter is the first of 3.13, 3.12, 3.11, 3.10
rem that can import mutagen, else py -3.
rem Then --selftest-tags: the reference of writing per tag (comment changes, chain rewrites with removals) against `flac -t`, `metaflac` and mutagen.
rem --selftest-tags also holds the picture vectors of step 5 (the PICTURE block, changed and new runs of PICTURE blocks): `metaflac --list` with every picture
rem field, mutagen `FLAC.pictures` and ffprobe's attached_pic streams.
setlocal
set "A=%~1"
if "%A%"=="" set "A=x64"
set "C=%~2"
if "%C%"=="" set "C=debug"
set "ROOT=%~dp0..\.."
set "EXE=%ROOT%\build\win-%A%\bin\%C%\ag4_tests.exe"
if /i "%C%"=="debug" set "EXE=%ROOT%\build\win-%A%\bin\Debug\ag4_tests.exe"
if /i "%C%"=="release" set "EXE=%ROOT%\build\win-%A%\bin\Release\ag4_tests.exe"
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
goto :run
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
:run
set "AG4_EXPORT_DIR=%TEMP%\ag4-flac-export-%RANDOM%"
if exist "%AG4_EXPORT_DIR%" rmdir /s /q "%AG4_EXPORT_DIR%"
"%EXE%" "[.flac-builder-export]" || exit /b 1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\flac_reference.py" --selftest "%AG4_EXPORT_DIR%"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%AG4_EXPORT_DIR%"
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\flac_reference.py" --selftest-tags
if errorlevel 1 set "RC=1"
if /i not "%A%"=="x64" (echo SKIP --selftest-write ^(x86: the interpreter is 64 bit^) & exit /b %RC%)
set "DLL=%ROOT%\build\win-%A%\bin\Debug\ag4.dll"
if /i "%C%"=="release" set "DLL=%ROOT%\build\win-%A%\bin\Release\ag4.dll"
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\flac_reference.py" --selftest-write "%DLL%"
if errorlevel 1 set "RC=1"
exit /b %RC%
