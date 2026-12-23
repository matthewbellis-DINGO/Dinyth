@echo off
rem Runs build.ps1 without changing PowerShell's script policy. Pass -Clean, -Test or -Debug.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
exit /b %ERRORLEVEL%
