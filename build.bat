@echo off
setlocal enabledelayedexpansion
cd /d "%~dp0"
title FiveMDumper - setup and build

rem ---- cmake 4.2.0 is the first version with the "Visual Studio 18 2026" generator
set "CMAKE_VER=4.2.0"
set "CMAKE_FALLBACK=%CMAKE_VER%"
set "CMAKE_DIR=%CD%\.tools\cmake-%CMAKE_VER%"
set "CMAKE_EXE=%CMAKE_DIR%\cmake-%CMAKE_VER%-windows-x86_64\bin\cmake.exe"
set "LOG=%CD%\build.log"
set "CAP=%TEMP%\fivemdumper_capture.txt"
set "GEN="
set "VSVER="
set "VSPATH="
set "CMAKE="
set "CMAJ=0"
set "CMIN=0"

> "%LOG%" (
    echo FiveMDumper build log
    echo date: %DATE% %TIME%
    echo user: %USERNAME%
    echo cwd : %CD%
)
if exist "%CAP%" del /q "%CAP%" >nul 2>nul

echo ============================================
echo   FiveMDumper - setup and build
echo ============================================
echo.

set "CONFIG=Release"
if /i "%~1"=="debug" set "CONFIG=Debug"

if not exist "CMakeLists.txt" call :fail "CMakeLists.txt not found - run from project root"

rem ------------------------------------------------------------------ cmake
echo [*] cmake
if exist "%CMAKE_EXE%" (
    echo     using bundled cmake %CMAKE_VER%
    set "CMAKE=%CMAKE_EXE%"
) else (
    set "CM_OK=0"
    where cmake >nul 2>nul
    if not errorlevel 1 (
        set "CMAJ=0"
        set "CMIN=0"
        for /f "tokens=3" %%v in ('cmake --version 2^>nul') do set "CVER=%%v"
        for /f "tokens=1,2 delims=." %%a in ("!CVER!") do ( set "CMAJ=%%a" & set "CMIN=%%b" )
        if !CMAJ! GEQ 5 set "CM_OK=1"
        if !CMAJ! EQU 4 if !CMIN! GEQ 2 set "CM_OK=1"
        if "!CM_OK!"=="1" (
            echo     using system cmake !CVER!
            set "CMAKE=cmake"
        ) else (
            echo     system cmake too old ^(!CVER!^) - need 4.2+
        )
    )
    if not defined CMAKE (
        echo     downloading portable cmake %CMAKE_VER%
        if not exist "%CMAKE_DIR%" mkdir "%CMAKE_DIR%"
        powershell -NoProfile -Command ^
          "$ProgressPreference='SilentlyContinue'; Invoke-WebRequest -Uri 'https://github.com/Kitware/CMake/releases/download/v%CMAKE_VER%/cmake-%CMAKE_VER%-windows-x86_64.zip' -OutFile '%CMAKE_DIR%\cmake.zip'" > "%CAP%" 2>&1
        if errorlevel 1 (
            echo     primary download failed - retrying %CMAKE_FALLBACK%
            set "CMAKE_VER=%CMAKE_FALLBACK%"
            set "CMAKE_DIR=%CD%\.tools\cmake-%CMAKE_FALLBACK%"
            set "CMAKE_EXE=%CMAKE_DIR%\cmake-%CMAKE_FALLBACK%-windows-x86_64\bin\cmake.exe"
            if not exist "!CMAKE_DIR!" mkdir "!CMAKE_DIR!"
            powershell -NoProfile -Command ^
              "$ProgressPreference='SilentlyContinue'; Invoke-WebRequest -Uri 'https://github.com/Kitware/CMake/releases/download/v!CMAKE_VER!/cmake-!CMAKE_VER!-windows-x86_64.zip' -OutFile '!CMAKE_DIR!\cmake.zip'" >> "%CAP%" 2>&1
            if errorlevel 1 call :fail "cmake download failed"
        )
        tar -xf "%CMAKE_DIR%\cmake.zip" -C "%CMAKE_DIR%" > "%CAP%" 2>&1
        if errorlevel 1 call :fail "cmake extract failed"
        del /q "%CMAKE_DIR%\cmake.zip" >nul 2>nul
        if not exist "%CMAKE_EXE%" call :fail "cmake binary missing after extract"
        set "CMAKE=%CMAKE_EXE%"
    )
)

rem -------------------------------------------------------------------- git
echo [*] git
where git >nul 2>nul
if errorlevel 1 (
    echo     git missing - installing via winget
    where winget >nul 2>nul || call :fail "winget unavailable, install git manually"
    winget install --id Git.Git -e --source winget --accept-package-agreements --accept-source-agreements >> "%LOG%" 2>&1
    set "PATH=%PATH%;%ProgramFiles%\Git\cmd"
    where git >nul 2>nul || call :fail "git still missing, restart shell"
)

rem ------------------------------------------------------------------- MSVC
echo [*] MSVC toolset
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%VSWHERE%" (
    echo     Visual Studio missing - installing Build Tools via winget
    where winget >nul 2>nul || call :fail "install VS Build Tools manually"
    winget install --id Microsoft.VisualStudio.2022.BuildTools -e --source winget ^
        --accept-package-agreements --accept-source-agreements ^
        --override "--quiet --wait --add Microsoft.VisualStudio.Workload.VCTools --includeRecommended" >> "%LOG%" 2>&1
    set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
    if not exist "!VSWHERE!" call :fail "Build Tools install failed"
)

for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath`) do set "VSPATH=%%i"
for /f "usebackq tokens=*" %%i in (`"%VSWHERE%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationVersion`) do set "VSVER=%%i"
if not defined VSPATH call :fail "MSVC x64 toolset missing - add 'Desktop development with C++'"

for /f "tokens=1 delims=." %%v in ("!VSVER!") do set "VSMAJOR=%%v"
if "!VSMAJOR!"=="18" set "GEN=Visual Studio 18 2026"
if "!VSMAJOR!"=="17" set "GEN=Visual Studio 17 2022"
if "!VSMAJOR!"=="16" set "GEN=Visual Studio 16 2019"
if not defined GEN call :fail "unsupported VS version !VSVER! - supported: 2026 / 2022 / 2019"

set "CMAJ=0"
set "CMIN=0"
for /f "tokens=3" %%v in ('"%CMAKE%" --version 2^>nul') do set "CVER=%%v"
for /f "tokens=1,2 delims=." %%a in ("!CVER!") do ( set "CMAJ=%%a" & set "CMIN=%%b" )
if "!VSMAJOR!"=="18" (
    set "CM_OK=0"
    if !CMAJ! GEQ 5 set "CM_OK=1"
    if !CMAJ! EQU 4 if !CMIN! GEQ 2 set "CM_OK=1"
    if "!CM_OK!"=="0" call :fail "cmake !CMAKE! is too old for VS 2026 - delete .tools and rerun"
)
echo     !GEN! x64
echo [*] config !CONFIG!
>> "%LOG%" echo generator: !GEN! ^| vs: !VSVER! ^| cmake: !CMAKE!

rem -------------------------------------------------------------- libraries
echo [*] libraries
if not exist "external" mkdir "external"

call :dep imgui      https://github.com/ocornut/imgui.git       docking
call :dep minhook    https://github.com/TsudaKageyu/minhook.git  master
call :dep json       https://github.com/nlohmann/json.git        v3.11.3

rem ------------------------------------------------------------------- data
echo [*] offset data
if not exist "data" mkdir "data"
if not exist "data\citizen-game-main.json" (
    echo     cloning offset dumps
    git clone --depth 1 https://github.com/Master-Dream404/FiveM-Offsets-Dumper.git ".data_tmp" > "%CAP%" 2>&1
    if errorlevel 1 (
        type "%CAP%"
        call :fail "offset data clone failed"
    )
    robocopy ".data_tmp" "data" *.json /njh /njs /nfl /ndl >nul
    rmdir /s /q ".data_tmp"
)

rem ------------------------------------------------------------------ build
echo.
echo [*] configuring ^(%CONFIG%^)
"%CMAKE%" -S . -B build -G "!GEN!" -A x64 > "%CAP%" 2>&1
set "RC=!ERRORLEVEL!"
type "%CAP%"
if not "!RC!"=="0" call :fail "cmake configure failed (exit !RC!)"

echo [*] building
"%CMAKE%" --build build --config %CONFIG% --parallel > "%CAP%" 2>&1
set "RC=!ERRORLEVEL!"
type "%CAP%"
if not "!RC!"=="0" call :fail "cmake build failed (exit !RC!)"

set "OUTDIR=build\%CONFIG%"
if not exist "%OUTDIR%\loader.exe" call :fail "build finished but loader.exe is missing"
if not exist "%OUTDIR%\dumper.dll"  call :fail "build finished but dumper.dll is missing"

>> "%LOG%" echo RESULT: OK
echo.
echo ============================================
echo   BUILD OK
echo   %OUTDIR%\loader.exe
echo   %OUTDIR%\dumper.dll
echo   %OUTDIR%\dumps\
echo ============================================
echo.
pause
exit /b 0

:dep
if exist "external\%~1" (
    echo     %~1 already present
    exit /b 0
)
echo     cloning %~1
git clone --depth 1 --branch %~3 %~2 "external\%~1" > "%CAP%" 2>&1
if errorlevel 1 (
    type "%CAP%"
    call :fail "failed to fetch %~1"
)
exit /b 0

:snapshot
>> "%LOG%" (
    echo ---- environment ----
    echo time      : %DATE% %TIME%
    echo config    : %CONFIG%
    echo generator : %GEN%
    echo vs        : %VSVER%
    echo vs path   : %VSPATH%
    echo cmake     : %CMAKE%
    echo ---- last captured output ----
)
"%CMAKE%" --version >> "%LOG%" 2>&1
if exist "%CAP%" type "%CAP%" >> "%LOG%" 2>nul
exit /b 0

:fail
echo.
echo [x] %~1
>> "%LOG%" echo.
>> "%LOG%" echo [x] FAILED: %~1
call :snapshot
echo.
echo ============================================
echo   BUILD FAILED
echo   log: %LOG%
echo ============================================
pause
exit /b 1