/**
 * @file    SignalEngine.h
 * @brief   The generator core: owns the HSPI bus, the AD9833 and the MCP41010,
 *          and runs sweeps and FSK/PSK keying.
 *
 * All public methods are thread-safe (guarded by a recursive mutex), so the
 * web server, the display/buttons and the calibration task can all call them.
 * Use the global instance `engine`.
 */
#pragma once
#include <Arduino.h>
#include <SPI.h>
#include "State.h"
#include "AD9833.h"
#include "DigiPot.h"

class SignalEngine {
 public:
  /// Start the SPI bus and both chips, create the tick timer and the engine task.
  void begin();

  /// Copy of the current settings.
  GenState state();

  /**
   * @brief Replace all settings and write them to the hardware.
   *
   * Stops any running sweep or keying first. If @p g asks for a sweep it starts
   * one (sweeps take priority over keying); otherwise it starts keying if asked.
   */
  void apply(const GenState& g);

  /// Set the pot directly (used by calibration). Respects output-off and inversion.
  void setAmplitudeRaw(uint8_t v);

  /// Play a plain tone on FREQ0 with the output on and no sweep/keying (used by calibration).
  void setTestTone(double hz, Wave w);

  /// Replace the device settings (probe gain, pot inversion) and rewrite the pot.
  void setSettings(const DeviceSettings& s);
  /// Copy of the device settings.
  DeviceSettings settings();

  /// @name Live information (safe to read from any task)
  ///@{
  bool   sweeping() const { return sweepActive_; }       ///< A sweep is running
  bool   modulating() const { return modActive_; }       ///< FSK/PSK keying is running
  double currentFreq() const { return curFreq_; }        ///< Frequency being output right now, Hz
  double resolution() { return ad_.resolution(); }       ///< Frequency step, Hz
  ///@}

  /// Stop a sweep and return to the normal register settings.
  void stopSweep();

 private:
  static void taskThunk(void* p) { static_cast<SignalEngine*>(p)->task(); }
  static void timerCb(void* p);
  void task();
  void writeAll();                 ///< Push gen_ to the hardware (mutex held)
  uint16_t ctrlWord(bool reset);   ///< Control word from gen_
  void startTimer(uint32_t periodUs);
  void stopTimer();
  void sweepTick();
  void modTick();
  void writePot();

  SPIClass spi_{HSPI};
  AD9833 ad_;
  DigiPot pot_;
  GenState gen_;
  DeviceSettings cfg_;
  SemaphoreHandle_t mtx_ = nullptr;
  TaskHandle_t task_ = nullptr;
  esp_timer_handle_t timer_ = nullptr;

  volatile bool sweepActive_ = false, modActive_ = false;
  volatile double curFreq_ = 0;
  int64_t sweepT0_ = 0;            ///< Sweep start time (esp_timer microseconds)
  uint8_t pingReg_ = 0;            ///< Frequency register currently output during a sweep
  uint32_t modIndex_ = 0;          ///< Symbol counter for keying patterns
  uint8_t modSym_ = 0;             ///< Current keying symbol (0/1)
};

/// The single generator instance.
extern SignalEngine engine;
