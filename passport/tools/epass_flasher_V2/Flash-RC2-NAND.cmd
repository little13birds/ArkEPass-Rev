@echo off
setlocal
title ePass a3.0-rc2 SPI NAND flasher - v0.6 HSD
python "%~dp0flash_rc2_nand.py" %*
set "EPASS_STATUS=%ERRORLEVEL%"
if not "%EPASS_STATUS%"=="0" echo Flasher stopped with exit code %EPASS_STATUS%.
pause
exit /b %EPASS_STATUS%
