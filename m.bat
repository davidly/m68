@echo off
call "%~dp0tools\build-host.bat" debug %*
exit /b %errorlevel%
