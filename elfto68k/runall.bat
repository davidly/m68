@echo off
setlocal
if not defined PYTHON set "PYTHON=python"
"%PYTHON%" "%~dp0run-tests.py" %*
exit /b %errorlevel%
