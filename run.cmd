@echo off
setlocal EnableExtensions

set "ROOT_DIR=%~dp0"
if "%ROOT_DIR:~-1%"=="\" set "ROOT_DIR=%ROOT_DIR:~0,-1%"
set "BUILD_DIR=%ROOT_DIR%\build\windows"

call :find_bin
if defined BIN goto :launch

call "%ROOT_DIR%\build.cmd" 1>&2
if errorlevel 1 exit /b %errorlevel%

call :find_bin
if defined BIN goto :launch

echo Executable not found in "%BUILD_DIR%" 1>&2
exit /b 1

:launch
"%BIN%" %*
exit /b %errorlevel%

:find_bin
set "BIN="
set "CFG=%CMAKE_BUILD_TYPE%"
if not defined CFG if exist "%BUILD_DIR%\.config" set /p CFG=<"%BUILD_DIR%\.config"
if defined CFG if exist "%BUILD_DIR%\%CFG%\nespole.exe" (
    set "BIN=%BUILD_DIR%\%CFG%\nespole.exe"
    exit /b 0
)
if exist "%BUILD_DIR%\nespole.exe" (
    set "BIN=%BUILD_DIR%\nespole.exe"
    exit /b 0
)
if exist "%BUILD_DIR%\Release\nespole.exe" (
    set "BIN=%BUILD_DIR%\Release\nespole.exe"
    exit /b 0
)
if exist "%BUILD_DIR%\Debug\nespole.exe" (
    set "BIN=%BUILD_DIR%\Debug\nespole.exe"
    exit /b 0
)
exit /b 0
