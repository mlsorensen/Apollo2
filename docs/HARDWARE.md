# Supported hardware

The four boards the firmware is built and published for, in detail. The
short version — and the buying advice — lives in the README's
[Which board?](../README.md#which-board) table.

## Supported boards

| Board | Best for | Display | Wired paddle (Auto shot) | Notes |
|-------|----------|---------|--------------------------|-------|
| **ESP32‑P4‑WIFI6‑Touch‑LCD‑5** | Mounting on the Micra | 5" 1280×720, MIPI‑DSI (HX8394) | **Yes.** Opto cable ([sheet](wiring/wiring-p4-5-4.3-opto-cable.pdf)) or Apollo Link ([sheet](wiring/wiring-p4-5-4.3-apollo-link.pdf)) | **The default pick.** ESP32‑P4, 32 MB flash / 32 MB PSRAM, WiFi 6 + BLE via an on‑board ESP32‑C6. UI scaled 1.5×. Speaker, microSD, battery monitoring. No enclosure — printable shells are [in the repo](../hardware/3d-prints/). |
| **ESP32‑P4‑WIFI6‑Touch‑LCD‑4.3** | Mounting on the Micra, smaller screen | 4.3" 800×480, MIPI‑DSI (ST7701) | **Yes.** Opto cable ([sheet](wiring/wiring-p4-5-4.3-opto-cable.pdf)) or Apollo Link ([sheet](wiring/wiring-p4-5-4.3-apollo-link.pdf)) | **The same board as the LCD‑5** — identical processor, radio, audio, battery path, SD slot and paddle pins; only the panel differs. Choose between them on screen size and a small price difference. UI at 1:1 (800×480). Its own printed shell, its own firmware image. |
| **ESP32‑S3‑Touch‑LCD‑4.3C / 4.3C‑BOX** | Mounting on the Micra with nothing to build | 4.3" 800×480, RGB parallel | **Yes.** Built‑in opto, 3 wires ([sheet](wiring/wiring-s3-4.3c.pdf)) | **The no‑DIY pick:** the only supported board that is both a finished box *and* pre‑isolated. Slower than the P4s (ESP32‑S3R8, 16 MB flash / 8 MB octal PSRAM). Dimmable backlight, battery monitoring, PCF85063 RTC, speaker, microSD. |
| **ESP32‑P4‑WIFI6‑Touch‑LCD‑X 8"** | Counter‑top companion | 8" 1280×800, MIPI‑DSI (JD9365) | **Yes.** Opto cable ([sheet](wiring/wiring-p4-x8-opto-cable.pdf)) or Apollo Link ([sheet](wiring/wiring-p4-x8-apollo-link.pdf)) | Finished box, biggest screen, same P4 electronics as the LCD‑5. UI scaled 1.6×. Verified on hardware (v3 silicon). |

**Two ESP32‑P4 chip revisions.** The P4‑5 and P4‑4.3 have shipped with two
generations of ESP32‑P4 silicon under the same product name: rev v1.x
(engineering‑sample silicon, sold in volume until about August 2026, 360 MHz)
and rev v3.x (production silicon since then, 400 MHz). The two are
binary‑incompatible, so each has its own firmware image (`…-rev3` for v3),
and the device updates itself along the right line once flashed. There is no
user‑visible difference in Apollo. The [web flasher](https://mlsorensen.github.io/Apollo2/)
reads the revision off a board already running Apollo; on a blank board pick it
on the card (`esptool chip-id` tells you: "revision v1.3" or "v3.2"). The X 8"
has only ever shipped with v3 silicon.

## Auto‑shot wiring (optional)

Needed only for **Auto shot** and **auto‑flush**; **Shot detect** works
unwired. The one‑page sheets are linked per board in the table above.

| Wiring | Boards | Paddle works with Apollo off | Extra |
|---|---|---|---|
| **Built‑in opto** | 4.3C | No | Three wires, no module |
| **Opto cable** (the usual choice) | P4 | No | Needs a small opto module |
| **[Apollo Link](WIRING.md#apollo-link-optional-p4-boards)** | P4 | **Yes** | Open‑hardware board; the same cable can power the display |

Photos and background: [wiring guide](WIRING.md).

## Scales

A supported Bluetooth scale (Bookoo Themis, Acaia Umbra / Lunar / Prochef /
Pyxis, Felicita Arc, or Varia Aku — Pyxis and Aku untested, the Arc tested by
its contributor) is optional but unlocks the shot
timer, flow graph, and brew‑by‑weight features.

## Power, battery, and RTC

The boards run from **USB‑C power** — that's the normal way to use them. An
optional battery can be installed (the boards have a battery connector), but
it only lasts a few hours, so treat it as a nice‑to‑have for moving the device
around, not a way to run it. An optional **RTC coin cell** (on the 4.3C,
which has one) keeps the clock through a power‑off — but it's only
needed if you *don't* configure Wi‑Fi + NTP, which sets the time automatically
on every boot.
