@echo off
call "%~dp0tools\build-host.bat" release %*
exit /b %errorlevel%
