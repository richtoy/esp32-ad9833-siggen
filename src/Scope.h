/**
 * @file    Scope.h
 * @brief   Monitor oscilloscope built on the ESP32's ADC (continuous/DMA mode).
 *
 * Captures the generator output on PIN_SCOPE, triggers, measures and streams
 * frames to the browser. Practical limits: roughly 9-10 effective bits,
 * non-linear; good waveform display to about 20-50 kHz. Equivalent-time
 * sampling (ETS) reconstructs steady repeating waveforms well beyond that,
 * using the known generator frequency.
 *
 * Use the global instance `scope`.
 */
#pragma once
#include <Arduino.h>

/// User-adjustable scope settings.
struct ScopeConfig {
  uint32_t rate = 200000;      ///< Requested sample rate in Hz (sets the timebase: 100 samples/div)
  bool     levelAuto = true;   ///< Trigger at the middle of the signal's range
  float    levelMv = 1650;     ///< Manual trigger level, millivolts at the pin
  bool     rising = true;      ///< Trigger edge
  uint8_t  mode = 0;           ///< 0 auto (free-run if no trigger), 1 normal, 2 single shot
  bool     run = true;         ///< Capturing (false after a single shot completes)
  bool     ets = false;        ///< Equivalent-time sampling
};

/// Measurements from the most recent frame.
struct ScopeMeas {
  bool  valid = false;
  float vmin = 0, vmax = 0;    ///< Extremes, volts at the ADC pin
  float mean = 0;              ///< Average, volts at the pin (the bias point when AC-coupled)
  float rms = 0;               ///< AC RMS about the mean, volts
  float freq = 0;              ///< Measured frequency, Hz (0 if too small or too few cycles)
  float duty = 0;              ///< Fraction of samples above the mean
  float rate = 0;              ///< Effective sample rate of the frame
  bool  triggered = false, ets = false;
  uint32_t seq = 0;            ///< Increments with every frame (calibration waits on it)
};

/**
 * @brief Binary frame sent over the WebSocket (little-endian, 40-byte header).
 *
 * Followed by `n` uint16 sample values in millivolts at the ADC pin.
 */
struct __attribute__((packed)) ScopeFrameHeader {
  uint32_t magic;        ///< 0x31504353 ("SCP1")
  uint16_t seq;          ///< Frame counter
  uint16_t n;            ///< Number of samples that follow
  float    sampleRate;   ///< Effective samples/s (ETS: virtual rate = n/2 per signal period)
  uint16_t trigIdx;      ///< Sample index of the trigger point, 0xFFFF = not triggered
  uint8_t  flags;        ///< bit0 triggered, bit1 ETS, bit2 single shot done, bit3 ETS failed
  uint8_t  reserved;
  float    vmin, vmax, mean, rms, freq, duty;   ///< Same meaning as ScopeMeas
};

class Scope {
 public:
  /// Callback that delivers a finished binary frame (header + samples).
  using FrameCb = void (*)(const uint8_t* data, size_t len);

  /// Build the calibration table and start the scope task.
  void begin(FrameCb cb);

  ScopeConfig config();                    ///< Copy of the settings
  void setConfig(const ScopeConfig& c);    ///< Apply settings (restarts the ADC if the rate or ETS changed)
  ScopeMeas meas();                        ///< Latest measurements

  /// @name Who wants frames — the scope only captures while one of these is set
  ///@{
  volatile bool streamWanted = false;      ///< Set by the web layer while browsers are connected
  volatile bool displayWanted = false;     ///< Set by the display while its scope page is shown
  volatile bool forceRun = false;          ///< Set by calibration
  ///@}

  /// Supply voltage (battery or USB), refreshed every 10 s.
  float batteryVolts() const { return batV_; }

  /// Copy the latest trace (up to 200 points, scaled 0..1) for the T-Display.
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
  volatile bool reconfig_ = true;          ///< ADC driver must be (re)started
  ScopeMeas meas_;
  void* adc_ = nullptr;                    ///< adc_continuous_handle_t
  void* cali_ = nullptr;                   ///< adc_cali_handle_t
  uint32_t adcRate_ = 0;                   ///< Rate requested from the driver
  uint32_t decim_ = 1;                     ///< Raw conversions averaged per sample
  float measuredRate_ = 0;                 ///< Smoothed real ADC rate
  uint16_t lut_[4096];                     ///< Raw count -> millivolts
  uint16_t raw_[3000];                     ///< Capture buffer
  uint8_t  frame_[sizeof(ScopeFrameHeader) + 2 * 1000];
  float    mini_[200];
  int      miniN_ = 0;
  float    batV_ = 0;
  uint32_t lastBat_ = 0;
  uint16_t seq_ = 0;
};

/// The single scope instance.
extern Scope scope;
