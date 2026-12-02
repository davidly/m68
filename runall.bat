@echo off
setlocal
rem Test definitions, scheduling, and comparison live in Python.
where py >nul 2>nul
if errorlevel 1 (
    python "%~dp0runall.py"  %*
) else (
    py -3 "%~dp0runall.py"  %*
)
exit /b %errorlevel%
