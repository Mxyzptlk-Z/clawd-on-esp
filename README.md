# Clawd on ESP32

Clawd desktop pet integration for the Waveshare ESP32-S3-Touch-AMOLED-2.16.

This repository contains the ESP32-side work and the original Waveshare Factory/Brookesia source baseline used for the planned integrated firmware. The Electron `clawd-on-desk` application source is intentionally not included.

## Current contents

- `firmware/clawd_esp32` contains the standalone Arduino firmware, GIF decoder, board configuration, and local GIF fallback assets.
- `bridge` contains the optional WebSocket-to-serial status bridge.
- `tools` contains the SVG-to-Arduino helper and generated drawing snippets used during development.
- `waveshare/factory` contains the original Factory launcher source, including the Settings and WLAN path.
- `waveshare/brookesia` contains the Brookesia runtime baseline referenced by the Factory project.

## Planned integrated architecture

The target firmware will retain the original Waveshare launcher and applications, including `Settings → WLAN`, and add a Clawd entry point to the launcher. The current Arduino firmware remains available as a standalone display and transport prototype.

## Standalone firmware

The standalone firmware targets `ESP32S3 Dev Module` with OPI PSRAM and USB CDC enabled. It uses the Waveshare Arduino libraries and stores GIF fallback assets in SPIFFS.

The board-side state protocol and frame mirror are documented in the source comments. The optional bridge can map Clawd LAN Approval WebSocket state updates to the serial state protocol.

## Optional bridge dependencies

```bash
python3 -m pip install pyserial websocket-client
python3 bridge/bridge.py --help
```

## Factory integration baseline

The Factory source is retained under `waveshare/factory`. Its documentation describes the launcher and the `Settings → WLAN` flow. The source is included as a baseline for the integrated Clawd application work.

## Excluded from this repository

- The Electron `clawd-on-desk` source tree
- Local dependency directories and build outputs
- Device Flash backups
- Prebuilt firmware binaries and local logs

## Source and asset notices

The ESP32 work in this repository was developed for this project. The Clawd animation assets and derived drawing data originate from the Clawd on Desk project and remain subject to its original license and notices. The Waveshare source under `waveshare/` retains the upstream license files included with that source tree.
