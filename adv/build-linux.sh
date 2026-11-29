#!/bin/sh
# Same as build-windows.bat, for Linux/macOS. Writes civ-adv-merged.bin (flash at 0x0).
set -e
cd "$(dirname "$0")"
python3 -m pip install --user --upgrade platformio esptool
python3 -m platformio run
B=.pio/build/cardputer-adv
BOOT="$HOME/.platformio/packages/framework-arduinoespressif32/tools/partitions/boot_app0.bin"
python3 -m esptool --chip esp32s3 merge_bin -o civ-adv-merged.bin --flash_mode dio --flash_freq 80m --flash_size 8MB 0x0 $B/bootloader.bin 0x8000 $B/partitions.bin 0xe000 "$BOOT" 0x10000 $B/firmware.bin
echo "DONE: $(pwd)/civ-adv-merged.bin  - flash: python3 -m esptool --chip esp32s3 write_flash 0x0 civ-adv-merged.bin"
