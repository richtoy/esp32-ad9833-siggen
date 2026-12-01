/**
 * @file    Scope.cpp
 * @brief   ESP32 ADC "monitor scope": DMA capture, trigger, measurements,
 *          equivalent-time sampling and battery reading.
 *
 * Capture uses the ESP-IDF adc_continuous driver (I2S/DMA on the classic ESP32)
 * on one ADC1 channel. Each frame:
 *   1. drain stale DMA data, then capture SCOPE_CAPTURE fresh samples
 *      (averaging `decim_` raw conversions per sample for slow timebases);
 *   2. measure min/max/mean/RMS, and frequency + duty from mean crossings;
 *   3. find the trigger, cut a SCOPE_POINTS window, convert to millivolts;
 *   4. send a binary frame to the web layer and keep a mini trace for the display.
 *
 * The ESP32's real ADC rate differs from the requested one, so the rate is
 * measured from DMA arrival times and smoothed; all time and frequency figures
 * use the measured rate.
 */
#include "Scope.h"
#include "config.h"
#include "SignalEngine.h"
#include <esp_adc/adc_continuous.h>
#include <esp_adc/adc_oneshot.h>
#include <esp_adc/adc_cali.h>
#include <esp_adc/adc_cali_scheme.h>
#include <esp_timer.h>
#include <math.h>

Scope scope;

/// DMA conversion frame size: 512 bytes = 256 two-byte samples.
static constexpr uint32_t FRAME_BYTES = 512;        // DMA conversion frame (256 samples)
static constexpr int ETS_SAMPLES = 3000;
static constexpr int HYST_RAW = 25;

#define ADC_H ((adc_continuous_handle_t)adc_)
#define CALI_H ((adc_cali_handle_t)cali_)

// Build a raw->millivolt lookup table from the eFuse calibration (line fitting
// on the classic ESP32), so per-sample conversion is a table read.
void Scope::begin(FrameCb cb) {
  cb_ = cb;
  mtx_ = xSemaphoreCreateMutex();

  // Calibration (eFuse Vref, line fitting on the classic ESP32) -> raw to mV lookup table
  adc_cali_line_fitting_config_t cc = {};
  cc.unit_id = ADC_UNIT_1;
  cc.atten = ADC_ATTEN_DB_12;
  cc.bitwidth = ADC_BITWIDTH_12;
  adc_cali_handle_t h = nullptr;
  if (adc_cali_create_scheme_line_fitting(&cc, &h) == ESP_OK) cali_ = h;
  for (int i = 0; i < 4096; i++) {
    int mv = (int)(i * 3300L / 4095);
    if (cali_) adc_cali_raw_to_voltage(CALI_H, i, &mv);
    lut_[i] = (uint16_t)constrain(mv, 0, 3600);
  }

  pinMode(PIN_BAT_EN, OUTPUT);
  digitalWrite(PIN_BAT_EN, LOW);
  xTaskCreatePinnedToCore(taskThunk, "scope", 6144, this, 3, nullptr, 1);
}

ScopeConfig Scope::config() {
  xSemaphoreTake(mtx_, portMAX_DELAY);
  ScopeConfig c = cfg_;
  xSemaphoreGive(mtx_);
  return c;
}
void Scope::setConfig(const ScopeConfig& c) {
  xSemaphoreTake(mtx_, portMAX_DELAY);
  bool rateChange = c.rate != cfg_.rate || c.ets != cfg_.ets;
  cfg_ = c;
  cfg_.rate = constrain(c.rate, (uint32_t)500, (uint32_t)SCOPE_ADC_MAX_HZ);
  if (rateChange) reconfig_ = true;
  xSemaphoreGive(mtx_);
}
ScopeMeas Scope::meas() {
  xSemaphoreTake(mtx_, portMAX_DELAY);
  ScopeMeas m = meas_;
  xSemaphoreGive(mtx_);
  return m;
}
int Scope::miniTrace(float* out, int maxPts) {
  xSemaphoreTake(mtx_, portMAX_DELAY);
  int n = min(miniN_, maxPts);
  memcpy(out, mini_, n * sizeof(float));
  xSemaphoreGive(mtx_);
  return n;
}

// Inverse of the lookup table (binary search): trigger level in mV -> raw counts.
uint16_t Scope::mvToRaw(float mv) {
  int lo = 0, hi = 4095;
  while (lo < hi) {
    int mid = (lo + hi) / 2;
    if (lut_[mid] < mv) lo = mid + 1; else hi = mid;
  }
  return lo;
}

// (Re)create the continuous ADC driver for one channel at the given rate.
bool Scope::startAdc(uint32_t rate) {
  stopAdc();
  adc_continuous_handle_cfg_t hc = {};
  hc.max_store_buf_size = FRAME_BYTES * 8;
  hc.conv_frame_size = FRAME_BYTES;
  adc_continuous_handle_t h = nullptr;
  if (adc_continuous_new_handle(&hc, &h) != ESP_OK) return false;

  adc_digi_pattern_config_t pat = {};
  pat.atten = ADC_ATTEN_DB_12;
  pat.channel = SCOPE_ADC_CHANNEL;
  pat.unit = ADC_UNIT_1;
  pat.bit_width = SOC_ADC_DIGI_MAX_BITWIDTH;

  adc_continuous_config_t c = {};
  c.pattern_num = 1;
  c.adc_pattern = &pat;
  c.sample_freq_hz = rate;
  c.conv_mode = ADC_CONV_SINGLE_UNIT_1;
  c.format = ADC_DIGI_OUTPUT_FORMAT_TYPE1;
  if (adc_continuous_config(h, &c) != ESP_OK || adc_continuous_start(h) != ESP_OK) {
    adc_continuous_deinit(h);
    return false;
  }
  adc_ = h;
  adcRate_ = rate;
  return true;
}

void Scope::stopAdc() {
  if (!adc_) return;
  adc_continuous_stop(ADC_H);
  adc_continuous_deinit(ADC_H);
  adc_ = nullptr;
}

// Rate measurement: the first DMA read only marks the start time; samples from
// later reads divided by the elapsed time give the real conversion rate.
// Collect `count` samples (each the average of `decim` raw conversions).
bool Scope::capture(uint16_t* dst, int count, uint32_t decim, float& rateOut) {
  uint8_t buf[FRAME_BYTES];
  uint32_t got = 0;
  // Drain stale data so the capture is fresh
  while (adc_continuous_read(ADC_H, buf, sizeof(buf), &got, 0) == ESP_OK) {}

  int n = 0;
  uint32_t acc = 0, accN = 0, rawCount = 0, rawAfterFirst = 0;
  int64_t tFirst = 0, tLast = 0;
  int64_t deadline = esp_timer_get_time() + 4000000;   // 4 s max
  while (n < count) {
    if (adc_continuous_read(ADC_H, buf, sizeof(buf), &got, 100) != ESP_OK) {
      if (esp_timer_get_time() > deadline) return false;
      continue;
    }
    int64_t now = esp_timer_get_time();
    uint32_t chunkSamples = 0;
    // Walk the whole DMA chunk even after the capture is full: the rate estimate
    // pairs this chunk's arrival time with ALL of its samples. (Stopping early
    // undercounted the final chunk and read the rate ~3% low.)
    for (uint32_t i = 0; i + 1 < got; i += SOC_ADC_DIGI_RESULT_BYTES) {
      auto* p = (adc_digi_output_data_t*)&buf[i];
      if (p->type1.channel != SCOPE_ADC_CHANNEL) continue;
      chunkSamples++;
      if (n >= count) continue;
      acc += p->type1.data;
      if (++accN >= decim) {
        dst[n++] = (uint16_t)((acc + accN / 2) / accN);
        acc = accN = 0;
      }
    }
    if (rawCount == 0) tFirst = now;
    else { rawAfterFirst += chunkSamples; tLast = now; }
    rawCount += chunkSamples;
  }
  if (tLast > tFirst && rawAfterFirst > 0) {
    float r = rawAfterFirst * 1e6f / (float)(tLast - tFirst);
    // Smooth the measured rate (the ESP32's real ADC rate differs from the requested one)
    measuredRate_ = measuredRate_ <= 0 ? r : measuredRate_ * 0.8f + r * 0.2f;
  }
  rateOut = (measuredRate_ > 0 ? measuredRate_ : adcRate_) / decim;
  return true;
}

// The battery pin is on ADC1 too, and ADC1 can't run one-shot and continuous at
// the same time. So stop the scope driver, take 16 one-shot readings, and ask
// the task to restart the scope driver.
void Scope::readBattery() {
  bool wasRunning = adc_ != nullptr;
  stopAdc();
  adc_oneshot_unit_handle_t u = nullptr;
  adc_oneshot_unit_init_cfg_t ic = {};
  ic.unit_id = ADC_UNIT_1;
  if (adc_oneshot_new_unit(&ic, &u) == ESP_OK) {
    adc_oneshot_chan_cfg_t cc = {};
    cc.atten = ADC_ATTEN_DB_12;
    cc.bitwidth = ADC_BITWIDTH_12;
    adc_oneshot_config_channel(u, BAT_ADC_CHANNEL, &cc);
    digitalWrite(PIN_BAT_EN, HIGH);
    delay(2);
    int sum = 0, raw = 0;
    for (int i = 0; i < 16; i++) { adc_oneshot_read(u, BAT_ADC_CHANNEL, &raw); sum += raw; }
    digitalWrite(PIN_BAT_EN, LOW);
    adc_oneshot_del_unit(u);
    batV_ = lut_[constrain(sum / 16, 0, 4095)] * 2.0f / 1000.0f;   // 100k/100k divider
  }
  if (wasRunning) reconfig_ = true;
}

// Scope task (core 1): runs only while someone is looking (browser, the display's
// scope page, or calibration), so the ADC stays idle otherwise.
void Scope::task() {
  readBattery();
  lastBat_ = millis();
  for (;;) {
    ScopeConfig c = config();
    bool wanted = (streamWanted || displayWanted || forceRun) && (c.run || forceRun);

    if (millis() - lastBat_ > 10000) { readBattery(); lastBat_ = millis(); }
    if (!wanted) { stopAdc(); vTaskDelay(pdMS_TO_TICKS(50)); continue; }

    if (reconfig_ || !adc_) {
      reconfig_ = false;
      uint32_t want = c.ets ? SCOPE_ADC_MAX_HZ : c.rate;
      decim_ = want < SCOPE_ADC_MIN_HZ ? (SCOPE_ADC_MIN_HZ + want - 1) / want : 1;
      uint32_t adcRate = c.ets ? SCOPE_ADC_MAX_HZ : want * decim_;
      measuredRate_ = 0;
      if (!startAdc(adcRate)) { vTaskDelay(pdMS_TO_TICKS(500)); continue; }
    }
    process(c.ets);
    vTaskDelay(pdMS_TO_TICKS(streamWanted ? 50 : 150));
  }
}

// Capture and process one frame (see the file header for the steps).
void Scope::process(bool etsMode) {
  ScopeConfig c = config();
  const int N = SCOPE_POINTS;
  int count = etsMode ? ETS_SAMPLES : SCOPE_CAPTURE;
  float rate = 0;
  if (!capture(raw_, count, etsMode ? 1 : decim_, rate)) return;

  // --- measurements over the whole capture (raw domain, converted at the end) ---
  uint32_t sum = 0; uint16_t mn = 4095, mx = 0;
  for (int i = 0; i < count; i++) { uint16_t v = raw_[i]; sum += v; mn = min(mn, v); mx = max(mx, v); }
  float meanRaw = (float)sum / count;
  double sq = 0; float meanMv = 0;
  for (int i = 0; i < count; i++) meanMv += lut_[raw_[i]];
  meanMv /= count;
  for (int i = 0; i < count; i++) { float d = lut_[raw_[i]] - meanMv; sq += d * d; }
  float rmsMv = sqrt(sq / count);

  // frequency & duty from crossings of the mean (with hysteresis)
  int hyst = max(HYST_RAW, (int)((mx - mn) / 10));
  float firstX = -1, lastX = -1; int crossings = 0, above = 0;
  bool armed = false;
  for (int i = 1; i < count; i++) {
    if (raw_[i] > meanRaw) above++;
    if (raw_[i] < meanRaw - hyst) armed = true;
    if (armed && raw_[i - 1] < meanRaw && raw_[i] >= meanRaw) {
      float x = (i - 1) + (meanRaw - raw_[i - 1]) / (float)max(1, raw_[i] - raw_[i - 1]);
      if (firstX < 0) firstX = x;
      lastX = x; crossings++; armed = false;
    }
  }
  bool bigEnough = (mx - mn) > 3 * HYST_RAW;
  float freq = (bigEnough && crossings >= 2 && lastX > firstX) ? (crossings - 1) * rate / (lastX - firstX) : 0;

  auto* hdr = (ScopeFrameHeader*)frame_;
  uint16_t* out = (uint16_t*)(frame_ + sizeof(ScopeFrameHeader));
  uint8_t flags = 0;
  int trig = -1;
  float frameRate = rate;

  if (etsMode) {
    float fsig = engine.currentFreq();
    static float tmp[1000];
    if (!engine.sweeping() && !engine.modulating() && etsReconstruct(fsig, rate, tmp, N)) {
      for (int i = 0; i < N; i++) out[i] = lut_[constrain((int)(tmp[i] + 0.5f), 0, 4095)];
      frameRate = fsig * (N / 2);                    // two periods across the screen
      trig = N / 10; flags |= 0x03;
      freq = freq > 0 ? freq : 0;                    // aliased value is meaningless in ETS
      freq = fsig;
    } else {
      flags |= 0x08;                                 // ETS failed: fall back to raw view
      for (int i = 0; i < N; i++) out[i] = lut_[raw_[i]];
    }
  } else {
    // --- trigger search ---
    uint16_t level = c.levelAuto ? (uint16_t)((mn + mx) / 2) : mvToRaw(c.levelMv);
    int pre = N / 10;
    bool arm = false;
    for (int i = 1; i < count - N + pre; i++) {
      uint16_t a = raw_[i - 1], b = raw_[i];
      if (c.rising) {
        if (b < level - HYST_RAW) arm = true;
        if (arm && a < level && b >= level && i >= pre) { trig = i; break; }
      } else {
        if (b > level + HYST_RAW) arm = true;
        if (arm && a > level && b <= level && i >= pre) { trig = i; break; }
      }
    }
    if (trig < 0 && c.mode != 0) return;              // normal/single: wait for a trigger
    int start = trig >= 0 ? trig - pre : 0;
    for (int i = 0; i < N; i++) out[i] = lut_[raw_[start + i]];
    if (trig >= 0) { flags |= 0x01; trig = pre; }
    if (trig >= 0 && c.mode == 2) {                   // single shot: stop after this one
      flags |= 0x04;
      xSemaphoreTake(mtx_, portMAX_DELAY); cfg_.run = false; xSemaphoreGive(mtx_);
    }
  }

  hdr->magic = 0x31504353;
  hdr->seq = ++seq_;
  hdr->n = N;
  hdr->sampleRate = frameRate;
  hdr->trigIdx = trig >= 0 ? trig : 0xFFFF;
  hdr->flags = flags;
  hdr->reserved = 0;
  hdr->vmin = lut_[mn] / 1000.0f;
  hdr->vmax = lut_[mx] / 1000.0f;
  hdr->mean = meanMv / 1000.0f;
  hdr->rms = rmsMv / 1000.0f;
  hdr->freq = freq;
  hdr->duty = bigEnough ? (float)above / count : 0;

  xSemaphoreTake(mtx_, portMAX_DELAY);
  meas_.valid = true;
  meas_.vmin = hdr->vmin; meas_.vmax = hdr->vmax; meas_.mean = hdr->mean; meas_.rms = hdr->rms;
  meas_.freq = hdr->freq; meas_.duty = hdr->duty; meas_.rate = frameRate;
  meas_.triggered = flags & 1; meas_.ets = flags & 2; meas_.seq++;
  // mini trace for the TTGO display (scaled 0..1 within min..max)
  float lo = lut_[mn], span = max(1.0f, (float)lut_[mx] - lo);
  miniN_ = 200;
  for (int i = 0; i < 200; i++) mini_[i] = (out[i * N / 200] - lo) / span;
  xSemaphoreGive(mtx_);

  if (streamWanted && cb_) cb_(frame_, sizeof(ScopeFrameHeader) + N * 2);
}

// Equivalent-time sampling: fold samples from many cycles into one period.
// The signal frequency is known (we generate it); the exact ratio f/fs is refined by
// minimising the scatter of the folded waveform.
bool Scope::etsReconstruct(float fsig, float fs, float* out, int n) {
  if (fsig <= 0 || fs <= 0) return false;
  const int B = 64;
  static float bsum[B], bsq[B];
  static int bcnt[B];
  auto metric = [&](double r) -> double {
    memset(bsum, 0, sizeof(bsum)); memset(bsq, 0, sizeof(bsq)); memset(bcnt, 0, sizeof(bcnt));
    for (int i = 0; i < ETS_SAMPLES; i++) {
      double ph = i * r; ph -= floor(ph);
      int b = (int)(ph * B); if (b >= B) b = B - 1;
      float v = raw_[i];
      bsum[b] += v; bsq[b] += v * v; bcnt[b]++;
    }
    int filled = 0; double e = 0;
    for (int b = 0; b < B; b++) if (bcnt[b]) { filled++; e += bsq[b] - bsum[b] * bsum[b] / bcnt[b]; }
    return filled < B * 9 / 10 ? 1e30 : e;
  };
  double r0 = (double)fsig / fs, best = r0, bestE = 1e30;
  double span = r0 * 0.004;
  for (int pass = 0; pass < 3; pass++) {
    double lo = best - span, step = 2 * span / 100;
    for (int k = 0; k <= 100; k++) {
      double r = lo + k * step, e = metric(r);
      if (e < bestE) { bestE = e; best = r; }
    }
    span = step * 2;
  }
  if (bestE >= 1e29) return false;

  // Build one period at n/2 points, then repeat twice
  int P = n / 2;
  static float acc[500]; static int cnt[500];
  memset(acc, 0, sizeof(acc)); memset(cnt, 0, sizeof(cnt));
  for (int i = 0; i < ETS_SAMPLES; i++) {
    double ph = i * best; ph -= floor(ph);
    int b = (int)(ph * P); if (b >= P) b = P - 1;
    acc[b] += raw_[i]; cnt[b]++;
  }
  float per[500];
  for (int b = 0; b < P; b++) per[b] = cnt[b] ? acc[b] / cnt[b] : -1;
  for (int b = 0; b < P; b++) if (per[b] < 0) {             // fill gaps
    int l = b, r = b;
    while (per[(l + P) % P] < 0 && l > b - P) l--;
    while (per[r % P] < 0 && r < b + P) r++;
    float a = per[(l + P) % P], c = per[r % P];
    per[b] = (a >= 0 && c >= 0) ? a + (c - a) * (b - l) / (float)(r - l) : 2048;
  }
  // rotate so a rising mid-level crossing sits at 10% of the screen
  float mn = 4095, mx = 0;
  for (int b = 0; b < P; b++) { mn = min(mn, per[b]); mx = max(mx, per[b]); }
  float mid = (mn + mx) / 2; int x0 = 0;
  for (int b = 0; b < P; b++) if (per[b] < mid && per[(b + 1) % P] >= mid) { x0 = b; break; }
  int shift = x0 - n / 10;
  for (int i = 0; i < n; i++) out[i] = per[(((i + shift) % P) + P) % P];
  return true;
}
