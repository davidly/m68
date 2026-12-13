@echo off
setlocal

if "%1" == "" (goto noargs)

if "%2" == "" (set _optflag=2) else (set _optflag=%2)

call "%~dp0..\tools\select-m68k-gcc.bat" "%~3"
if errorlevel 1 exit /b %errorlevel%
set "gccver=%M68_SELECTED_GCC_VERSION%"

set gccpath=..\gcc-%gccver%

path=%gccpath%\bin;%path%

set inc1=%gccpath%\lib\gcc\m68k-elf\%gccver%\include
set inc2=%gccpath%\m68k-elf\include
set inc4=..\..\djl
set inc5=%gccpath%\m68k-elf\include\c++\%gccver%\bits
set inc6=..\

set includes=-I. -I.\bits -I%inc1% -I%inc2% -I%inc6% -I%inc4% -I%inc5%

set gcc=%gccpath%\bin\m68k-elf-gcc

rem the linker makes the address space start at 0x2000 lower than the address of .init. Close enough
set ldflags=-Wl,--section-start=.init=0x4000 -Wl,--gc-sections

set defines=-DNDEBUG
if "%gccver%"=="16.2.0" set "defines="
set gccflags=-mcpu=68000 -x c++ -fexceptions -fno-use-cxa-atexit -O%_optflag% -ffunction-sections -fdata-sections

rem generate .s files for debugging
rem %gcc% %includes% %gccflags% %1.c -S -fverbose-asm -o %1.s
rem %gcc% %includes% %gccflags% newlib68.c -S -fverbose-asm -o newlib68.s

rem build the assembly portion with _start and syscalls
%gccpath%\bin\m68k-elf-as -mcpu=68000 m68start.s -o m68start.o || exit /b 1

rem actually build the app
call "%~dp0..\tools\m68-ieee-compat.bat" || exit /b 1
%gcc% %defines% %includes% %gccflags% %1.c newlib68.c -l:m68start.o -L./ -l:libm.a -l:libstdc++.a -o %1.elf %ldflags% %M68_IEEE_ARGS% || exit /b 1
rem %gccpath%\m68k-elf\bin\objdump.exe -d --insn-width=4 %1.elf >%1.txt

goto alldone

:noargs
echo no source file specified!

:alldone

