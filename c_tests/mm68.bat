@echo off
setlocal

if "%1" == "" (set _optflag=3) else (set _optflag=%1)

call "%~dp0..\tools\select-m68k-gcc.bat" "%~2"
if errorlevel 1 exit /b %errorlevel%
set "gccver=%M68_SELECTED_GCC_VERSION%"

set gccpath=..\gcc-%gccver%

path=%gccpath%\bin;%path%

set inc1=%gccpath%\lib\gcc\m68k-elf\%gccver%\include
set inc2=%gccpath%\m68k-elf\include
set inc3=..\
set inc4=..\..\djl
set includes=-I. -I.\bits -I%inc1% -I%inc2% -I%inc3% -I%inc4%

set gcc=%gccpath%\bin\m68k-elf-gcc
set ldflags=-Wl,--section-start=.init=0x4000 -Wl,--gc-sections

rem M68 means we're building the m68 elf binary (vs another emulator).
set defines=-DTARGET_BIG_ENDIAN -DM68 -DNDEBUG
set gccflags=-mcpu=68000 -x c++ -fno-use-cxa-atexit -O%_optflag% -ffunction-sections -fdata-sections

rem generate .s files for debugging
%gcc% %defines% %includes% %gccflags% ..\m68.cxx -S -fverbose-asm -o m68.s
%gcc% %defines% %includes% %gccflags% ..\m68000.cxx -S -fverbose-asm -o m68000.s
%gcc% %defines% %includes% %gccflags% newlib68.c -S -o newlib68.s

rem build the assembly portion with _start and syscalls
%gccpath%\bin\m68k-elf-as -mcpu=68000 m68start.s -o m68start.o || exit /b 1

rem actually build the app
call "%~dp0..\tools\m68-ieee-compat.bat" || exit /b 1
%gcc% %defines% %includes% %gccflags% ..\m68.cxx ..\m68000.cxx newlib68.c -l:m68start.o -L./ -l:libm.a -l:libstdc++.a -static -o m68 %ldflags% %M68_IEEE_ARGS% || exit /b 1

rem Assembly listings (.txt) are off by default; set BUILD_LISTINGS=1 to write them.
if not "%BUILD_LISTINGS%"=="1" goto skip_listing
%gccpath%\m68k-elf\bin\objdump.exe -d m68 >m68.txt
:skip_listing

copy m68 ..\bin 1>nul 2>nul

