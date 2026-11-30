@echo off
setlocal
set "pose_python=py -3"
py -3 --version >nul 2>&1
if errorlevel 1 set "pose_python=python"
%pose_python% --version >nul 2>&1
if errorlevel 1 (
    echo Python 3 is required. Install it from python.org and try again.
    pause
    exit /b 1
)

if "%~1"=="" goto interactive
%pose_python% "%~dp0source\prepare-arcade-poses.py" %*
exit /b %errorlevel%

:interactive
%pose_python% "%~dp0source\prepare-arcade-poses.py" --install
set "result=%errorlevel%"
pause
exit /b %result%
