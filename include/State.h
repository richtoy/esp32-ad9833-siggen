#pragma once
#include <Arduino.h>
#include "config.h"

enum class Wave : uint8_t { Sine = 0, Triangle = 1, Square = 2, SquareDiv2 = 3 };
enum class ModMode : uint8_t { None = 0, FSK = 1, PSK = 2 };
enum class SweepMode : uint8_t { Off = 0, Single = 1, Repeat = 2, UpDown = 3 };

// Plain-old-data so it can be stored as a blob in NVS (presets / autosave)
struct GenState {
  uint32_t version = 2;
  double   freq[2]  = {1000.0, 2000.0};   // FREQ0 / FREQ1 in Hz
  float    phase[2] = {0.0f, 180.0f};     // PHASE0 / PHASE1 in degrees
  uint8_t  fsel = 0, psel = 0;            // active registers
  Wave     wave = Wave::Sine;
  uint8_t  amp = 128;                     // MCP41010 wiper 0..255
  bool     output = true;
  bool     sleepMclk = false;             // SLEEP1  - internal clock off
  bool     sleepDac  = false;             // SLEEP12 - DAC powered down
  float    trimPpm = 0.0f;                // crystal correction

  ModMode  mod = ModMode::None;
  float    modRate = 10.0f;               // symbols per second
  char     pattern[65] = "";              // optional bit pattern ("10110...") or text

  SweepMode sweep = SweepMode::Off;
  double   sweepStart = 100.0, sweepStop = 10000.0;
  float    sweepTime = 5.0f;              // seconds
  bool     sweepLog = false;
};

struct DeviceSettings {
  float probeGain = 1.0f;                 // multiply scope volts (input divider correction)
  bool  potInvert = POT_INVERT_DEFAULT;
};

// Amplitude calibration: pot step -> output Vpp (measured by the scope)
#define CAL_POINTS 18
struct AmpCal {
  bool    valid = false;
  uint8_t step[CAL_POINTS];
  float   vpp[CAL_POINTS];
};
