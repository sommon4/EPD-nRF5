# English firmware for the 4.2" EPD-nRF5 e-paper clock (Singapore edition)

This fork changes the Chinese lunar-calendar firmware of the small 4.2-inch Bluetooth e-paper clock into an English clock for Singapore. It is a fork of [tsl0922/EPD-nRF5](https://github.com/tsl0922/EPD-nRF5). All credit for the original firmware goes to its author. The license stays GPL-3.0.

![Clock face](sg/images/clock-face-2x.png)

One screen shows:

- 24-hour time, date, weekday and ISO week number, battery voltage
- The month calendar. Sundays and Singapore public holidays are red. Today has a box.
- The next Singapore public holiday, with its date and the days that remain
- Singapore temperature and today's chance of rain (sent from the web portal)
- Your own countdown with a title (sent from the web portal)

The time changes every minute **without a whole-screen flash**. Only the segments that change are redrawn (about 1 s). A full three-colour refresh runs every hour and after each update from the portal. This removes any light ghosting.

![Pixels driven at a minute change](sg/images/minute-refresh.png)

## Status: please read before you install

- This firmware was tested on **one** clock. Compatible hardware is listed below.
- The no-flash minute refresh uses a waveform table that we made and tested on that one panel. Other panels can need a different table (see [Refresh modes](#refresh-modes)). If the minute change looks wrong, set mode 0 (a full refresh every minute).
- The firmware has Singapore public holidays for **2026 and 2027** only (MOM lists). After 2027 the calendar shows only Sundays in red until somebody adds the next list.
- No backup of the factory firmware is made. To go back, install an official [EPD-nRF5 release](https://github.com/tsl0922/EPD-nRF5/releases) with the same method.
- You install firmware at your own risk.

## Compatible hardware

| Item | Value on the tested clock |
|---|---|
| Bluetooth name | `NRF_EPD_XXXX` (4 hex digits) |
| MCU / SoftDevice | Nordic nRF52811, S112 v7.3.0 |
| Panel | 4.2" 400 × 300 black/white/red, SSD1683 controller, EPD-nRF5 model ID `0x16` |
| Pins | MOSI 20, SCK 19, CS 6, DC 5, RESET 4, BUSY 3, BS 2, enable 7 |
| Factory firmware | EPD-nRF5 (Chinese calendar), version `0x1a` |
| Bootloader | Nordic Secure DFU that accepts packages signed with EPD-nRF5's `tools/priv.pem` |

If your clock runs the factory EPD-nRF5 firmware and shows an `NRF_EPD_XXXX` name, it is very probably compatible.

## Install

You need the file [`sg/firmware/sg3t-dfu.zip`](sg/firmware/sg3t-dfu.zip). Compare its SHA-256 with [`sg/firmware/SHA256SUMS`](sg/firmware/SHA256SUMS).

**Option A: Python on a computer (tested on macOS).** Use Python 3.9 or newer.

```sh
python3 -m pip install "bleak==1.1.1"
python3 sg/tools/install_clock.py --device NRF_EPD_XXXX \
  --install sg/firmware/sg3t-dfu.zip \
  --sha256 601ff9391022cf7a5217922a4ef52b4cda531dc5fce4904a09f4507e83441b20
```

Close every other Bluetooth connection to the clock first. The tool prints the current firmware version, puts the clock in update mode, sends the package and checks that the clock restarts as `SG3T-nrf52811`. On Apple's Python 3.9, pin `pyobjc-core==11.1` and the matching `pyobjc-framework-*==11.1` packages if the installation of `bleak` fails to compile.

**Option B: Nordic's "nRF Device Firmware Update" phone app.** The clock uses the standard Nordic Secure DFU with a buttonless trigger. So the app should work with `sg3t-dfu.zip`, but we did not test it.

## Set up the clock

1. Open the portal at **https://sommon4.github.io/EPD-nRF5/** in Chrome (desktop or Android). It needs Web Bluetooth.
2. Connect to the clock. Send the time and choose **Clock** mode.
3. Send the weather (Open-Meteo forecast for Singapore) and, if you want, a countdown title and date.
4. Disconnect. The clock keeps time on its own. Countdown and weather stay in memory only, so send them again after a restart or an update.

The original EPD-nRF5 image editor stays available at `/editor/` on the same site.

## Refresh modes

Read or change the minute refresh with `sg/tools/clock_refresh.py` (Bluetooth command `0x26`). The setting stays after a restart.

| Mode | Minute refresh |
|---|---|
| 0 | Full three-colour refresh every minute (about 15–20 s, whole-screen flash) |
| 1 | Panel's own mode-2 waveform at 90 °C. Empty on the tested panel. |
| 2 | Panel's own mode-2 waveform at room temperature. Flashes the whole screen for about 7.5 s. |
| 3 | Panel's own mode-2 waveform at a temperature that you choose (`--temp`) |
| 4 | **Default.** The firmware's own waveform table drives only pixels that change. |

```sh
python3 sg/tools/clock_refresh.py --device NRF_EPD_XXXX            # read status
python3 sg/tools/clock_refresh.py --device NRF_EPD_XXXX --mode 0   # safe full refresh
```

If mode 4 looks wrong on your panel, test another table without a new install (it stays in RAM until a restart):

```sh
python3 sg/tools/lut_tool.py --device NRF_EPD_XXXX --polarity normal      # digits do not change at all
python3 sg/tools/lut_tool.py --device NRF_EPD_XXXX --white-extra 63       # grey trace where a segment turns off
python3 sg/tools/lut_tool.py --device NRF_EPD_XXXX --frames 30            # new segments look grey
```

What we found on the tested panel:

- **Mode 1:** the 90 °C waveform slot is empty.
- **Mode 2:** the room-temperature waveform flashes the whole screen.
- **Mode 4:** on this panel, VSH1 drives pixels to white and VSL to black. That is the opposite of GxEPD2's SSD1680 table. Pixels that turn white also need an extra phase. If you get a different table to work on your panel, please open an issue with your values.

## Build from source

The source changes are the three commits on this branch after upstream commit `3036097`. To build with Arm GNU Toolchain 14.2.Rel1:

```sh
python3 sg/build/build_nrf52811.py . build
arm-none-eabi-objcopy -I ihex -O binary build/EPD-nRF52811-English.hex app.bin
python3 sg/build/make_dfu.py app.bin tools/priv.pem sg3t-dfu.zip
```

`make_dfu.py` takes the raw application binary, which starts at `0x19000`. The package uses hardware version 52, S112 firmware ID `0x126` and DFU application version `0x21`. It is signed with the public EPD-nRF5 key `tools/priv.pem`. The GitHub Actions workflow **Firmware (SG)** runs these steps on every push and uploads the HEX and the DFU package. A clean build reproduces `firmware/sg3t.hex` byte for byte.

## Bluetooth commands added (EPD service, command characteristic)

| Command | Meaning |
|---|---|
| `0x20 t3 t2 t1 t0 tz mode` | Set UTC time, time-zone offset in hours, display mode (2 = clock) |
| `0x22 …` | Countdown: target time and a 1-bit title picture (up to 1024 bytes) |
| `0x24 …` | Singapore rain forecast (7 days) and current temperature |
| `0x25` | Status: countdown, forecast, refresh counter |
| `0x26 [mode] [temp]` | Read or set the minute refresh mode |
| `0x27 offset data…` / `0x27 FF` | Load a mode 4 waveform table into RAM / restore the built-in table |

[`sg/portal/protocol.js`](sg/portal/protocol.js) contains the exact packet encoding as code.

## Use it outside Singapore

- **Time zone:** `TIME_ZONE` in `sg/portal/protocol.js` and the offset `8` in `clockPacket`.
- **Weather location:** `latitude` and `longitude` in `sg/portal/app.js` (Open-Meteo).
- **Public holidays:** the table `sg_holidays` in `GUI/GUI.c` holds day numbers since 1970-01-01. Each year, add the new MOM list (MOM usually publishes it in June) or replace the table with your country's holidays.

## License and credits

- Firmware: GPL-3.0, based on [EPD-nRF5](https://github.com/tsl0922/EPD-nRF5) by tsl0922.
- Partial-refresh research: [GxEPD2](https://github.com/ZinggJM/GxEPD2) (SSD1683 RAM use for differential refresh), Waveshare `EPD_4in2_V2` and Adafruit `SSD1683_GRAY4_LUT` (waveform table layout), and the Solomon Systech SSD1683 datasheet.
- Holiday dates: Ministry of Manpower, Singapore.

---

## The original EPD-nRF5 project

The text below is the README of [tsl0922/EPD-nRF5](https://github.com/tsl0922/EPD-nRF5) at the commit this fork is based on. Everything it describes (web image editor, calendar mode, other panels) is still in this firmware; the original web editor is at `/editor/` on the GitHub Pages site.

E-paper display calendar firmware with support for Chinese lunar calendar, solar terms, and holiday schedules. It can also transmit images via Bluetooth to the e-paper display for use as a digital photo frame. The calendar interface is adapted for common 4.2-inch and 7.5-inch e-paper resolutions, and the same firmware can drive different screen sizes (screen size and driver can be switched online through the web interface).

Supported MCUs: `nrf51822` / `nrf51802` / `nrf52811` / `nrf52810`. For e-paper displays, it supports common `UC81xx` / `SSD16xx` series drivers (black & white / 3-color / 4-color). It also supports custom pin mapping from the e-paper display to the MCU, sleep/wake functionality (NFC / wireless charger), and Bluetooth OTA firmware updates.

![](docs/images/3.jpg)

### Web Interface

This project includes a web-based interface implemented using Web Bluetooth API. You can use it on your phone or computer by visiting the URL below, or by directly double-clicking `html/index.html` locally.

- URL: https://tsl0922.github.io/EPD-nRF5
- Demo Video: https://www.bilibili.com/video/BV1KWAVe1EKs
- Discussion Group: [1033086563](https://qm.qq.com/q/SckzhfDxuu) (Click the link to join the chat group)

![](docs/images/0.jpg)

The web interface supports multiple image dithering algorithms and allows you to doodle on images and add text. In addition to displaying images as a digital photo frame, it can also switch to calendar mode to display monthly calendars, Chinese lunar calendar solar terms, holidays, and work schedule adjustments.

### Supported Devices

[View Documentation](docs/devices.md).

### Development

[View Documentation](docs/develop.md).

### Acknowledgments

This project uses or references code from the following projects:

- [ZinggJM/GxEPD2](https://github.com/ZinggJM/GxEPD2)
- [waveshareteam/e-Paper](https://github.com/waveshareteam/e-Paper)
- [atc1441/ATC_TLSR_Paper](https://github.com/atc1441/ATC_TLSR_Paper)
