@echo off
setlocal

if "%1" == "" (set _optflag=2) else (set _optflag=%1)

call "%~dp0..\tools\select-m68k-gcc.bat" "%~2"
if errorlevel 1 exit /b %errorlevel%
set "_gccver=%M68_SELECTED_GCC_VERSION%"

set _elflist=hidave tprintf tm tmuldiv ttt sieve e tstr targs tbits t tao ^
             tcmp ttypes tarray trw trw2 an terrno mm_old ttime fileops tpi ^
             t_setjmp ba td tf tap tphi mm ts glob nantst pis tfo sleeptm ff ^
             nqueens nq1d tdir fopentst lenum tgets tex trename tmmap tenv ^
             na termiosf wumpus taux

( for %%a in (%_elflist%) do (
    echo building %%a
    call m.bat %%a %_optflag% %_gccver% || exit /b 1
) )

:makem68elf
echo build m68 binary
rem hard-code optimization level to 3
call mm68.bat 3 %_gccver% || exit /b 1

set _asmlist=tbcd tshift taddsubm tea ttt68 ttt68u tchk tsh ttas tdivl

( for %%a in (%_asmlist%) do (
    echo building %%a
    call ma.bat %%a %_optflag% %_gccver% || exit /b 1
) )

rem used for runems.bat nested emulator tests
mkdir bin2 1>nul 2>nul
copy *.elf bin2 1>nul 2>nul

:alldone

