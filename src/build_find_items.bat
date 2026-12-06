@echo off
setlocal enabledelayedexpansion
REM Locate Visual Studio using vswhere
set "VSWHERE=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"

if not exist "!VSWHERE!" (
    echo [!] vswhere.exe not found.
    echo     Install Visual Studio 2022 or add the Visual Studio Installer component.
    goto :nocpp
)

for /f "usebackq delims=" %%i in (`"!VSWHERE!" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -find VC\Auxiliary\Build\vcvars64.bat`) do (
    if not defined VCVARS set "VCVARS=%%i"
)

if not defined VCVARS (
    echo [!] No Visual Studio installation with the MSVC C++ workload found.
    goto :nocpp
)

if not defined VCVARS goto :nocpp

REM (vcvars internally shells out to vswhere and can print a harmless "not found" line - silence it)
call "!VCVARS!" >nul 2>nul
if errorlevel 1 echo [!] failed to init the MSVC environment & exit /b 1

pushd "%OUT%"

del /f /q find_items_next.exe 2>nul

cl.exe /EHsc /std:c++20 /O2 /W4 /permissive- ^
    find_items_main.cpp ^
    /Fe:find_items_next.exe ^
    /link user32.lib kernel32.lib

echo.
if errorlevel 1 goto build_failed
if not exist find_items_next.exe goto build_failed
move /y find_items_next.exe find_items.exe >nul
if errorlevel 1 goto build_locked
echo BUILD OK - find_items.exe updated
goto build_end

:build_locked
echo BUILD SUCCEEDED, BUT find_items.exe IS OPEN OR LOCKED.
echo The new build was preserved as find_items_next.exe.
goto build_end

:build_failed
echo BUILD FAILED - the previous find_items.exe was preserved

:build_end
pause
