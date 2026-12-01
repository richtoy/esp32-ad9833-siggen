/**
 * @file    State.h
 * @brief   Data types shared by every module: generator settings, device
 *          settings and the amplitude calibration table.
 *
 * GenState is deliberately plain-old-data (no String or pointers), so it can be
 * written to NVS flash as a single blob for presets and autosave. Increase
 * GenState::version whenever its layout changes; blobs saved with an older
 * layout are then ignored instead of being misread.
 */
#pragma once
#include <Arduino.h>
#include "config.h"

/// AD9833 output waveform.
enum class Wave : uint8_t {
  Sine = 0,        ///< DAC output, sine ROM
  Triangle = 1,    ///< DAC output, MODE bit set
  Square = 2,      ///< Comparator: MSB of the DAC data at fout (OPBITEN + DIV2)
  SquareDiv2 = 3   ///< Comparator: MSB/2, i.e. fout / 2 (OPBITEN only)
};

/// Register keying modes.
enum class ModMode : uint8_t {
  None = 0,  ///< Continuous wave
  FSK = 1,   ///< Switch between FREQ0 and FREQ1
  PSK = 2    ///< Switch between PHASE0 and PHASE1
};

/// Frequency sweep modes.
enum class SweepMode : uint8_t {
  Off = 0,     ///< No sweep
  Single = 1,  ///< One pass start -> stop, then return to the normal settings
  Repeat = 2,  ///< Saw-tooth: start -> stop, jump back, repeat
  UpDown = 3   ///< Triangle: start -> stop -> start, repeat
};

/// Everything the user can set on the generator. Stored as a blob in NVS.
struct GenState {
  uint32_t version = 2;                   ///< Layout version for stored blobs
  double   freq[2]  = {1000.0, 2000.0};   ///< FREQ0 / FREQ1 in Hz
  float    phase[2] = {0.0f, 180.0f};     ///< PHASE0 / PHASE1 in degrees
  uint8_t  fsel = 0;                      ///< Active frequency register (0/1)
  uint8_t  psel = 0;                      ///< Active phase register (0/1)
  Wave     wave = Wave::Sine;             ///< Output waveform
  uint8_t  amp = 128;                     ///< Logical amplitude = MCP41010 wiper 0..255
  bool     output = true;                 ///< false = AD9833 in RESET and pot shut down
  bool     sleepMclk = false;             ///< SLEEP1: internal clock stopped (output freezes)
  bool     sleepDac  = false;             ///< SLEEP12: DAC powered down (square waves only)
  float    trimPpm = 0.0f;                ///< Crystal frequency correction in ppm

  ModMode  mod = ModMode::None;           ///< FSK/PSK keying mode
  float    modRate = 10.0f;               ///< Keying rate in symbols per second
  char     pattern[65] = "";              ///< Empty = alternate; "0101.." = bits; anything else = ASCII text

  SweepMode sweep = SweepMode::Off;       ///< Sweep mode (takes priority over keying)
  double   sweepStart = 100.0;            ///< Sweep start frequency, Hz
  double   sweepStop = 10000.0;           ///< Sweep stop frequency, Hz
  float    sweepTime = 5.0f;              ///< Time for one pass, seconds
  bool     sweepLog = false;              ///< Logarithmic instead of linear sweep
};

/// Per-device settings that are not part of a preset.
struct DeviceSettings {
  float probeGain = 1.0f;                 ///< Multiplies scope voltages (corrects an input divider)
  bool  potInvert = POT_INVERT_DEFAULT;   ///< Higher wiper value reduces the output on this module
};

#define CAL_POINTS 18   ///< Pot steps 0, 15, 30 ... 255

/// Amplitude calibration: pot step -> output Vpp, as measured by the scope.
struct AmpCal {
  bool    valid = false;                  ///< A calibration has been run
  uint8_t step[CAL_POINTS];               ///< Pot wiper values, ascending
  float   vpp[CAL_POINTS];                ///< Measured peak-to-peak volts for each step (sine)
};
