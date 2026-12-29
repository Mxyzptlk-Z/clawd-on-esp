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

# Connect a blank ESP32-S3 and install the complete firmware
FULL_FLASH=1 ./tools/flash.sh
```

For a blank board, use `FULL_FLASH=1 ./tools/flash.sh` so the bootloader, partition table, application, and GIF assets are written. After the first install, use `./tools/flash.sh` for application and GIF updates while preserving the NVS partition, including saved WLAN credentials. Use full flash again only for a deliberately reset device.

If more than one serial port is connected, pass the board port explicitly

```bash
./tools/flash.sh /dev/cu.usbmodem1101
```

The first build installs these pinned dependencies automatically

- ESP32 Arduino Core 3.3.11
- GFX Library for Arduino 1.7.0
- `mkspiffs` and `esptool` from the ESP32 core toolchain

Windows users can install `arduino-cli` from the official Arduino CLI release, then run the equivalent build and upload commands from a shell that supports the scripts. The firmware target is the Waveshare ESP32-S3-Touch-AMOLED-2.16 with 16 MB Flash, OPI PSRAM, and USB CDC enabled.

## Flashing behavior

`tools/flash.sh` preserves the NVS partition by default. This keeps saved WLAN credentials and other non-application settings while updating the application at `0x10000` and the GIF assets at `0x610000`.

For a blank board, or when a complete reset is intentional, run `FULL_FLASH=1 ./tools/flash.sh`. That mode erases the full 16 MB Flash and removes firmware, applications, settings, WLAN credentials, and data. Back up the board first.

The board may need to enter download mode. Hold `BOOT`, tap `RESET`, release `BOOT`, and run the command again if the port cannot connect.

## Manual build steps

Build firmware and package all GIF assets into the SPIFFS image

```bash
./tools/build.sh
```

Build artifacts are written to `build/arduino/`, which is ignored by Git. The SPIFFS image is written to `0x610000` during flashing.

Flash an existing build without compiling again

```bash
# For a blank board
FULL_FLASH=1 SKIP_BUILD=1 ./tools/flash.sh /dev/cu.usbmodem1101

# For a board that already has this firmware's bootloader and partition table
SKIP_BUILD=1 ./tools/flash.sh /dev/cu.usbmodem1101
```

## Complete desktop mirror setup

The repository now includes the complete ESP32 desktop-mirror integration without redistributing the full Clawd on Desk source tree. Users can install the firmware and connect the official Clawd source with one setup command.

If Clawd on Desk is already available locally:

```bash
./tools/setup-desktop.sh /path/to/clawd-on-desk
./tools/start-desktop.sh /path/to/clawd-on-desk
```

To let the repository download the official Clawd on Desk source into a separate user directory:

```bash
./tools/setup-desktop.sh --clone
./tools/start-desktop.sh "$HOME/.clawd-on-esp/clawd-on-desk"
```

The setup command installs the Python transport dependency, copies the ESP32 encoder, frame mirror, and USB/WLAN sink into the selected Clawd source directory, and applies the small `src/main.js` integration. It creates a backup at `src/main.js.before-esp32`. The original Clawd source remains outside this repository and is never committed here.

The desktop launcher uses this transport policy by default:

- USB is preferred when the board is connected.
- WLAN is used when USB is unavailable and `CLAWD_ESP32_HOST` is set.
- The board and computer must be on the same WLAN for the wireless path.

For a fixed WLAN hostname, start it like this:

```bash
CLAWD_ESP32_HOST=clawd-XXXX.local \
  ./tools/start-desktop.sh /path/to/clawd-on-desk
```

The exact composited Clawd window is captured by the desktop app, so SVG/SMIL animations, accessories, eye tracking, touch reactions, and button reactions use the same visual source as the computer.

## WLAN setup, wireless control, and OTA

The standalone firmware now has its own WLAN setup flow and does not need the original Waveshare desktop to connect to a network.

1. Flash this firmware once over USB.
2. If no WLAN has been saved, connect a phone to the device hotspot named `Clawd-Setup-XXXX`.
3. Use the password shown on the device screen and open `http://192.168.4.1`.
4. Select the WLAN, enter its password, and save. The credentials are stored in the ESP32 NVS and survive reboot.
5. After it joins the WLAN, the device exposes a control socket on TCP port `23335` and a setup/status page on HTTP port `80`.

The device advertises an mDNS name such as `clawd-XXXX.local`, where `XXXX` is the last four hexadecimal digits of that device MAC address. The bridge can send Clawd state and visual commands over WLAN, so the normal bridge process no longer needs the USB cable:

```bash
python3 -m pip install websocket-client
# Add pyserial too when using the USB fallback
python3 -m pip install pyserial
python3 bridge/bridge.py \
  --pair P59B-A80W \
  --device-host clawd-XXXX.local
```

The USB path remains available as a fallback:

```bash
python3 bridge/bridge.py --pair P59B-A80W --serial /dev/cu.usbmodem1101
```

The HTTP page also provides an OTA update form. From the repository, update the application without erasing WLAN settings or the GIF partition:

```bash
./tools/build.sh
./tools/ota.sh clawd-XXXX.local
```

The OTA page uses the default credentials `admin` / `clawd-ota`. Change these constants in the firmware before distributing a public build.

## Automatic orientation

The firmware reads the board's QMI8658 accelerometer on the shared I2C bus and
automatically selects 0, 90, 180, or 270 degree display orientation after the
new direction remains stable for about 350 ms. The logical framebuffer stays in
the same coordinate system, so local GIF playback and USB/WLAN host mirroring
continue to use the same animation data. The firmware rotates the physical
flush output and maps touch coordinates back into the logical canvas. A complete
physical frame is flushed when the orientation changes to prevent stale pixels.

Orientation sensing is implemented directly in the firmware and does not add a
factory-source dependency. If the board is held flat, the accelerometer cannot
determine a meaningful screen-up direction, so the last stable orientation is
kept.

## Touch feedback

The firmware reads the board's CST9220 touch controller and recognizes a long press on the pet after about 300 ms. While the finger remains down, the board shows the drag reaction and sends drag-start, drag-move, and drag-end events through the active mirror link. USB and WLAN mirror sessions are supported.

When the desktop mirror is running, the computer uses the original Clawd drag reaction. When the board is running by itself, it plays `clawd-react-drag.gif` locally and returns to the selected animation after release.

The touch mapping follows the Waveshare board orientation. No extra touch configuration is required after flashing.

## Key3 interaction

The board's user button is Key3 on GPIO18. It is active-low and uses the internal pull-up. BOOT and PWR keep their board-level functions.

- Short press: play a random left, right, or annoyed reaction.
- Double press: play the double-jump reaction.
- Long press: hold the drag reaction until release.

Without the desktop mirror, these reactions use the bundled GIF files locally. With the USB or WLAN mirror running, the firmware sends `@BUTTON` events to the desktop and the desktop renders the original SVG reactions before the next captured frame is sent to the board.

## Current firmware scope

The current flashable firmware is the standalone Clawd display and transport prototype. It includes the ESP32 firmware, GIF fallback animations, host-rendered frame protocol, WLAN setup, OTA application updates, and USB or WLAN state bridges.

This repository contains the standalone Clawd firmware and does not include the original factory desktop or Brookesia source. Flashing `tools/flash.sh` installs the standalone Clawd firmware and does not preserve the original desktop applications. WLAN setup in the standalone firmware is implemented independently of the original desktop.

## Repository contents

- `firmware/clawd_esp32` contains the standalone Arduino firmware, GIF decoder, board configuration, custom partition table, and GIF fallback assets.
- `bridge` contains the WebSocket-to-USB or WebSocket-to-WLAN status bridge.
- `desktop` contains the complete ESP32 desktop-mirror integration package and installer.
- `tools/setup-desktop.sh` installs the desktop integration into an existing or freshly cloned Clawd on Desk source tree.
- `tools/start-desktop.sh` starts Clawd on Desk with USB-preferred, WLAN-fallback mirroring.
- `tools/build.sh` installs pinned dependencies, compiles the firmware, and creates the SPIFFS image.
- `tools/flash.sh` detects the serial port and flashes bootloader, partition table, application, and SPIFFS.
- `tools/ota.sh` uploads a newly built application over WLAN without erasing saved WLAN credentials or GIF assets.
- `tools` also contains the SVG-to-Arduino helper and generated drawing snippets used during development.

## Optional bridge dependencies

```bash
python3 -m pip install websocket-client
# Add pyserial too when using the USB fallback
python3 -m pip install pyserial
python3 bridge/bridge.py --help
```

## Excluded from this repository

- The Electron `clawd-on-desk` source tree itself. The setup script can clone it locally from the official repository, then apply the integration package from `desktop`.
- Local dependency directories and build outputs
- Device Flash backups
- Prebuilt firmware binaries and local logs

## Source and asset notices

The ESP32 work in this repository was developed for this project. The Clawd animation assets and derived drawing data originate from the Clawd on Desk project and remain subject to the original license and notices in `CLAWD-ON-DESK-LICENSE.txt`. The firmware targets the Waveshare ESP32-S3-Touch-AMOLED-2.16 board, while the repository keeps only the project-specific board configuration needed to build the Clawd firmware.
