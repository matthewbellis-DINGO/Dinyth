@echo off
rem Runs build.ps1 without changing PowerShell's script policy. Pass -Release or -Clean.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
exit /b %ERRORLEVEL%
