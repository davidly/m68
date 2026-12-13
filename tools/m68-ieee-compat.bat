@echo off
rem Guest builds run one directory below the repository root.
set "M68_IEEE_ARGS="
if not "%M68_IEEE_COMPAT%"=="0" set "M68_IEEE_ARGS=..\c_tests\m68_ieee_compat.c @..\c_tests\m68_ieee_compat.flags"
exit /b 0
