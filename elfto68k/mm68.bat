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
set inc5=%gccpath%\m68k-elf\include\c++\%gccver%\bits
set includes=-I. -I.\bits -I%inc1% -I%inc2% -I%inc3% -I%inc4% -I%inc5%

set gcc=%gccpath%\bin\m68k-elf-gcc
set ldflags=-Wl,--section-start=.init=0xa000 -Wl,--gc-sections

rem M68 means we're building the m68.elf binary (vs another emulator).
set defines=-DTARGET_BIG_ENDIAN -DM68 -DNDEBUG
set gccflags=-mcpu=68000 -x c++ -fno-use-cxa-atexit -O%_optflag% -ffunction-sections -fdata-sections

rem generate .s files for debugging
rem %gcc% %defines% %includes% %gccflags% ..\m68.cxx -S -fverbose-asm -o m68.s
rem %gcc% %defines% %includes% %gccflags% ..\m68000.cxx -S -fverbose-asm -o m68000.s
rem %gcc% %defines% %includes% %gccflags% nlcpm.c -S -o nlcpm.s

rem build the assembly portion with _start and syscalls
%gccpath%\bin\m68k-elf-as -mcpu=68000 startcpm.s -o startcpm.o

rem actually build the app
call "%~dp0..\tools\m68-ieee-compat.bat" || exit /b 1
%gcc% %defines% %includes% %gccflags% ..\m68.cxx ..\m68000.cxx nlcpm.c -l:startcpm.o -L./ -l:libm.a -l:libstdc++.a -static -o m68.elf %ldflags% %M68_IEEE_ARGS%

if %ERRORLEVEL% NEQ 0 ( goto alldone )

elfto68k m68.elf
del m68.elf

:alldone

