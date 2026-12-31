@echo off
rem The independent Python WavPack reference: (1) against FFmpeg-made files, ffprobe and mutagen (tools\check\wavpack_reference.py --selftest), and
rem (2) against the synthetic files of the C++ test builder (tests/support/wavpack_builder.hpp): the hidden test exports them with a JSON sidecar of the
rem expected values, and tools\check\wavpack_reference.py --builder-selftest compares the reference, ffprobe and mutagen with it.
rem Usage: tools\build\wavpack-selftest.bat [x64|x86] [debug|release]   (build first; part 2 needs ag4_tests.exe)
rem        tools\build\wavpack-selftest.bat <dir-or-file with .wv files>   (only part 1, on those files)
rem The script skips ffprobe (a SKIP note) when it is not on the PATH and mutagen when no Python of the launcher has it.
setlocal
set "A=%~1"
set "ONLY1="
if not "%~1"=="" if exist "%~1" set "ONLY1=1"
if "%A%"=="" set "A=x64"
set "C=%~2"
if "%C%"=="" set "C=debug"
set "ROOT=%~dp0..\.."
set "EXE=%ROOT%\build\win-%A%\bin\Debug\ag4_tests.exe"
if /i "%C%"=="release" set "EXE=%ROOT%\build\win-%A%\bin\Release\ag4_tests.exe"
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
goto :run
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
:run
if defined ONLY1 goto :only1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\wavpack_reference.py" --selftest
set "RC1=%ERRORLEVEL%"
set "AG4_EXPORT_DIR=%TEMP%\ag4-wavpack-export-%RANDOM%"
if exist "%AG4_EXPORT_DIR%" rmdir /s /q "%AG4_EXPORT_DIR%"
"%EXE%" "[.wavpack-builder-export]" || exit /b 1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\wavpack_reference.py" --builder-selftest "%AG4_EXPORT_DIR%"
set "RC2=%ERRORLEVEL%"
rmdir /s /q "%AG4_EXPORT_DIR%"
if not "%RC1%"=="0" exit /b %RC1%
exit /b %RC2%
:only1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\wavpack_reference.py" --selftest "%~1"
exit /b %ERRORLEVEL%
