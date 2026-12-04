@echo off
rem Builds the app on this PC and starts it. See docs/bygge-lokalt.md.
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0tools\build-local.ps1" %*
if errorlevel 1 pause
