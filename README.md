# T-Deck Plus personal dashboard

Standalone LVGL firmware for the LILYGO T-Deck Plus (ESP32-S3, 16 MB flash, 8 MB PSRAM).

**Cortana**, the voice assistant, is on the `cortana` branch. Start with [docs/CORTANA_STATUS.md](docs/CORTANA_STATUS.md).

## Set up on another computer

```powershell
git clone https://github.com/iitugii/tdeck.git
cd tdeck
python -m venv .venv
.\.venv\Scripts\pip.exe install platformio==6.2.0
.\.venv\Scripts\pio.exe run -e tdeck_plus
```

Flash over USB, replacing `COM5` with the device's port:

```powershell
.\.venv\Scripts\pio.exe run -e tdeck_plus -t upload --upload-port COM5
```

Last built with LVGL 9.6.1, TFT_eSPI 2.5.43, SensorLib 0.3.4, TinyGPSPlus 1.1.0 and ArduinoJson 6.21.6.

Saved Wi-Fi networks and settings live on the device, not in this repository.

## Tests

```powershell
python -m unittest discover -s tests
.\.venv\Scripts\pio.exe test -e weather_tests -f test_weather_forecast --upload-port COM5 --test-port COM5
```

The second command runs on the device and replaces the dashboard, so upload the firmware again afterwards. It needs a saved Wi-Fi network in range and working GPS. Don't run it while a build is running.

## Hardware notes

- The display and SD card share one SPI bus owned by TFT_eSPI. Don't create a second SPI owner.
- The bootloader must use DIO flash mode. Don't force QIO.
- All Wi-Fi scanning and connecting goes through `src/wifi_manager`.

## Flash layout

`partitions/launcher_16mb.csv` gives the app 8 MB and reserves about 7.9 MB as `storage` (not used yet) for mesh data. `dist/TDeckPersonalDashboard-app.bin` is the app-only image for importing into Launcher later; Launcher uses its own partition table.

If `src/cortana/cortana_secrets.h` exists, builds go to `dist-private/` instead, because they contain your keys. Git ignores that folder; don't share its files. See `docs/CORTANA.md`.

## Next: mesh

The goal is a Mesh screen that looks and works much like Meshtastic's fancy GUI on ESP32 ([meshtastic/device-ui](https://github.com/meshtastic/device-ui)). It is still a placeholder.

To decide first:

- Build on Meshtastic firmware and add the dashboard to it, or add a Meshtastic-compatible radio stack to this firmware.
- Licensing: `device-ui` and the Meshtastic firmware are GPL-3.0, so reusing their code puts this project under GPL-3.0 terms when distributed.
