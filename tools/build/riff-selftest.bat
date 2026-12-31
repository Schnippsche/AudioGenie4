@echo off
rem The RIFF/AIFF test builder against ffprobe: exports the synthetic files with the hidden test and checks them with
rem tools\check\riff_reference.py --selftest.  Usage: tools\build\riff-selftest.bat [x64|x86] [debug|release]  (build first)
rem Then --selftest-write: WAV and AIFF/AIFF-C files built by the reference, saved through the C API of ag4.dll (x64 only) and checked against the reference,
rem ffprobe and mutagen; the output names the count of the WAV saves and of the AIFF saves.
rem Last --selftest-wav-tags and --selftest-aiff-tags (no binary: the per-tag rules of the INFO list, and of the AIFF text runs, and the layout of a form with
rem removals against ffprobe and mutagen), also on x86.  The interpreter is the first of 3.13, 3.12, 3.11, 3.10 that can import mutagen, else py -3.
rem Skipped (exit code 0, a line starting with SKIP) when ffprobe is not on the PATH.
setlocal
set "A=%~1"
if "%A%"=="" set "A=x64"
set "C=%~2"
if "%C%"=="" set "C=debug"
set "PROBE="
for %%X in (ffprobe.exe) do set "PROBE=%%~$PATH:X"
if "%PROBE%"=="" (
  echo SKIP riff builder vs ffprobe: ffprobe was not found on the PATH
  exit /b 0
)
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
set "ROOT=%~dp0..\.."
set "EXE=%ROOT%\build\win-%A%\bin\%C%\ag4_tests.exe"
if /i "%C%"=="debug" set "EXE=%ROOT%\build\win-%A%\bin\Debug\ag4_tests.exe"
if /i "%C%"=="release" set "EXE=%ROOT%\build\win-%A%\bin\Release\ag4_tests.exe"
set "AG4_EXPORT_DIR=%TEMP%\ag4-riff-export-%RANDOM%"
if exist "%AG4_EXPORT_DIR%" rmdir /s /q "%AG4_EXPORT_DIR%"
"%EXE%" "[.riff-builder-export]" || exit /b 1
"%SystemRoot%\py.exe" -3 -I "%~dp0..\check\riff_reference.py" --selftest "%AG4_EXPORT_DIR%"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%AG4_EXPORT_DIR%"
if /i not "%A%"=="x64" (echo SKIP --selftest-write ^(x86: the interpreter is 64 bit^) & goto wavtags)
set "DLL=%ROOT%\build\win-%A%\bin\Debug\ag4.dll"
if /i "%C%"=="release" set "DLL=%ROOT%\build\win-%A%\bin\Release\ag4.dll"
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\riff_reference.py" --selftest-write "%DLL%"
if errorlevel 1 set "RC=1"
:wavtags
rem The per-tag rules of writing in WAV files (step 4b): the reference against ffprobe and mutagen, no binary needed.
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\riff_reference.py" --selftest-wav-tags
if errorlevel 1 set "RC=1"
rem The per-tag rules of writing in AIFF files (step 4c): the text runs, COMT and the layout of the windows against ffprobe and mutagen, no binary needed.
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\riff_reference.py" --selftest-aiff-tags
if errorlevel 1 set "RC=1"
exit /b %RC%
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
