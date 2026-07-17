@echo off
setlocal EnableExtensions EnableDelayedExpansion

set "SCRIPT_DIR=%~dp0"
set "BIN_PATH=%SCRIPT_DIR%build\esp32.esp32.esp32c3\clawd_mochi.ino.merged.bin"
set "BAUD=%FLASH_BAUD%"
if not defined BAUD set "BAUD=921600"

if /I "%~1"=="-h" goto :usage
if /I "%~1"=="--help" goto :usage

if not exist "%BIN_PATH%" (
  echo Firmware image not found:
  echo   %BIN_PATH%
  exit /b 1
)

call :find_esptool
if errorlevel 1 exit /b 1

set "PORT=%~1"
if not defined PORT call :find_port
if errorlevel 1 exit /b 1

echo Flashing %BIN_PATH%
echo Port: %PORT%
echo Baud: %BAUD%

if /I "%ESPTOOL_MODE%"=="exe" (
  "%ESPTOOL_EXE%" --chip esp32c3 --port "%PORT%" --baud "%BAUD%" --before default-reset --after hard-reset write_flash --flash-mode dio --flash-freq 80m --flash-size 4MB 0x0 "%BIN_PATH%"
) else if /I "%ESPTOOL_MODE%"=="py" (
  py -m esptool --chip esp32c3 --port "%PORT%" --baud "%BAUD%" --before default-reset --after hard-reset write_flash --flash-mode dio --flash-freq 80m --flash-size 4MB 0x0 "%BIN_PATH%"
) else if /I "%ESPTOOL_MODE%"=="python" (
  python -m esptool --chip esp32c3 --port "%PORT%" --baud "%BAUD%" --before default-reset --after hard-reset write_flash --flash-mode dio --flash-freq 80m --flash-size 4MB 0x0 "%BIN_PATH%"
) else (
  echo Internal error: unknown esptool mode.
  exit /b 1
)

exit /b %ERRORLEVEL%

:find_esptool
set "ESPTOOL_MODE="
set "ESPTOOL_EXE="

for /f "delims=" %%D in ('dir /b /ad /o-n "%LOCALAPPDATA%\Arduino15\packages\esp32\tools\esptool_py" 2^>nul') do (
  if exist "%LOCALAPPDATA%\Arduino15\packages\esp32\tools\esptool_py\%%D\esptool.exe" (
    set "ESPTOOL_MODE=exe"
    set "ESPTOOL_EXE=%LOCALAPPDATA%\Arduino15\packages\esp32\tools\esptool_py\%%D\esptool.exe"
    goto :find_esptool_done
  )
)

py -m esptool version >nul 2>nul
if not errorlevel 1 (
  set "ESPTOOL_MODE=py"
  goto :find_esptool_done
)

python -m esptool version >nul 2>nul
if not errorlevel 1 (
  set "ESPTOOL_MODE=python"
  goto :find_esptool_done
)

echo Unable to find esptool.
echo Install ESP32 board support in Arduino IDE, or run: py -m pip install esptool
exit /b 1

:find_esptool_done
exit /b 0

:find_port
set "PORT="
set "PORT_COUNT=0"

for /f "usebackq delims=" %%P in (`powershell -NoProfile -Command "Get-CimInstance Win32_SerialPort ^| Select-Object -ExpandProperty DeviceID"`) do (
  set /a PORT_COUNT+=1
  if !PORT_COUNT! EQU 1 set "PORT=%%P"
  echo Detected serial port: %%P
)

if %PORT_COUNT% EQU 1 exit /b 0

if %PORT_COUNT% GTR 1 (
  echo Multiple serial ports detected. Run again with the target port:
  echo   flash.bat COM7
  exit /b 1
)

echo No serial port detected. Run again with the target port, for example:
echo   flash.bat COM7
exit /b 1

:usage
echo Usage: flash.bat [COMx]
echo.
echo Environment variables:
echo   FLASH_BAUD   Override baud rate ^(default: 921600^)
echo.
echo Examples:
echo   flash.bat COM7
echo   set FLASH_BAUD=460800 ^& flash.bat COM7
exit /b 0
