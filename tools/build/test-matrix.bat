@echo off
rem Runs the file system tests ([fs]) on the directories given as arguments.
rem Usage: tools\build\test-matrix.bat [x64|x86] root1 [root2 ...]
rem Other Catch2 arguments: set AG4_TEST_ARGS first (default: [fs]).
setlocal EnableDelayedExpansion
set "A="
set "ROOTS="
for %%R in (%*) do (
  if not defined A (set "A=%%~R") else (if defined ROOTS (set "ROOTS=!ROOTS!;%%~R") else (set "ROOTS=%%~R"))
)
if not defined A set "A=x64"
if not defined AG4_TEST_ARGS set "AG4_TEST_ARGS=[fs]"
set "AG4_TEST_DIRS=!ROOTS!"
"%~dp0..\..\build\win-%A%\bin\Debug\ag4_tests.exe" %AG4_TEST_ARGS%
