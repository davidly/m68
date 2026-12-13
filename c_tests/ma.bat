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
set inc3=..\
set inc4=.
set inc5=.\bits
set inc6=..\..\djl
set includes=-I%inc4% -I%inc5% -I%inc1% -I%inc2% -I%inc3% -I%inc6%

set ldflags=-Wl,--section-start=.init=0x4000 -Wl,--gc-sections
set gcc=%gccpath%\bin\m68k-elf-gcc
set gccflags=-mcpu=68000 -x c++ -fexceptions -fno-use-cxa-atexit -O%_optflag% -ffunction-sections -fdata-sections

rem build the assembly portion with _start and syscalls
%gccpath%\bin\m68k-elf-as -mcpu=68000 m68start.s -o m68start.o || exit /b 1

rem build the actual app
%gccpath%\bin\m68k-elf-as -mcpu=68000 %1.s -o %1.o || exit /b 1

rem actually build the app
call "%~dp0..\tools\m68-ieee-compat.bat" || exit /b 1
%gcc% %defines% %includes% %gccflags% newlib68.c -l:%1.o -l:m68start.o -L./ -static-libgcc -l:libm.a -l:libstdc++.a -static -o %1.elf %ldflags% %M68_IEEE_ARGS% || exit /b 1

goto alldone

:noargs
echo no source file specified!

:alldone


