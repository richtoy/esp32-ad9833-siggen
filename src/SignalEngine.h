#pragma once
#include <Arduino.h>
#include <SPI.h>
#include "State.h"
#include "AD9833.h"
#include "DigiPot.h"

// Owns the HSPI bus, the AD9833 and the MCP41010.
// All public methods are thread-safe (guarded by a mutex).
// A dedicated task runs sweeps and FSK/PSK keying from an esp_timer tick.
class SignalEngine {
 public:
  void begin();

  GenState state();                       // copy of current settings
  void apply(const GenState& g);          // replace all settings and write hardware
  void setAmplitudeRaw(uint8_t v);        // used by calibration
  void setTestTone(double hz, Wave w);    // used by calibration (temporary)

  void setSettings(const DeviceSettings& s);
  DeviceSettings settings();

  // live info
  bool   sweeping() const { return sweepActive_; }
  bool   modulating() const { return modActive_; }
  double currentFreq() const { return curFreq_; }   // frequency being output now
  double resolution() { return ad_.resolution(); }

  void stopSweep();

 private:
  static void taskThunk(void* p) { static_cast<SignalEngine*>(p)->task(); }
  static void timerCb(void* p);
  void task();
  void writeAll();                 // push gen_ to hardware (call with mutex held)
  uint16_t ctrlWord(bool reset);   // control word from gen_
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
  int64_t sweepT0_ = 0;
  uint8_t pingReg_ = 0;            // register currently output during sweep
  uint32_t modIndex_ = 0;
  uint8_t modSym_ = 0;
};

extern SignalEngine engine;
