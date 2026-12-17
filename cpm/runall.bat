@echo off
setlocal

if "%1" == "nested" (
  set _M68runcmd=..\m68 -h:100 ..\c_tests\m68.elf
)

if "%1" == "armos" (
  set _M68runcmd=..\..\armos\armos -h:10 ..\..\armos\bin\m68
)

if "%1" == "rvos" (
  set _M68runcmd=..\..\rvos\rvos -h:100 ..\..\rvos\bin\m68
)

if "%1" == "x64os" (
  set _M68runcmd=..\..\x64os\x64os -h:100 ..\..\x64os\bin\m68
)

if "%1" == "x32os" (
  set _M68runcmd=..\..\x64os\x32os -h:100 ..\..\x64os\x32bin\m68
)

if "%1" == "sparcos" (
  set _M68runcmd=..\..\sparcos\sparcos -h:100 ..\..\sparcos\bin\m68-sparc.elf
)

if "%_M68runcmd%" == "" (
  set _M68runcmd=..\m68
)

rem compile and run a basic app
%_M68runcmd% ..\c_tests\ba -x -a:c -q ..\c_tests\tp.bas
copy ..\c_tests\tp.s >nul
call ma.bat tp
%_M68runcmd% tp.68k

set _clist=E SIEVE TTT TM FILEOPS TPI TTT68U T_SETJMP TMULDIV TCHK TMOVEP MM ^
           E68 SIEVE68 TEA TBCD TADDSUBM TSHIFT FOPENTST NQUEENS NQ1D CPMENUMD FLOATA ^
           MANDLE TAP TPHI TS PRIMES TF PIS TARGS NQ68 NQ681D TRW TRW2 TBIG ^
           TEST TEST2 PRTFTEST STJPTST STREAMIO

( for %%a in (%_clist%) do (
    echo running %%a
    %_M68runcmd% %%a.68k
))
rem STREAMIO's data files
del /q ZBR*.* ZBL*.* ZBC*.* ZAL*.* ZAR*.* ZAC*.* 2>nul

rem Digital Research utilities built from source
echo running dump
%_M68runcmd% dump.68k tgets.txt
echo running find
%_M68runcmd% find.68k cry tgets.txt
echo running reloc, then the relocated sieve
%_M68runcmd% reloc.68k sieve.68k siever.68k
%_M68runcmd% siever.68k
del /q siever.68k 2>nul

rem run app with redirected input
echo running tgets with redirected stdin
%_M68runcmd% tgets.68k <tgets.txt


rem Validate an actual DDT debugging session using the selected emulator.
if not defined PYTHON set "PYTHON=python"
"%PYTHON%" test_ddt.py
exit /b %errorlevel%
