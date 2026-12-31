@echo off
rem Builds the callers of the C ABI for one architecture and configuration, runs them and compares their output with tests\abi\expected.txt.
rem Usage: tools\build\run-abi-callers.bat [x64|x86] [debug|release]     (build the library first: tools\build\build.bat)
rem Prints "PASS <caller>", "FAIL <caller>" or "SKIP <caller> (reason)" per caller; the exit code is the number of FAILs.
setlocal EnableExtensions EnableDelayedExpansion
set "A=%~1"
if "%A%"=="" set "A=x64"
set "C=%~2"
if "%C%"=="" set "C=debug"
if /i "%C%"=="debug" (set "CFG=Debug") else (set "CFG=Release")
for %%I in ("%~dp0..\..") do set "AG4_ROOT=%%~fI"
set "AG4_BIN=%AG4_ROOT%\build\win-%A%\bin\%CFG%"
set "AG4_LIB=%AG4_ROOT%\build\win-%A%\lib\%CFG%"
set "AG4_OUT=%AG4_ROOT%\build\abi-callers\win-%A%-%C%"
set "AG4_EXPECTED=%AG4_ROOT%\tests\abi\expected.txt"
set "AG4_FAILS=0"

if not exist "%AG4_BIN%\ag4.dll" (
  echo FAIL setup: %AG4_BIN%\ag4.dll does not exist, build the library first
  exit /b 1
)
if exist "%AG4_OUT%" rmdir /s /q "%AG4_OUT%"
mkdir "%AG4_OUT%"
copy /y "%AG4_BIN%\ag4.dll" "%AG4_OUT%\ag4.dll" >nul

call "%~dp0vsenv.bat" %A%
if errorlevel 1 (
  echo FAIL setup: vcvarsall %A% failed
  exit /b 1
)

rem ---- the C caller (MSVC, linked against the import library)
cl /nologo /W4 /WX /TC /I"%AG4_ROOT%\include" "%AG4_ROOT%\tests\abi\caller.c" /Fe"%AG4_OUT%\caller-c.exe" /Fo"%AG4_OUT%\caller-c.obj" /link /INCREMENTAL:NO "%AG4_LIB%\ag4.lib" >"%AG4_OUT%\caller-c.build.txt" 2>&1
if errorlevel 1 (
  echo FAIL c: the caller does not build
  type "%AG4_OUT%\caller-c.build.txt"
  set /a AG4_FAILS+=1
) else (
  set "AG4_CMD="%AG4_OUT%\caller-c.exe""
  call :run c
)

rem ---- the C# caller: compiled in memory and run inside Windows PowerShell of the same architecture (x64 and arm64: System32, x86: SysWOW64).
rem      No new executable is written: the antivirus program of the development machine stops freshly built executables of this kind.
if /i "%A%"=="x86" (set "AG4_PS=%SystemRoot%\SysWOW64\WindowsPowerShell\v1.0\powershell.exe") else (set "AG4_PS=%SystemRoot%\System32\WindowsPowerShell\v1.0\powershell.exe")
if not exist "%AG4_PS%" (
  echo SKIP cs: %AG4_PS% not found
) else (
  set "AG4_CMD="%AG4_PS%" -NoProfile -ExecutionPolicy Bypass -File "%AG4_ROOT%\tools\build\run-cs-caller.ps1" "%AG4_OUT%\ag4.dll" "%AG4_ROOT%\tests\abi\Caller.cs""
  call :run cs
)

rem ---- the Python caller (ctypes).  The Python must have the architecture of the library: x64 and arm64 use the newest Python of the launcher (py -3),
rem      x86 needs AG4_PYTHON_X86 (the full path of a 32-bit python.exe; the CI sets it after setup-python).  This machine has no 32-bit Python:
rem      a skip is not a pass, the summary of check-all.bat counts it separately.
set "AG4_PYTHON="
if /i "%A%"=="x86" (
  if defined AG4_PYTHON_X86 set "AG4_PYTHON="%AG4_PYTHON_X86%""
) else (
  set "AG4_PYTHON=py -3"
)
if defined AG4_PYTHON (
  set "AG4_CMD=!AG4_PYTHON! -I "%AG4_ROOT%\tests\abi\caller.py" "%AG4_OUT%\ag4.dll""
  call :run py
) else (
  echo SKIP py: no 32-bit Python is installed ^(set AG4_PYTHON_X86^)
)

exit /b %AG4_FAILS%

rem ---- :run <name>: runs the command line in AG4_CMD from the directory that holds ag4.dll and compares its output with the expected file
:run
set "AG4_NAME=%~1"
pushd "%AG4_OUT%"
cmd /c "!AG4_CMD!" >"%AG4_OUT%\caller-%AG4_NAME%.out" 2>"%AG4_OUT%\caller-%AG4_NAME%.err"
set "AG4_RC=!ERRORLEVEL!"
popd
fc /b "%AG4_EXPECTED%" "%AG4_OUT%\caller-%AG4_NAME%.out" >nul 2>&1
if errorlevel 1 (
  echo FAIL !AG4_NAME!: exit code !AG4_RC!, the output differs from tests\abi\expected.txt
  type "%AG4_OUT%\caller-%AG4_NAME%.err"
  fc /n "%AG4_EXPECTED%" "%AG4_OUT%\caller-%AG4_NAME%.out"
  set /a AG4_FAILS+=1
) else (
  echo PASS !AG4_NAME!
)
exit /b 0
