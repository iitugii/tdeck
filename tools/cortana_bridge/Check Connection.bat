@echo off
setlocal
cd /d "%~dp0"
title Cortana connection check
set "PY="
for %%V in (3.13 3.12 3.11) do if not defined PY py -%%V -c "import venv" >nul 2>nul && set "PY=py -%%V"
if not defined PY if exist "%LOCALAPPDATA%\Programs\Python\Python313\python.exe" set PY="%LOCALAPPDATA%\Programs\Python\Python313\python.exe"
if defined PY goto run

echo Installing Python 3.13 first...
winget install --id Python.Python.3.13 -e --accept-package-agreements --accept-source-agreements
if exist "%LOCALAPPDATA%\Programs\Python\Python313\python.exe" set PY="%LOCALAPPDATA%\Programs\Python\Python313\python.exe"
if defined PY goto run
echo Install Python 3.13 from python.org, then double-click this file again.
pause
exit /b 1

:run
%PY% check_connection.py
if errorlevel 1 pause
