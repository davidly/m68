@echo off
setlocal
set "version=%~1"
if not defined version set "version=%M68_GCC_VERSION%"
if defined version goto check
set "version=16.2.0"
if exist "%~dp0..\gcc-16.2.0\bin\m68k-elf-gcc.exe" if exist "%~dp0..\gcc-16.2.0\bin\m68k-elf-as.exe" goto check
set "version=8.2.0"

:check
if not exist "%~dp0..\gcc-%version%\bin\m68k-elf-gcc.exe" goto missing
if not exist "%~dp0..\gcc-%version%\bin\m68k-elf-as.exe" goto missing
endlocal & set "M68_SELECTED_GCC_VERSION=%version%" & exit /b 0

:missing
echo No m68k-elf GCC and assembler found in gcc-%version%. 1>&2
exit /b 77
