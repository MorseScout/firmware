# Morse Scout firmware

Morse Scout is a standalone, touchscreen Morse code trainer for amateur radio
operators and learners. It runs on the Elecrow CrowPanel Advanced 7-inch
ESP32-P4 display and is built for deliberate, repeatable practice without a
computer or network connection during normal use.

The project is inspired by the original **Morse Tutor** by Bruce E. Hall,
W8BH. Morse Scout is an independent ESP32-P4 implementation with a touch
interface, custom hardware and expanded practice modes.

This repository contains the firmware source code. The user manual, build
guide and ready-to-install firmware are on [morsescout.com](https://morsescout.com/).

## What it does

- **Send Practice** for straight keys, paddles and bug-style sending, with
  timing feedback.
- **Copy** drills for characters, words and amateur radio call signs.
- **Receive** practice for letters, words and whole books, with offline speech
  that can say each word before or after it is sent.
- **QSO Practice** and other activities, described in the
  [Morse Scout manual](https://morsescout.com/manual/activities/).
- **Computer Link**: in Send Practice, Morse Scout appears to a computer as a
  USB keyboard or MIDI device, so your key or paddle can be used with
  [Vail](https://vailmorse.com/) and other Morse programs.
- Settings for keyer timing, sidetone, input profiles, Wi-Fi and exercises.

Speech is produced on the device by **SanoTTS** with the Heart voice, a
compact neural text-to-speech model that runs in PSRAM at close to real time.

## Hardware

| Part | Where to find it |
| --- | --- |
| Elecrow CrowPanel Advanced 7-inch ESP32-P4 (1024 x 600 touchscreen, ESP32-C6 Wi-Fi co-processor) | Elecrow |
| Morse Scout custom I/O board (key and paddle inputs, encoder, volume, RTC, speaker audio) | [MorseScout/hardware](https://github.com/MorseScout/hardware) |
| 3D-printed enclosure | [MorseScout/enclosure](https://github.com/MorseScout/enclosure) |

## Repository layout

| Path | Contents |
| --- | --- |
| `main/` | Application entry point |
| `components/` | Firmware components: activities and practice logic (`app_logic`), board drivers (`board_support`), user interface (`ui`), settings (`system_config`), USB Computer Link (`usb_link`), speech integration (`sanotts_engine`) and others |
| `config/` | Elecrow build configuration, partition table and hardware profile |
| `data/` | Practice content written to the device's internal storage: word lists, Q codes, call sign tables, presets and public-domain books |
| `c6_firmware/` | Additions to the ESP32-C6 Wi-Fi co-processor firmware and its build script |
| `tools/` | Build, flash and setup scripts |

The user interface is designed in [EEZ Studio](https://github.com/MorseScout/eez-studio)
and generated as LVGL C code in `components/ui/`.

## Third-party code

Third-party source code is not stored in this repository. The build gets it
from its upstream at a pinned version:

- **ESP-IDF Component Manager** downloads LVGL 9.5, ESP-Hosted, the display,
  touch, USB and Wi-Fi drivers and the other components named in the
  `idf_component.yml` files. `dependencies.lock` pins their versions.
- **`tools/fetch_third_party.py`** fetches the files listed in
  `tools/third_party.json` and checks the SHA-256 of every file:

| Component | Upstream | Licence |
| --- | --- | --- |
| FatFs R0.15 with exFAT enabled | [ESP-IDF v6.0.1](https://github.com/espressif/esp-idf/tree/v6.0.1/components/fatfs), copied from your ESP-IDF installation | FatFs licence and Apache-2.0 |
| wolfSSL 5.9.2, wolfCrypt subset | [wolfSSL/wolfssl](https://github.com/wolfSSL/wolfssl) | GPL-3.0 |
| SanoTTS runtime, misaki pronunciation tables and Heart voice | [MorseScout/sanotts](https://github.com/MorseScout/sanotts), a fork of [Ampixa/sanoTTS](https://github.com/Ampixa/sanoTTS) | MIT, Apache-2.0 and GPL-3.0 |

The interface fonts are generated from Roboto and Roboto Mono (Apache-2.0).

## Set up the development environment

The firmware is built with ESP-IDF v6.0.1 for the ESP32-P4. The helper
scripts are PowerShell scripts, and the build is tested on Windows.

1. Install [Git](https://git-scm.com/).
2. Install ESP-IDF **v6.0.1** with the Espressif Installation Manager. Follow
   the [ESP-IDF v6.0.1 Get Started guide](https://docs.espressif.com/projects/esp-idf/en/v6.0.1/esp32p4/get-started/index.html)
   and select version v6.0.1. The scripts in `tools/` expect the default
   Windows location, `C:\Espressif`.
3. Clone this repository:

   ```powershell
   git clone https://github.com/MorseScout/firmware.git
   cd firmware
   ```

4. Open the **ESP-IDF 6.0.1 PowerShell** terminal created by the installer, or
   load its profile in a PowerShell window:

   ```powershell
   . 'C:\Espressif\tools\Microsoft.v6.0.1.PowerShell_profile.ps1'
   ```

   Run every following command in this terminal, from the repository root.

5. Fetch the pinned third-party files:

   ```powershell
   python tools\fetch_third_party.py
   ```

## Build

1. Download the ESP-IDF components. This first configuration stops with an
   "Invalid C6 bundle" error because the Wi-Fi co-processor image has not been
   built yet. That is expected.

   ```powershell
   idf.py -B build-elecrow -D BOARD_PROFILE=elecrow reconfigure
   ```

2. Build the ESP32-C6 Wi-Fi co-processor image. The P4 firmware carries it and
   offers to install it on the C6 when needed.

   ```powershell
   .\c6_firmware\build_c6_firmware.ps1
   ```

3. Build the ESP32-P4 firmware:

   ```powershell
   .\tools\board-build.ps1 -Board elecrow
   ```

   A successful build ends with `Project build complete`. The output is in
   `build-elecrow\`.

Always build with `-Board elecrow` (or `-D BOARD_PROFILE=elecrow`). The build
stops if no board profile is selected.

## Flash a device

Connect the board's **USB TO UART** port. Replace `COM5` with your port.

For a board that does not run Morse Scout yet, write the firmware, the
practice content and the voice:

```powershell
idf.py -B build-elecrow -p COM5 flash
idf.py -B build-elecrow -p COM5 storage-flash
idf.py -B build-elecrow -p COM5 sanotts-flash
```

`storage-flash` replaces the practice content on the internal storage, and
`sanotts-flash` writes the speech voice. Both change only when `data\` or the
voice change, so later updates usually need only the firmware.

To update a board that is already running Morse Scout, use:

```powershell
.\tools\flash-with-display-prep.ps1 -Port COM5
```

It asks the running firmware to switch the display off cleanly before the
board enters the bootloader, which avoids temporary image retention on the
panel, and then builds and flashes the firmware.

Users who only want to install a released version can use the browser updater
described in the [firmware update guide](https://morsescout.com/support/firmware-update/).

## Contributing

Bug reports, ideas and pull requests are welcome. See the
[contribution guide](https://github.com/MorseScout/firmware/blob/main/CONTRIBUTING.md)
and the [issue tracker](https://github.com/MorseScout/firmware/issues).

## Licence

The Morse Scout firmware is licensed under the GNU General Public License,
version 3 or later. See
[LICENSE](https://github.com/MorseScout/firmware/blob/main/LICENSE).
Third-party components keep their own licences.

"Morse Scout" and the Morse Scout logo are not covered by the licence. If you
build or modify a device, please give it a different name unless you have
permission.
