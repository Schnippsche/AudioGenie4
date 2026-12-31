@echo off
rem The ASF test builder against the independent Python reference, ffprobe/ffmpeg and mutagen: exports the synthetic files with the hidden test and
rem checks them with tools\check\asf_reference.py --selftest.  Usage: tools\build\asf-selftest.bat [x64|x86] [debug|release]  (build first)
rem The script skips ffprobe/ffmpeg (a line starting with SKIP) when they are not on the PATH and mutagen when no Python of the launcher has it;
rem the python reference of the files runs in any case.  The interpreter is the first of 3.13, 3.12, 3.11, 3.10 that can import mutagen, else py -3.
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
set "AG4_EXPORT_DIR=%TEMP%\ag4-asf-export-%RANDOM%"
if exist "%AG4_EXPORT_DIR%" rmdir /s /q "%AG4_EXPORT_DIR%"
"%EXE%" "[.asf-builder-export]" || exit /b 1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\asf_reference.py" --selftest "%AG4_EXPORT_DIR%"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%AG4_EXPORT_DIR%"
exit /b %RC%
