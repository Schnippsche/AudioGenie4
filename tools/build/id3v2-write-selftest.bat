@echo off
rem The ID3v2 serializer against mutagen (tools\check\id3v2_write_selftest.py): (1) tags written from nothing by the C++ code are read by mutagen.id3 and
rem walked by an independent parser of the structure, (2) tags written by mutagen or built by hand (unsynchronised, v2.2, extended header, footer, plain
rem v2.4 sizes) are rewritten by the C++ code with an edit, and mutagen must read the changed fields and the untouched frames.  The hidden test
rem `[.id3v2-write-export]` of ag4_tests.exe does the writing, the Python script the preparing of the inputs and the checking.
rem Usage: tools\build\id3v2-write-selftest.bat [x64|x86] [debug|release]   (build first; it needs ag4_tests.exe)
rem AG4_TESTS_EXE overrides the path of ag4_tests.exe.  The script prints SKIP when no Python of the launcher has mutagen.
setlocal
set "A=%~1"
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
"%SystemRoot%\py.exe" %PYV% -I -c "import mutagen" >nul 2>&1 || (echo SKIP mutagen is not installed: the ID3v2 writer is not compared with it & exit /b 0)
rem the APIC reference of step 5 (apic_body against mutagen in both directions and its tag-level cases): Python only, needs no export
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\id3v2_write_selftest.py" --selftest-apic || exit /b 1
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\id3v2_write_selftest.py" --selftest-rating || exit /b 1
set "AG4_EXPORT_DIR=%TEMP%\ag4-id3v2-write-export-%RANDOM%"
if exist "%AG4_EXPORT_DIR%" rmdir /s /q "%AG4_EXPORT_DIR%"
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\id3v2_write_selftest.py" prepare "%AG4_EXPORT_DIR%" || exit /b 1
"%EXE%" "[.id3v2-write-export]" || (rmdir /s /q "%AG4_EXPORT_DIR%" & exit /b 1)
"%SystemRoot%\py.exe" %PYV% -I "%~dp0..\check\id3v2_write_selftest.py" check "%AG4_EXPORT_DIR%"
set "RC=%ERRORLEVEL%"
rmdir /s /q "%AG4_EXPORT_DIR%"
exit /b %RC%
