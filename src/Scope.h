#pragma once
#include <Arduino.h>

struct ScopeConfig {
  uint32_t rate = 200000;      // requested sample rate, Hz
  bool     levelAuto = true;   // trigger at mid-level of the signal
  float    levelMv = 1650;     // manual trigger level (mV at the pin)
  bool     rising = true;
  uint8_t  mode = 0;           // 0 auto, 1 normal, 2 single
  bool     run = true;
  bool     ets = false;        // equivalent-time sampling
};

struct ScopeMeas {
  bool  valid = false;
  float vmin = 0, vmax = 0, mean = 0, rms = 0;   // volts at the ADC pin
  float freq = 0, duty = 0;
  float rate = 0;                                 // effective sample rate of last frame
  bool  triggered = false, ets = false;
  uint32_t seq = 0;
};

// Binary frame sent over the WebSocket (little-endian)
struct __attribute__((packed)) ScopeFrameHeader {
  uint32_t magic;        // 'SCP1'
  uint16_t seq;
  uint16_t n;
  float    sampleRate;   // effective Hz (ETS: virtual rate)
  uint16_t trigIdx;      // 0xFFFF = not triggered
  uint8_t  flags;        // bit0 triggered, bit1 ETS, bit2 single done, bit3 ETS failed
  uint8_t  reserved;
  float    vmin, vmax, mean, rms, freq, duty;
  // followed by uint16_t millivolts[n]
};

class Scope {
 public:
  using FrameCb = void (*)(const uint8_t* data, size_t len);
  void begin(FrameCb cb);

  ScopeConfig config();
  void setConfig(const ScopeConfig& c);
  ScopeMeas meas();

  volatile bool streamWanted = false;   // set by web layer (clients connected)
  volatile bool displayWanted = false;  // set by display (scope page visible)
  volatile bool forceRun = false;       // set by calibration

  float batteryVolts() const { return batV_; }
  // Copy of the latest trace, scaled 0..1, for the TTGO display
  int miniTrace(float* out, int maxPts);

 private:
  static void taskThunk(void* p) { static_cast<Scope*>(p)->task(); }
  void task();
  bool startAdc(uint32_t rate);
  void stopAdc();
  bool capture(uint16_t* dst, int count, uint32_t decim, float& rateOut);
  void readBattery();
  void process(bool etsMode);
  bool etsReconstruct(float fsig, float fs, float* out, int n);
  uint16_t mvToRaw(float mv);

  FrameCb cb_ = nullptr;
  SemaphoreHandle_t mtx_ = nullptr;
  ScopeConfig cfg_;
  volatile bool reconfig_ = true;
  ScopeMeas meas_;
  void* adc_ = nullptr;                 // adc_continuous_handle_t
  void* cali_ = nullptr;                // adc_cali_handle_t
  uint32_t adcRate_ = 0, decim_ = 1;
  float measuredRate_ = 0;
  uint16_t lut_[4096];                  // raw -> mV
  uint16_t raw_[3000];
  uint8_t  frame_[sizeof(ScopeFrameHeader) + 2 * 1000];
  float    mini_[200];
  int      miniN_ = 0;
  float    batV_ = 0;
  uint32_t lastBat_ = 0;
  uint16_t seq_ = 0;
};

extern Scope scope;
