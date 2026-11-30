@echo off
setlocal EnableExtensions

set "ROOT_DIR=%~dp0"
if "%ROOT_DIR:~-1%"=="\" set "ROOT_DIR=%ROOT_DIR:~0,-1%"

set "BUILD_TYPE=%CMAKE_BUILD_TYPE%"
if not defined BUILD_TYPE set "BUILD_TYPE=Release"
set "CLEAN=0"
set "FORCE_CONFIG=0"
set "RUN_TESTS=0"
set "CORE_ONLY=OFF"
set "EXTRA_ARGS="

:parse_args
if "%~1"=="" goto :args_done
if /i "%~1"=="--debug"       set "BUILD_TYPE=Debug"   & shift & goto :parse_args
if /i "%~1"=="--release"     set "BUILD_TYPE=Release" & shift & goto :parse_args
if /i "%~1"=="--clean"       set "CLEAN=1"            & shift & goto :parse_args
if /i "%~1"=="--reconfigure" set "FORCE_CONFIG=1"     & shift & goto :parse_args
if /i "%~1"=="--test"        set "RUN_TESTS=1"        & shift & goto :parse_args
if /i "%~1"=="--tests"       set "RUN_TESTS=1"        & shift & goto :parse_args
if /i "%~1"=="--no-tests"    set "RUN_TESTS=0"        & shift & goto :parse_args
if /i "%~1"=="--core-only"   set "CORE_ONLY=ON"       & shift & goto :parse_args
if /i "%~1"=="-h"            goto :usage
if /i "%~1"=="--help"        goto :usage
if "%~1"=="/?"               goto :usage

set "EXTRA_ARGS=%EXTRA_ARGS% "%~1""
set "FORCE_CONFIG=1"
shift
goto :parse_args

:usage
echo Usage: %~nx0 [--debug^|--release] [--clean] [--test] [--core-only] [CMAKE_ARGS...]
exit /b 0

:args_done
where cmake >nul 2>nul
if errorlevel 1 (
    echo cmake not found in PATH. 1>&2
    exit /b 1
)

set "BUILD_DIR=%ROOT_DIR%\build\windows"
if "%CLEAN%"=="1" if exist "%BUILD_DIR%" rmdir /s /q "%BUILD_DIR%"

set "CACHE_FILE=%BUILD_DIR%\CMakeCache.txt"
set "NEED_CONFIG=%FORCE_CONFIG%"
if not exist "%CACHE_FILE%" goto :configure

findstr /b /c:"NESPOLE_CORE_ONLY:BOOL=%CORE_ONLY%" "%CACHE_FILE%" >nul 2>nul
if errorlevel 1 set "NEED_CONFIG=1"

findstr /b /c:"CMAKE_GENERATOR:INTERNAL=Visual Studio" "%CACHE_FILE%" >nul 2>nul
if not errorlevel 1 goto :check_config_done

findstr /b /c:"CMAKE_BUILD_TYPE:STRING=%BUILD_TYPE%" "%CACHE_FILE%" >nul 2>nul
if errorlevel 1 set "NEED_CONFIG=1"

:check_config_done
if not "%NEED_CONFIG%"=="1" goto :build

:configure
set "GEN_ARGS="
if not exist "%CACHE_FILE%" call :detect_generator
cmake -S "%ROOT_DIR%" -B "%BUILD_DIR%" %GEN_ARGS% -DCMAKE_BUILD_TYPE=%BUILD_TYPE% -DBUILD_SHARED_LIBS=OFF -DNESPOLE_CORE_ONLY=%CORE_ONLY% %EXTRA_ARGS%
if errorlevel 1 exit /b %errorlevel%

:build
if "%CORE_ONLY%"=="OFF" if "%RUN_TESTS%"=="0" goto :build_app
cmake --build "%BUILD_DIR%" --config %BUILD_TYPE% --parallel
if errorlevel 1 exit /b %errorlevel%
goto :post_build

:build_app
cmake --build "%BUILD_DIR%" --config %BUILD_TYPE% --target nespole --parallel
if errorlevel 1 exit /b %errorlevel%

:post_build
>"%BUILD_DIR%\.config" echo(%BUILD_TYPE%
if not "%RUN_TESTS%"=="1" exit /b 0
ctest --test-dir "%BUILD_DIR%" -C %BUILD_TYPE% --output-on-failure --parallel
exit /b %errorlevel%

:detect_generator
if defined MSYSTEM (
    where ninja >nul 2>nul && set "GEN_ARGS=-G Ninja"
    exit /b 0
)
where cl >nul 2>nul
if errorlevel 1 goto :check_vswhere
where ninja >nul 2>nul
if errorlevel 1 goto :check_vswhere
set "GEN_ARGS=-G Ninja"
exit /b 0

:check_vswhere
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" goto :check_ninja
for /f "usebackq delims=" %%I in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do (
    set "GEN_ARGS=-A x64"
    exit /b 0
)

:check_ninja
where ninja >nul 2>nul
if not errorlevel 1 (
    set "GEN_ARGS=-G Ninja"
    exit /b 0
)
where mingw32-make >nul 2>nul
if not errorlevel 1 (
    set "GEN_ARGS=-G "MinGW Makefiles""
    exit /b 0
)
exit /b 0
