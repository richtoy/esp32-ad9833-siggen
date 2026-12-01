# SigGen — ESP32 T-Display + AD9833/MCP41010 signal generator

A Wi-Fi signal generator with a built-in monitor scope. The TTGO T-Display either
offers its own hotspot or joins your Wi-Fi network. A web page controls every feature
of the AD9833 + MCP41010 module, and the ESP32's ADC samples the output so you can
see it live in the browser.

- **[Design overview](docs/OVERVIEW.md)**: architecture, tasks, Wi-Fi state machine,
  WebSocket protocol, scope processing.
- **[Breadboard layout](docs/breadboard.svg)**: the 3-wire mini-breadboard build.

![The finished build: T-Display with the AD9833/MCP41010 module plugged in beside it on a mini breadboard](docs/hardware.jpg)

![Scope view: 1 kHz sine from the AD9833, captured by the ESP32 ADC](docs/screenshots/scope.jpg)

| Generator | FFT with peak labels |
|---|---|
| ![Generator](docs/screenshots/generator.jpg) | ![FFT](docs/screenshots/scope-fft.jpg) |
| **Registers & power** | **Sweep** |
| ![Registers](docs/screenshots/registers.jpg) | ![Sweep](docs/screenshots/sweep.jpg) |

## Build & flash

1. Install **VS Code + PlatformIO** (or the PlatformIO CLI).
2. Open this folder and run **Upload** (`pio run -t upload`). The web page is compiled
   into the firmware, so there is no separate filesystem upload.
3. After the first flash you can update over Wi-Fi: **Settings → Firmware update**, using
   `.pio/build/tdisplay/firmware.bin`.

`platformio.ini` pins **Arduino-ESP32 core 3.3.13** (pioarduino platform `55.03.313`).
Core 4.0 is now the default, but it breaks the TFT_eSPI display library, so don't
switch to `stable` until TFT_eSPI is updated.

Status: builds cleanly (RAM 23 %, flash 61 % of the OTA slot) and is running on a
T-Display with the AD9833/MCP41010 module, reachable at http://siggen.local.

## Wiring — mini breadboard (170 holes), 3 jumper wires

![Breadboard layout](docs/breadboard.svg)

Rows 1–17, columns a–e | gap | f–j. The T-Display goes in rows **6–17**, screen up,
USB end at row 17 hanging off the end of the board. Its pins go in columns **b** and **i**,
leaving columns **a** and **j** free.

| Row | Left pin (b) | Right pin (i) | Column j |
|---|---|---|---|
| 6 | GND | 3V | R1 leg |
| 7 | GND (J1 from **a**) | 36 | |
| 11 | 2 | **32 (scope)** | J2 |
| 12 | 15 | **33** | module **CS** |
| 13 | 13 | **25** | module **DAT** |
| 14 | 12 | **26** | module **CLK** |
| 15 | GND | **27** | module **FSY** |
| 16 | GND | **GND** | module **GND** |
| 17 | 3V | **5V** | module **VCC** |

The module's 6-pin header plugs straight into **column j, rows 12–17**, with the module
board hanging off the edge of the breadboard. **No wires are needed for power or SPI.**

**Scope input (rows 1–5):**

| Part | From | To |
|---|---|---|
| J1 jumper | 7a (GND) | 4a — row 4 left becomes GND |
| J2 jumper | 11j (GPIO32) | 5j — row 5 right becomes the ADC node |
| J3 jumper | module OUT | 1j — row 1 right becomes the input |
| C1 1 µF ceramic | 1g | 3g — row 3 right is the bias node |
| R1 100 k | 6j (3V3) | 3j |
| R2 100 k | 3f | 4e (across the gap, to GND) |
| R3 1 k | 3h | 5h |
| C2 100 pF | 5f | 4d (across the gap, to GND) |

**Check before powering up:**
- **Module pin order.** This layout assumes the module's header reads CS, DAT, CLK,
  FSY, GND, VCC, ending with **GND then VCC** on the outside. If the four signal pins
  are in a different order, swap the numbers in `include/config.h`. If VCC/GND are not at
  the end, use 6 jumpers instead.
- **Breadboard fit.** If your breadboard doesn't leave a free column outside the
  T-Display's pins, use 6 female–male jumpers for the module instead.
- **5 V vs 3.3 V.** The 5V pin only has power on USB, not on battery. At 5 V the MCP41010's
  logic inputs are slightly out of spec for 3.3 V signals (it wants 3.5 V for a high). It
  usually works; if the amplitude control behaves erratically, bend the module's VCC pin
  out and run one jumper from it to **17a (3V)** instead.
- **Measure the module OUT first.** If it exceeds about 3 Vpp, add a 10 k / 10 k divider
  before C1 and set **Calibrate → Probe gain = 2**.

## First use

1. Power up. The screen shows the hotspot **SigGen-XXXX**, password **siggen123**, and a
   QR code. Scan the QR code with your phone to join.
2. The captive portal opens (or browse to **http://192.168.4.1**). Choose:
   - **Control it from this device**: stay on the hotspot, or
   - **Connect SigGen to my Wi-Fi**: pick a network and enter its password. The page
     shows SigGen's new LAN address (also **http://siggen.local**). The hotspot closes
     30 s later.
3. On later boots it joins your Wi-Fi automatically. If that fails within 15 s, it
   falls back to the hotspot.

**Buttons:**
- Left (GPIO0): short press = output on/off; hold = turn the hotspot on;
  hold while powering up for 3 s = forget Wi-Fi.
- Right (GPIO35): short press = next screen (Network / Signal / Scope / System);
  hold = preset picker (right button steps through presets, left button loads).

## Web page

- **Generator**: frequency (0.1 Hz to about 5 MHz, 0.093 Hz resolution), scroll-wheel
  tuning, waveform (sine, triangle, square, square ÷2), amplitude (raw, or in volts after
  calibration), output on/off, phase.
- **Registers & power**: FREQ0/1, PHASE0/1, which register is active, a live control-word
  bit view, SLEEP1/SLEEP12, crystal ppm trim, supply voltage.
- **Modulation**: FSK or PSK keying at 0.1–5000 symbols/s. Keys alternately, or from a
  0/1 bit pattern, or from text (8-bit ASCII). Sync output on GPIO17.
- **Sweep**: linear or log, single/repeat/up-down, 1 kHz step rate, phase-continuous
  (ping-pong between registers). Shows progress.
- **Scope**: 100 µs–100 ms/div, auto/normal/single trigger with edge and level,
  measurements (frequency, Vpp, RMS, mean, duty), FFT view with labelled peaks,
  peak hold (FFT and min/max envelope), and **equivalent-time
  sampling** for repeating signals far above the real sample rate.
- **Calibrate**: probe gain, pot direction, one-click amplitude calibration (about 10 s).
- **Presets**: 10 named slots. **Settings**: Wi-Fi, OTA firmware update.

**Scope limits:** the ESP32 ADC gives roughly 9–10 useful bits and isn't linear. Real
waveform display works well up to about 20–50 kHz. ETS mode reconstructs steady
waveforms up to a few hundred kHz. Treat it as a monitor, not a lab scope.

## Code map

| File | Role |
|---|---|
| `include/config.h` | Pins and settings — change pins here |
| `src/AD9833.*`, `src/DigiPot.h` | Chip drivers |
| `src/SignalEngine.*` | Owns the SPI bus; sweep and FSK/PSK timing |
| `src/Scope.*` | ADC DMA capture, trigger, measurements, ETS, battery |
| `src/NetManager.*` | Hotspot / Wi-Fi state machine, captive DNS, mDNS |
| `src/WebUI.*` | HTTP + WebSocket, calibration, presets, OTA |
| `src/Display.*` | TTGO screens and buttons |
| `web/` | Browser UI (embedded into the firmware at build time) |
| `docs/` | Design overview and breadboard drawing |

## Licence

MIT — see [LICENSE](LICENSE).
