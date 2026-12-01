# SigGen — design overview

This document explains how the firmware is put together: the hardware, the
software tasks and how they share it, the network state machine, the browser
protocol and the scope's signal processing. For building, wiring and day-to-day
use, see the [README](../README.md).

## 1. Hardware

```
             +----------------------------- T-Display (ESP32) -----------------------------+
             |  VSPI 18/19/5/16/23/4 ─► ST7789 135x240 display      GPIO0, GPIO35 ◄─ buttons |
             |  GPIO34 + GPIO14 ◄─ battery/USB divider                                        |
             |                                                                                |
  module ◄───┤  HSPI (GPIO matrix): CLK 26, DAT 25, FSY 27 (AD9833), CS 33 (MCP41010)         |
  OUT ──► conditioning ──► GPIO32 (ADC1_CH4)            GPIO17 ─► sync / marker out          |
             +--------------------------------------------------------------------------------+
```

| Part | Role | Interface |
|---|---|---|
| ESP32 (T-Display) | Wi-Fi, web server, control, scope ADC | — |
| AD9833 | DDS: 28-bit tuning word, 25 MHz clock (0.093 Hz steps), sine/triangle/square | SPI mode 2, 16-bit words |
| MCP41010 | 8-bit digital pot setting the output amplifier gain | SPI mode 0, command + data byte |
| Op-amp on the module | Buffers and amplifies the DDS output | — |
| Conditioning network | 1 µF AC coupling, 100k/100k bias to 1.65 V, 1k + 100 pF filter | → GPIO32 |

Both chips share one SPI bus (clock and data), with separate chip selects.
Because they need different SPI modes, every write opens its own SPI transaction
with that chip's settings. The display stays on its own bus (VSPI), so the TFT
library never competes with the generator.

**Pin choice:** the four SPI pins (33, 25, 26, 27) are consecutive on the
T-Display's right-hand header, followed by GND and 5V. So the module's
CS-DAT-CLK-FSY-GND-VCC header plugs into the breadboard beside them with no wires.
The scope uses GPIO32 rather than GPIO36, because the T-Display has a 270 pF
capacitor between GPIO36 and 37.

## 2. Software structure

```
                ┌──────────── core 0 ────────────┐   ┌──────────── core 1 ──────────────┐
 Browser ⇄ WS ⇄ │ AsyncTCP task: WebUI handlers   │   │ "gen" task  (SignalEngine)        │
 Browser ⇄ HTTP │   commands ──► engine.apply()  ─┼──►│   sweep / keying steps,           │
                │   ◄── binary scope frames ◄─────┼───┤   woken by an esp_timer           │
                │ Wi-Fi / lwIP                    │   │ "scope" task (Scope)              │
                └─────────────────────────────────┘   │   ADC DMA, trigger, measure, ETS  │
                                                      │ Arduino loop task                 │
                                                      │   net.loop()  WebUI::loop()       │
                                                      │   Display::loop()                 │
                                                      │ "cal" task (only while running)   │
                                                      └───────────────────────────────────┘
```

| Module | Responsibility |
|---|---|
| `SignalEngine` | Single owner of the SPI bus and both chips. Thread-safe API (recursive mutex). Runs sweeps and keying. |
| `Scope` | Captures and processes frames only while someone is watching. Hands finished frames to a callback. |
| `NetManager` | Wi-Fi state machine, captive DNS, mDNS. |
| `WebUI` | HTTP routes, WebSocket protocol, calibration task, autosave, OTA. |
| `Display` | Four T-Display pages in a sprite; button events. |
| `Storage` | NVS blobs for credentials, state, settings, calibration, presets. |

**Ownership rule:** only `SignalEngine` touches the generator hardware. Everyone
else changes settings by copying the state, editing it and calling
`engine.apply()`:

```cpp
GenState g = engine.state();
g.freq[g.fsel] = 10000;
engine.apply(g);
```

`apply()` holds the AD9833 in RESET while it reloads every register, so the
output never shows a half-written state.

### Sweeps and keying

A periodic `esp_timer` only notifies the engine task; the SPI writes happen in
that task.

- **Sweep** (1 kHz step rate): the position in the sweep comes from elapsed
  time, so a late tick doesn't stretch the sweep. Each step writes the next
  frequency into the *idle* register, then flips FSELECT. The switch is
  phase-continuous, with no reset glitch. GPIO17 pulses at the start of each
  pass.
- **Keying** (0.1–5000 symbols/s): FSK flips FSELECT, PSK flips PSELECT. The
  symbol source is either alternating, an explicit `0/1` pattern, or text sent as
  8-bit ASCII (MSB first). GPIO17 follows the symbol.

When a sweep ends or is stopped, `apply()` restores both registers from the
stored settings.

### Persistence

Settings changes are autosaved 3 s after the last change. On boot the settings are
restored, but sweeps and keying are switched off so the generator never starts
doing something unexpected.

## 3. Network state machine

```
BOOT ─► credentials saved? ──yes──► StaConnecting ──joined──► StaRun
              │ no                       │ 15 s timeout          │ lost for 60 s
              ▼                          ▼                       ▼
           ApPortal ◄────────────────────┴───────────────────────┘
              │ user picks a network (POST /api/connect)
              ▼
         ApStaTrying ──joined──► ApStaJoined ──30 s──► StaRun   (credentials saved)
              │ 20 s timeout
              └──► ApPortal (error shown)
```

- The hotspot runs in **AP+STA** mode. The STA side scans and joins while the
  hotspot stays up, so the browser can be told the new LAN address before the
  hotspot closes.
- When the ESP32 joins the router, the hotspot has to move to the router's
  channel, so phones may drop off it briefly. The portal page therefore polls
  `/api/net` over plain HTTP as well as listening on the WebSocket.
- A DNS server answers every name with 192.168.4.1. Known OS captive-portal
  probe URLs (`/generate_204`, `/hotspot-detect.html`, …) redirect to `/`, so
  phones pop the portal up automatically.
- mDNS advertises `siggen.local` in both modes.
- Holding the left button at power-up for 3 s erases the credentials.

## 4. Browser protocol

The UI (`web/index.html`, `app.js`, `style.css`) is embedded in the firmware with
`board_build.embed_txtfiles`, so there is no filesystem image to upload.

### HTTP

| Route | Purpose |
|---|---|
| `GET /`, `/app.js`, `/style.css` | The UI |
| `GET /api/net` | Network status |
| `GET /api/scan[?start=1]` | Start and/or read a Wi-Fi scan: `{"busy":false,"nets":[{"ssid","rssi","lock"}]}` |
| `POST /api/connect` | Form fields `ssid`, `pass` |
| `POST /api/forget` | Erase credentials, reboot |
| `POST /api/hotspot` | Switch the hotspot on |
| `POST /update` | OTA firmware (multipart upload) |

### WebSocket `/ws`: commands (browser → device)

Each command changes only the fields it includes.

| `cmd` | Fields |
|---|---|
| `get` | — (device replies with `state`) |
| `set` | `f0 f1` Hz · `p0 p1` degrees · `fsel psel` 0/1 · `wave` sine/triangle/square/square2 · `amp` 0-255 · `out` · `slpM slpD` · `trim` ppm · `mod` 0/1/2 · `modRate` · `pattern` · `sweep` 0-3 · `sw0 sw1` Hz · `swT` s · `swLog` |
| `scope` | `rate` · `levelAuto` · `levelMv` · `rising` · `mode` 0 auto/1 normal/2 single · `run` · `ets` |
| `settings` | `probeGain` · `potInvert` |
| `cal` / `calClear` | Run or clear the amplitude calibration |
| `preset` | `action` save/load/delete · `slot` 0-9 · `name` |

### WebSocket `/ws`: messages (device → browser)

- **`{"t":"state", ...}`**: the full settings (`gen`, `cfg`, `scope`, `cal`,
  `presets`, `res`). Sent on connect and after every change, so all open
  browsers stay in step.
- **`{"t":"status", ...}`**: live values: `net`, `bat`, `curF` (the frequency
  being output right now, which follows sweeps and keying), `sweeping`,
  `modulating`, `cal`/`calP`, `heap`, `up`, `scopeRun`. Sent once a second,
  4×/s while sweeping.
- **Binary scope frame**: a 40-byte little-endian header followed by `n` uint16
  values in millivolts at the pin.

| Offset | Type | Field |
|---|---|---|
| 0 | u32 | magic `0x31504353` ("SCP1") |
| 4 | u16 | seq |
| 6 | u16 | n |
| 8 | f32 | sampleRate (effective) |
| 12 | u16 | trigIdx (0xFFFF = none) |
| 14 | u8 | flags: bit0 triggered, bit1 ETS, bit2 single done, bit3 ETS failed |
| 15 | u8 | reserved |
| 16–39 | 6 × f32 | vmin, vmax, mean, rms, freq, duty |
| 40 | u16[n] | samples, mV |

Scope frames are disposable. A frame is dropped rather than queued when a
client's send queue is full or the largest free heap block is less than the
frame size + 16 KB, and `WS_MAX_QUEUED_MESSAGES` is capped at 6 (the library
default of 32 queued ~2 KB frames per client exhausted the heap during sweeps).
A slow phone therefore skips frames instead of crashing the device.

## 5. Scope signal processing

1. **Capture.** The ESP-IDF `adc_continuous` driver (I2S/DMA) samples one ADC1
   channel. Stale DMA data is drained first, so every frame is fresh. Below the
   driver's 20 kHz minimum, the driver runs at 20 kHz or more and groups of
   samples are averaged, which also filters out aliasing.
2. **Real sample rate.** The ESP32 doesn't run its ADC at exactly the requested
   rate. The firmware times the DMA buffer arrivals and smooths the result. All
   time and frequency figures use this measured rate.
3. **Calibration.** A 4096-entry lookup table, built at boot from the chip's
   eFuse calibration, turns raw counts into millivolts.
4. **Measurements** over the full 2000-sample capture: min, max, mean, AC RMS,
   duty (fraction above the mean). Frequency comes from rising crossings of the
   mean, with hysteresis and sub-sample interpolation: (crossings − 1) / time
   between the first and last.
5. **Trigger.** A software edge trigger with hysteresis (arm below level − h,
   fire on crossing level), placed at 10% of the screen. Auto mode free-runs
   when nothing triggers; normal and single wait for a trigger.
6. **Equivalent-time sampling (ETS).** For a steady repeating signal at
   frequency *f*, sample *i* falls at phase frac(i · f/fs) of the waveform.
   Sorting the samples into phase bins rebuilds one period from many cycles,
   even when *f* is far above fs/2. The ratio f/fs is known only roughly (the
   ADC rate is measured, not exact), so it is refined by searching ±0.4% for the
   ratio that minimises the scatter within the bins (three passes, each finer).
   Ratios that leave more than 10% of the bins empty are rejected. The result
   shows two periods on screen.
7. **FFT** (in the browser): Hann window, zero-padded to 1024 points, shown in
   dBV RMS. The three biggest peaks are labelled, with interpolated frequency and
   level.
8. **Peak hold** (in the browser only): the FFT can hold the maximum of every
   bin, or just the three biggest peaks seen. The time view can hold a min/max
   envelope.

## 6. Amplitude calibration

The module's gain against the pot setting isn't linear and varies from board to
board. The calibration plays a 1 kHz sine, steps the pot through
0, 15, … 255, waits for three fresh scope frames at each step, and records
Vpp = 2√2 × RMS (RMS is much less affected by noise than max − min). The 18-point
table is saved in flash. The UI interpolates it to show an estimated Vpp and to
set the amplitude from a target voltage. The probe-gain setting corrects for an
attenuator in front of the scope input.

## 7. Known limits

- Scope accuracy is that of the ESP32 ADC: about 9–10 effective bits and a
  non-linear response near both ends of the range.
- Above roughly 2–3 MHz the AD9833 sine has visible DAC steps unless the module
  filters its output.
- With the module on 5 V, the MCP41010's logic-high threshold (3.5 V) is slightly
  above the ESP32's 3.3 V output.
- The arduino-esp32 core is pinned to 3.3.13: core 4.0 breaks TFT_eSPI and the
  QR code library.
