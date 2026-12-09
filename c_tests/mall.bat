@echo off
setlocal
rem Builds the test apps and the 68000-hosted m68 in parallel.
rem Usage: mall.bat [optlevel] [gccver]; BUILD_JOBS limits concurrency.
rem Omit optlevel to build all five C/C++ variants.
if defined PYTHON (
    "%PYTHON%" "%~dp0build-tests.py" %*
) else (
    where py >nul 2>nul
    if errorlevel 1 (
        python "%~dp0build-tests.py" %*
    ) else (
        py -3 "%~dp0build-tests.py" %*
    )
)
exit /b %errorlevel%
