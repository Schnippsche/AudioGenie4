@echo off
rem The independent Python Ogg reference: (1) against FFmpeg-made files, ffprobe and mutagen (tools\check\ogg_reference.py --selftest), and
rem (2) against the synthetic files of the C++ test builder (tests/support/ogg_builder.hpp): the hidden test exports them with a JSON sidecar of the
rem expected values, and tools\check\ogg_builder_selftest.py compares the reference, ffprobe and mutagen with it.
rem Usage: tools\build\ogg-selftest.bat [x64|x86] [debug|release]   (build first; part 2 needs ag4_tests.exe)
rem        tools\build\ogg-selftest.bat <dir-or-file with Ogg files>   (only part 1 on those files: the reference's analysis, one line per file)
rem AG4_TESTS_EXE overrides the path of ag4_tests.exe.  The script skips ffprobe (a SKIP note) when it is not on the PATH and mutagen when no Python
rem of the launcher has it.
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
if defined AG4_TESTS_EXE set "EXE=%AG4_TESTS_EXE%"
set "PYV=-3"
for %%V in (-3.13 -3.12 -3.11 -3.10) do call :try %%V
goto :run
:try
if not "%PYV%"=="-3" exit /b 0
"%SystemRoot%\py.exe" %1 -I -c "import mutagen" >nul 2>&1 && set "PYV=%1"
exit /b 0
:run
if defined ONLY1 goto :only1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\ogg_reference.py" --selftest
set "RC1=%ERRORLEVEL%"
set "AG4_EXPORT_DIR=%TEMP%\ag4-ogg-export-%RANDOM%"
if exist "%AG4_EXPORT_DIR%" rmdir /s /q "%AG4_EXPORT_DIR%"
"%EXE%" "[.ogg-builder-export]" || exit /b 1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\ogg_builder_selftest.py" "%AG4_EXPORT_DIR%"
set "RC2=%ERRORLEVEL%"
rmdir /s /q "%AG4_EXPORT_DIR%"
if not "%RC1%"=="0" exit /b %RC1%
exit /b %RC2%
:only1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\ogg_reference.py" analyze "%~1"
exit /b %ERRORLEVEL%
