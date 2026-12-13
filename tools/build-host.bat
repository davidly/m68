@echo off
setlocal
set "mode=%~1"
pushd "%~dp0.." || exit /b 1
call :build
set "result=%errorlevel%"
popd
exit /b %result%

:build
set "compiler="
set "compiler_kind="
for /f "delims=" %%C in ('where.exe clang++.exe 2^>nul') do if not defined compiler call :try_compiler "%%C"
if not defined compiler call :try_compiler "%ProgramFiles%\LLVM\bin\clang++.exe"
for /f "delims=" %%C in ('where.exe g++.exe x86_64-w64-mingw32-g++.exe 2^>nul') do if not defined compiler call :try_compiler "%%C"
if not defined compiler call :try_compiler "%SystemDrive%\msys64\ucrt64\bin\g++.exe"
if not defined compiler call :try_compiler "%SystemDrive%\msys64\mingw64\bin\g++.exe"
if defined compiler goto build_gnu_style

rem A Visual Studio install can supply both the SDK and its bundled Clang.
call :find_visual_studio
if defined vs (
    if not defined compiler call :try_compiler "%vs%\VC\Tools\Llvm\%host_arch%\bin\clang++.exe"
    if not defined compiler call :try_compiler "%vs%\VC\Tools\Llvm\bin\clang++.exe"
    if not defined compiler call :try_compiler "%ProgramFiles%\LLVM\bin\clang++.exe"
)
if defined compiler goto build_gnu_style
where.exe /q cl.exe
if errorlevel 1 (
    echo No usable Clang, MinGW-w64 GCC, or MSVC C++ toolchain was found. 1>&2
    exit /b 1
)
goto build_msvc

:try_compiler
if not exist "%~1" exit /b 0
set "target="
for /f "delims=" %%T in ('call "%~1" -dumpmachine 2^>nul') do set "target=%%T"
set "kind="
if not "%target:mingw=%"=="%target%" set "kind=mingw"
if not "%target:windows-msvc=%"=="%target%" set "kind=clang-msvc"
if not defined kind exit /b 0
rem Check the Windows SDK and C++ headers before selecting the driver.
"%~1" -include windows.h -include vector -fsyntax-only -x c++ - <nul >nul 2>&1
if errorlevel 1 exit /b 0
set "compiler=%~1"
set "compiler_kind=%kind%"
exit /b 0

:find_visual_studio
set "vs="
set "host_arch=x64"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "host_arch=arm64"
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set "host_arch=arm64"
if /i "%PROCESSOR_IDENTIFIER:~0,3%"=="ARM" set "host_arch=arm64"
set "vcvars=vcvars64.bat"
set "vc_component=x86.x64"
if "%host_arch%"=="arm64" (
    set "vcvars=vcvarsarm64.bat"
    set "vc_component=ARM64"
)
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" exit /b 0
for /f "usebackq delims=" %%V in (`"%vswhere%" -latest -prerelease -products * -requires Microsoft.VisualStudio.Component.VC.Tools.%vc_component% -property installationPath`) do set "vs=%%V"
if defined vs if exist "%vs%\VC\Auxiliary\Build\%vcvars%" (
    call "%vs%\VC\Auxiliary\Build\%vcvars%" >nul
)
exit /b 0

:build_gnu_style
set "mode_flags=-O3 -DNDEBUG"
if "%mode%"=="debug" set "mode_flags=-O2 -g -DDEBUG"
set "link_flags=-luser32.lib"
if "%compiler_kind%"=="mingw" (
    set "link_flags=-static -luser32"
)
echo Building m68.exe ^(%mode%^) with "%compiler%"
"%compiler%" -DM68 %mode_flags% -I. -std=c++14 -fsigned-char -fno-strict-aliasing -Wno-format -Wno-deprecated-declarations m68.cxx m68000.cxx -o "m68.exe" %link_flags%
exit /b %errorlevel%

:build_msvc
echo Building m68.exe ^(%mode%^) with MSVC
if /i "%mode%"=="release" goto release
cl /DM68 /nologo m68.cxx m68000.cxx /I. /EHsc /DDEBUG /O2 /Oi /Fa /Qpar /Zi /link /OPT:REF user32.lib
exit /b %errorlevel%

:release
cl /DM68 /W4 /wd4996 /wd4127 /nologo m68.cxx m68000.cxx /I. /EHsc /DNDEBUG /GS- /GL /Ot /Ox /Ob3 /Oi /Qpar /Zi /Fa /FAs /link /OPT:REF user32.lib
exit /b %errorlevel%
