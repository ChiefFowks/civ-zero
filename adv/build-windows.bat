@echo off
REM Builds the Cardputer-Adv firmware on Windows and writes civ-adv-merged.bin (one file, flash at address 0x0).
REM Needs Python 3 (python.org, tick "Add to PATH") and an internet connection the first time.
cd /d "%~dp0"
python -m pip install --upgrade platformio esptool || goto fail
python -m platformio run || goto fail
set B=.pio\build\cardputer-adv
set BOOT=%USERPROFILE%\.platformio\packages\framework-arduinoespressif32\tools\partitions\boot_app0.bin
python -m esptool --chip esp32s3 merge_bin -o civ-adv-merged.bin --flash_mode dio --flash_freq 80m --flash_size 8MB 0x0 "%B%\bootloader.bin" 0x8000 "%B%\partitions.bin" 0xe000 "%BOOT%" 0x10000 "%B%\firmware.bin" || goto fail
echo.
echo DONE: %CD%\civ-adv-merged.bin
echo Flash it: hold G0 while plugging the Adv into USB, then run:
echo   python -m esptool --chip esp32s3 write_flash 0x0 civ-adv-merged.bin
pause
exit /b 0
:fail
echo.
echo FAILED. Copy the red error text above and send it to Claude.
pause
exit /b 1
