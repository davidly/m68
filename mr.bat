@echo off
setlocal
where cl >nul 2>nul || call :vsenv || exit /b 1
cl /DM68 /W4 /wd4996 /wd4127 /nologo m68.cxx m68000.cxx /I. /EHsc /DNDEBUG /GS- /GL /Ot /Ox /Ob3 /Oi /Qpar /Zi /Fa /FAs /link /OPT:REF user32.lib
exit /b %errorlevel%

rem cl isn't on PATH: set up the newest Visual Studio with the C++ tools for this machine's architecture.
rem An x64 parent process under emulation on Arm passes PROCESSOR_ARCHITECTURE=AMD64; PROCESSOR_IDENTIFIER names the real CPU.
:vsenv
set "vswhere=%ProgramFiles(x86)%\Microsoft Visual Studio\Installer\vswhere.exe"
if not exist "%vswhere%" goto :novs
set "vsdir="
for /f "usebackq delims=" %%i in (`"%vswhere%" -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.* -property installationPath`) do set "vsdir=%%i"
if not defined vsdir goto :novs
set "vsarch=x64"
if /i "%PROCESSOR_ARCHITECTURE%"=="ARM64" set "vsarch=arm64"
if /i "%PROCESSOR_ARCHITEW6432%"=="ARM64" set "vsarch=arm64"
if /i "%PROCESSOR_IDENTIFIER:~0,3%"=="ARM" set "vsarch=arm64"
call "%vsdir%\VC\Auxiliary\Build\vcvarsall.bat" %vsarch% >nul 2>&1
where cl >nul 2>nul && exit /b 0
:novs
echo mr.bat: cl isn't on PATH and no Visual Studio with the C++ tools was found 1>&2
exit /b 1
