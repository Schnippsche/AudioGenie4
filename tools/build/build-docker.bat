@echo off
rem Builds and tests AG4 on big-endian Linux: s390x under QEMU in Docker Desktop.  Usage: tools\build\build-docker.bat [release|debug|both]
rem (default release; from scratch the compiling under QEMU takes about 21 minutes, the tests about 1 minute; debug as long again).  Prints "SKIP docker: ..." and exits 0 when docker or its daemon is not there.
rem The image ag4-s390x is built from tools\docker\s390x.Dockerfile each time (cached by docker, so a few seconds when unchanged); the build
rem tree is the volume ag4-build-s390x (incremental).  The source tree is mounted read-only.
setlocal
where docker >nul 2>&1 || (echo SKIP docker: the docker command is not installed& exit /b 0)
docker info >nul 2>&1 || (echo SKIP docker: the docker daemon does not answer& exit /b 0)
set "root=%~dp0..\.."
for %%I in ("%root%") do set "root=%%~fI"
docker build -q --platform linux/s390x -t ag4-s390x -f "%root%\tools\docker\s390x.Dockerfile" "%root%\tools\docker" || exit /b 1
docker run --rm --platform linux/s390x -v "%root%:/src:ro" -v ag4-build-s390x:/build -e AG4_BUILD_DIR=/build/ag4 ag4-s390x sh /src/tools/build/docker-inside.sh %1
exit /b %ERRORLEVEL%
