/**
 * @file    SignalEngine.cpp
 * @brief   Owns the generator hardware and runs sweeps and FSK/PSK keying.
 *
 * Threading: every public method takes a recursive mutex, so the web server
 * task, the display/loop task, the calibration task and the engine's own
 * task can all call in safely. Timed work (sweep steps, keying symbols) is
 * driven by a periodic esp_timer that only notifies the engine task; the SPI
 * writes happen in that task, never in the timer callback.
 */
#include "SignalEngine.h"
#include "config.h"
#include <esp_timer.h>
#include <math.h>

SignalEngine engine;

/// Sweep frequency-update period: 1 ms = 1000 steps per second.
static constexpr uint32_t SWEEP_TICK_US = 1000;   // 1 kHz frequency-update rate

/// RAII helper for the engine's recursive mutex.
struct Lock {
  SemaphoreHandle_t m;
  explicit Lock(SemaphoreHandle_t mm) : m(mm) { xSemaphoreTakeRecursive(m, portMAX_DELAY); }
  ~Lock() { xSemaphoreGiveRecursive(m); }
};

// Start the HSPI bus on the module pins, initialise both chips, and create
// the tick timer and the engine task (core 1, above the web/loop tasks).
void SignalEngine::begin() {
  mtx_ = xSemaphoreCreateRecursiveMutex();
  pinMode(PIN_SYNC_OUT, OUTPUT);
  digitalWrite(PIN_SYNC_OUT, LOW);
  spi_.begin(PIN_SPI_SCLK, -1, PIN_SPI_MOSI, -1);
  ad_.begin(&spi_, PIN_AD9833_FSYNC, AD9833_MCLK_HZ);
  pot_.begin(&spi_, PIN_POT_CS);

  esp_timer_create_args_t a = {};
  a.callback = &SignalEngine::timerCb;
  a.arg = this;
  a.name = "gen";
  esp_timer_create(&a, &timer_);
  xTaskCreatePinnedToCore(taskThunk, "gen", 4096, this, 5, &task_, 1);
}

// esp_timer callback: keep it tiny - just wake the engine task.
void SignalEngine::timerCb(void* p) {
  auto* self = static_cast<SignalEngine*>(p);
  xTaskNotifyGive(self->task_);
}

// Engine task: one sweep or keying step per timer tick.
void SignalEngine::task() {
  for (;;) {
    ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
    Lock l(mtx_);
    if (sweepActive_) sweepTick();
    else if (modActive_) modTick();
  }
}

GenState SignalEngine::state() { Lock l(mtx_); return gen_; }
DeviceSettings SignalEngine::settings() { Lock l(mtx_); return cfg_; }

void SignalEngine::setSettings(const DeviceSettings& s) {
  Lock l(mtx_);
  cfg_ = s;
  writePot();
}

// Build the AD9833 control word from the current settings.
// reset = true forces RESET (used while loading registers).
uint16_t SignalEngine::ctrlWord(bool reset) {
  uint16_t c = AD9833::B28;
  switch (gen_.wave) {
    case Wave::Sine: break;
    case Wave::Triangle: c |= AD9833::MODE; break;
    case Wave::Square: c |= AD9833::OPBITEN | AD9833::DIV2; break;
    case Wave::SquareDiv2: c |= AD9833::OPBITEN; break;
  }
  if (gen_.fsel) c |= AD9833::FSELECT;
  if (gen_.psel) c |= AD9833::PSELECT;
  if (gen_.sleepMclk) c |= AD9833::SLEEP1;
  // SLEEP12 powers the DAC down - only allowed for square waves (sine/triangle need the DAC)
  if (gen_.sleepDac && (gen_.wave == Wave::Square || gen_.wave == Wave::SquareDiv2)) c |= AD9833::SLEEP12;
  if (reset || !gen_.output) c |= AD9833::RESET;
  return c;
}

// Output off -> pot shutdown (wiper to terminal B), otherwise write the
// wiper, honouring the per-module inversion setting.
void SignalEngine::writePot() {
  if (!gen_.output) { pot_.shutdown(); return; }
  uint8_t v = cfg_.potInvert ? 255 - gen_.amp : gen_.amp;
  pot_.write(v);
}

// Push the complete GenState to the hardware. The chip is held in RESET while
// the registers load so no intermediate frequency ever reaches the output.
void SignalEngine::writeAll() {
  ad_.setMclk(AD9833_MCLK_HZ * (1.0 + gen_.trimPpm * 1e-6));
  ad_.setControl(ctrlWord(true));               // hold in reset while loading
  ad_.setFrequency(0, gen_.freq[0]);
  ad_.setFrequency(1, gen_.freq[1]);
  ad_.setPhase(0, gen_.phase[0]);
  ad_.setPhase(1, gen_.phase[1]);
  ad_.setControl(ctrlWord(false));
  writePot();
  curFreq_ = gen_.freq[gen_.fsel];
}

void SignalEngine::startTimer(uint32_t periodUs) {
  esp_timer_stop(timer_);
  esp_timer_start_periodic(timer_, periodUs);
}
void SignalEngine::stopTimer() {
  esp_timer_stop(timer_);
  digitalWrite(PIN_SYNC_OUT, LOW);
}

// Replace all settings. Stops any running sweep/keying, writes the hardware,
// then starts a sweep (priority) or keying if requested.
void SignalEngine::apply(const GenState& g) {
  Lock l(mtx_);
  stopTimer();
  sweepActive_ = false;
  modActive_ = false;
  gen_ = g;
  writeAll();

  if (gen_.sweep != SweepMode::Off && gen_.output && gen_.sweepTime > 0.01f) {
    sweepActive_ = true;
    sweepT0_ = esp_timer_get_time();
    pingReg_ = gen_.fsel;
    digitalWrite(PIN_SYNC_OUT, HIGH);
    startTimer(SWEEP_TICK_US);
  } else if (gen_.mod != ModMode::None && gen_.output && gen_.modRate > 0.0f) {
    modActive_ = true;
    modIndex_ = 0;
    float rate = constrain(gen_.modRate, 0.1f, 5000.0f);
    startTimer((uint32_t)(1e6f / rate));
  }
}

void SignalEngine::stopSweep() {
  Lock l(mtx_);
  gen_.sweep = SweepMode::Off;
  apply(gen_);
}

// One sweep step. Position x (0..1) comes from elapsed time, so the sweep keeps
// its duration even if a tick is late. The next frequency goes into the idle
// register and FSELECT flips to it: the switch is phase-continuous (no glitch).
void SignalEngine::sweepTick() {
  double T = gen_.sweepTime;
  double t = (esp_timer_get_time() - sweepT0_) * 1e-6;
  double x;                                  // 0..1 position in sweep
  if (gen_.sweep == SweepMode::UpDown) {
    double ph = fmod(t, 2 * T) / T;          // 0..2
    x = ph <= 1.0 ? ph : 2.0 - ph;
    digitalWrite(PIN_SYNC_OUT, fmod(t, 2 * T) < 0.002 ? HIGH : LOW);
  } else {
    if (t >= T) {
      if (gen_.sweep == SweepMode::Single) {
        gen_.sweep = SweepMode::Off;
        apply(gen_);                         // restore registers, stop
        return;
      }
      sweepT0_ += (int64_t)(T * 1e6);        // Repeat
      t -= T;
    }
    x = t / T;
    digitalWrite(PIN_SYNC_OUT, t < 0.002 ? HIGH : LOW);
  }
  double a = max(gen_.sweepStart, 0.01), b = max(gen_.sweepStop, 0.01);
  double f = gen_.sweepLog ? a * pow(b / a, x) : a + (b - a) * x;
  // Glitch-free: load the idle register, then switch to it
  uint8_t next = pingReg_ ^ 1;
  ad_.setFrequency(next, f);
  uint8_t saved = gen_.fsel;
  gen_.fsel = next;
  ad_.setControl(ctrlWord(false));
  gen_.fsel = saved;                         // stored settings stay as the user set them
  pingReg_ = next;
  curFreq_ = f;
}

// One keying symbol: choose 0/1 from the pattern (alternating, explicit bits, or
// text sent as 8-bit ASCII MSB-first), then flip FSELECT (FSK) or PSELECT (PSK).
// The stored fsel/psel are restored so the user's settings are unchanged.
void SignalEngine::modTick() {
  // Symbol source: explicit '0'/'1' pattern, text (sent as 8-bit ASCII, MSB first), or alternate
  const char* p = gen_.pattern;
  size_t len = strlen(p);
  bool bitsOnly = len > 0;
  for (size_t i = 0; i < len; i++) if (p[i] != '0' && p[i] != '1') { bitsOnly = false; break; }

  if (len == 0) modSym_ ^= 1;
  else if (bitsOnly) modSym_ = p[modIndex_ % len] == '1';
  else {
    uint32_t bit = modIndex_ % (len * 8);
    modSym_ = (p[bit / 8] >> (7 - bit % 8)) & 1;
  }
  modIndex_++;

  GenState tmp = gen_;
  if (gen_.mod == ModMode::FSK) gen_.fsel = modSym_;
  else gen_.psel = modSym_;
  ad_.setControl(ctrlWord(false));
  curFreq_ = gen_.freq[gen_.fsel];
  gen_.fsel = tmp.fsel;
  gen_.psel = tmp.psel;
  digitalWrite(PIN_SYNC_OUT, modSym_);
}

// Calibration helper: set the pot without touching anything else.
void SignalEngine::setAmplitudeRaw(uint8_t v) {
  Lock l(mtx_);
  gen_.amp = v;
  writePot();
}

// Calibration helper: plain sine (or other wave) on FREQ0, output on, no sweep/keying.
void SignalEngine::setTestTone(double hz, Wave w) {
  Lock l(mtx_);
  stopTimer();
  sweepActive_ = false;
  modActive_ = false;
  gen_.sweep = SweepMode::Off;
  gen_.mod = ModMode::None;
  gen_.freq[0] = hz;
  gen_.fsel = 0;
  gen_.wave = w;
  gen_.output = true;
  gen_.sleepDac = gen_.sleepMclk = false;
  writeAll();
}
