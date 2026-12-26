@echo off
setlocal
title ePass Flasher V2
pushd "%~dp0" || exit /b 1
"%~dp0epass_flasherV2.exe"
set "EPASS_EXIT=%ERRORLEVEL%"
if not "%EPASS_EXIT%"=="0" (
    echo.
    echo ePass Flasher exited with code %EPASS_EXIT%.
    pause
)
popd
exit /b %EPASS_EXIT%
