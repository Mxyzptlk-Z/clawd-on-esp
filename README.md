# Clawd on ESP32

Clawd desktop pet integration work for the Waveshare ESP32-S3-Touch-AMOLED-2.16.

## Can someone clone this repository and flash it directly?

After installing `arduino-cli` once, yes. The repository now contains the custom partition table, dependency installation logic, firmware build, SPIFFS asset packaging, and full-flash upload scripts.

The shortest macOS or Linux flow is

```bash
git clone https://github.com/Mxyzptlk-Z/clawd-on-esp.git
cd clawd-on-esp

# Install arduino-cli once. macOS with Homebrew
brew install arduino-cli

# Connect the ESP32-S3 and run
./tools/flash.sh
```

If more than one serial port is connected, pass the board port explicitly

```bash
./tools/flash.sh /dev/cu.usbmodem1101
```

The first build installs these pinned dependencies automatically

- ESP32 Arduino Core 3.3.11
- GFX Library for Arduino 1.7.0
- `mkspiffs` and `esptool` from the ESP32 core toolchain

Windows users can install `arduino-cli` from the official Arduino CLI release, then run the equivalent build and upload commands from a shell that supports the scripts. The firmware target is the Waveshare ESP32-S3-Touch-AMOLED-2.16 with 16 MB Flash, OPI PSRAM, and USB CDC enabled.

## Flashing warning

`tools/flash.sh` erases the full 16 MB Flash before writing the standalone Clawd firmware. This removes the firmware, applications, settings, and data currently on the board. It is suitable for a blank board or a board where the current contents have been backed up.

The board may need to enter download mode. Hold `BOOT`, tap `RESET`, release `BOOT`, and run the command again if the port cannot connect.

## Manual build steps

Build firmware and package all GIF assets into the SPIFFS image

```bash
./tools/build.sh
```

Build artifacts are written to `build/arduino/`, which is ignored by Git. The SPIFFS image is written to `0x610000` during flashing.

Flash an existing build without compiling again

```bash
SKIP_BUILD=1 ./tools/flash.sh /dev/cu.usbmodem1101
```

## Current firmware scope

The current flashable firmware is the standalone Clawd display and transport prototype. It includes the ESP32 firmware, GIF fallback animations, host-rendered frame protocol, and optional WebSocket-to-serial bridge.

The original Waveshare Factory and Brookesia source is included as an integration baseline. It retains the source for `Settings → WLAN` and the original launcher, but the Clawd launcher entry has not yet been integrated into that original desktop. Flashing `tools/flash.sh` therefore installs the standalone Clawd firmware and does not preserve the original desktop applications.

## Repository contents

- `firmware/clawd_esp32` contains the standalone Arduino firmware, GIF decoder, board configuration, custom partition table, and GIF fallback assets.
- `bridge` contains the optional WebSocket-to-serial status bridge.
- `tools/build.sh` installs pinned dependencies, compiles the firmware, and creates the SPIFFS image.
- `tools/flash.sh` detects the serial port and flashes bootloader, partition table, application, and SPIFFS.
- `tools` also contains the SVG-to-Arduino helper and generated drawing snippets used during development.
- `waveshare/factory` contains the original Factory launcher source, including the Settings and WLAN path.
- `waveshare/brookesia` contains the Brookesia runtime baseline referenced by the Factory project.

## Optional bridge dependencies

```bash
python3 -m pip install pyserial websocket-client
python3 bridge/bridge.py --help
```

## Excluded from this repository

- The Electron `clawd-on-desk` source tree
- Local dependency directories and build outputs
- Device Flash backups
- Prebuilt firmware binaries and local logs

## Source and asset notices

The ESP32 work in this repository was developed for this project. The Clawd animation assets and derived drawing data originate from the Clawd on Desk project and remain subject to the original license and notices in `CLAWD-ON-DESK-LICENSE.txt`. The Waveshare source under `waveshare/` retains the upstream license files included with that source tree.
