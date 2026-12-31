@echo off
rem Configures, builds and tests AG4.  Usage: tools\build\build.bat [x64|x86] [debug|release]
setlocal
set "A=%~1"
if "%A%"=="" set "A=x64"
set "C=%~2"
if "%C%"=="" set "C=debug"
call "%~dp0vsenv.bat" %A% || exit /b 1
pushd "%~dp0..\.."
cmake --preset win-%A% || (popd & exit /b 1)
cmake --build --preset win-%A%-%C% || (popd & exit /b 1)
rem the parts of the suite side by side: one per processor, at most 8
if not defined AG4_TEST_JOBS set "AG4_TEST_JOBS=%NUMBER_OF_PROCESSORS%" & if %NUMBER_OF_PROCESSORS% GTR 8 set "AG4_TEST_JOBS=8"
ctest --preset win-%A%-%C% -j %AG4_TEST_JOBS% || (popd & exit /b 1)
popd
