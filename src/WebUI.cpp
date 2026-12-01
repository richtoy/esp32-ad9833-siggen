/**
 * @file    WebUI.cpp
 * @brief   Web server: static UI, captive-portal redirects, Wi-Fi setup API,
 *          WebSocket control and scope streaming, amplitude calibration, OTA.
 *
 * HTTP routes
 *   GET  /, /app.js, /style.css   embedded UI (from web/, see platformio.ini)
 *   GET  /api/net                 network status JSON
 *   GET  /api/scan[?start=1]      start and/or read a Wi-Fi scan
 *   POST /api/connect             form fields ssid, pass
 *   POST /api/forget              clear Wi-Fi credentials and reboot
 *   POST /api/hotspot             switch the hotspot on
 *   POST /update                  OTA firmware upload (multipart)
 *   (OS captive-portal probe URLs redirect to /)
 *
 * WebSocket /ws
 *   browser -> device  JSON commands: get, set, scope, settings, cal, calClear, preset
 *   device -> browser  JSON "state" (full settings, on change) and "status"
 *                      (live values, 1-4 Hz), plus binary scope frames
 *                      (ScopeFrameHeader + uint16 millivolts).
 * See docs/OVERVIEW.md for the field lists.
 */
#include "WebUI.h"
#include "config.h"
#include "NetManager.h"
#include "SignalEngine.h"
#include "Scope.h"
#include "Storage.h"
#include <ESPAsyncWebServer.h>
#include <ArduinoJson.h>
#include <Update.h>

// Web files embedded by board_build.embed_txtfiles (null-terminated)
extern const char index_html[] asm("_binary_web_index_html_start");
extern const char app_js[] asm("_binary_web_app_js_start");
extern const char style_css[] asm("_binary_web_style_css_start");

namespace {
AsyncWebServer server(80);
AsyncWebSocket ws("/ws");

volatile bool stateDirty = true;
volatile bool genDirty = false;      // autosave pending
uint32_t genDirtyAt = 0;
volatile bool calRunning = false;
volatile int calProgress = 0;
volatile bool rebootAt = false;
uint32_t rebootTime = 0;
AmpCal cal;

const char* waveName(Wave w) {
  switch (w) { case Wave::Sine: return "sine"; case Wave::Triangle: return "triangle";
               case Wave::Square: return "square"; case Wave::SquareDiv2: return "square2"; }
  return "sine";
}
Wave waveFrom(const char* s) {
  if (!strcmp(s, "triangle")) return Wave::Triangle;
  if (!strcmp(s, "square")) return Wave::Square;
  if (!strcmp(s, "square2")) return Wave::SquareDiv2;
  return Wave::Sine;
}

void sendStatic(AsyncWebServerRequest* r, const char* type, const char* data) {
  AsyncWebServerResponse* res = r->beginResponse(200, type, (const uint8_t*)data, strlen(data));
  res->addHeader("Cache-Control", "no-cache");
  r->send(res);
}

// Full settings snapshot, sent on connect and after every change.
String stateJson() {
  JsonDocument d;
  d["t"] = "state";
  GenState g = engine.state();
  JsonObject j = d["gen"].to<JsonObject>();
  j["f0"] = g.freq[0]; j["f1"] = g.freq[1];
  j["p0"] = g.phase[0]; j["p1"] = g.phase[1];
  j["fsel"] = g.fsel; j["psel"] = g.psel;
  j["wave"] = waveName(g.wave);
  j["amp"] = g.amp; j["out"] = g.output;
  j["slpM"] = g.sleepMclk; j["slpD"] = g.sleepDac;
  j["trim"] = g.trimPpm;
  j["mod"] = (int)g.mod; j["modRate"] = g.modRate; j["pattern"] = g.pattern;
  j["sweep"] = (int)g.sweep; j["sw0"] = g.sweepStart; j["sw1"] = g.sweepStop;
  j["swT"] = g.sweepTime; j["swLog"] = g.sweepLog;

  DeviceSettings s = engine.settings();
  JsonObject c = d["cfg"].to<JsonObject>();
  c["probeGain"] = s.probeGain; c["potInvert"] = s.potInvert;

  ScopeConfig sc = scope.config();
  JsonObject o = d["scope"].to<JsonObject>();
  o["rate"] = sc.rate; o["levelAuto"] = sc.levelAuto; o["levelMv"] = sc.levelMv;
  o["rising"] = sc.rising; o["mode"] = sc.mode; o["run"] = sc.run; o["ets"] = sc.ets;

  JsonObject k = d["cal"].to<JsonObject>();
  k["valid"] = cal.valid;
  if (cal.valid) {
    JsonArray st = k["step"].to<JsonArray>(), vp = k["vpp"].to<JsonArray>();
    for (int i = 0; i < CAL_POINTS; i++) { st.add(cal.step[i]); vp.add(cal.vpp[i]); }
  }
  JsonArray p = d["presets"].to<JsonArray>();
  for (int i = 0; i < PRESET_SLOTS; i++) p.add(Storage::presetName(i));
  d["res"] = engine.resolution();
  String out;
  serializeJson(d, out);
  return out;
}

// Live values: network, supply voltage, current output frequency, calibration progress.
String statusJson() {
  JsonDocument d;
  d["t"] = "status";
  d["net"] = serialized(net.statusJson());
  d["bat"] = scope.batteryVolts();
  d["curF"] = engine.currentFreq();
  d["sweeping"] = engine.sweeping();
  d["modulating"] = engine.modulating();
  d["cal"] = calRunning;
  d["calP"] = calProgress;
  d["heap"] = ESP.getFreeHeap();
  d["up"] = millis() / 1000;
  ScopeConfig sc = scope.config();
  d["scopeRun"] = sc.run;
  String out;
  serializeJson(d, out);
  return out;
}

// Amplitude calibration task: play a 1 kHz sine, step the pot through 18 values,
// wait for 3 fresh scope frames at each, and record Vpp = 2*sqrt(2)*RMS
// (RMS is far less noise-sensitive than max-min). Restores everything afterwards.
void calTask(void*) {
  calRunning = true;
  calProgress = 0;
  GenState saved = engine.state();
  ScopeConfig sc = scope.config();
  ScopeConfig t = sc;
  t.rate = 50000; t.ets = false; t.mode = 0; t.run = true; t.levelAuto = true;
  scope.setConfig(t);
  scope.forceRun = true;
  engine.setTestTone(1000, Wave::Sine);
  float gain = engine.settings().probeGain;

  AmpCal c;
  for (int i = 0; i < CAL_POINTS; i++) {
    uint8_t step = i * 15;                     // 0..255
    engine.setAmplitudeRaw(step);
    uint32_t seq0 = scope.meas().seq;
    uint32_t t0 = millis();
    while (scope.meas().seq < seq0 + 3 && millis() - t0 < 4000) vTaskDelay(pdMS_TO_TICKS(20));
    ScopeMeas m = scope.meas();
    c.step[i] = step;
    c.vpp[i] = m.rms * 2.0f * 1.41421356f * gain;   // sine: Vpp = 2*sqrt(2)*RMS
    calProgress = (i + 1) * 100 / CAL_POINTS;
  }
  c.valid = true;
  cal = c;
  Storage::saveCal(cal);
  scope.setConfig(sc);
  scope.forceRun = false;
  engine.apply(saved);
  calRunning = false;
  stateDirty = true;
  vTaskDelete(nullptr);
}

template <typename T>
void maybe(JsonVariantConst v, T& dst) { if (!v.isNull()) dst = v.as<T>(); }

// Apply one WebSocket command. Only the fields present in the message change.
void handleCommand(JsonDocument& d) {
  const char* cmd = d["cmd"] | "";
  if (!strcmp(cmd, "get")) { stateDirty = true; return; }
  if (calRunning) return;                     // ignore changes during calibration

  if (!strcmp(cmd, "set")) {
    GenState g = engine.state();
    maybe(d["f0"], g.freq[0]); maybe(d["f1"], g.freq[1]);
    maybe(d["p0"], g.phase[0]); maybe(d["p1"], g.phase[1]);
    maybe(d["fsel"], g.fsel); maybe(d["psel"], g.psel);
    if (d["wave"].is<const char*>()) g.wave = waveFrom(d["wave"]);
    maybe(d["amp"], g.amp); maybe(d["out"], g.output);
    maybe(d["slpM"], g.sleepMclk); maybe(d["slpD"], g.sleepDac);
    maybe(d["trim"], g.trimPpm);
    if (!d["mod"].isNull()) g.mod = (ModMode)(d["mod"].as<int>());
    maybe(d["modRate"], g.modRate);
    if (d["pattern"].is<const char*>()) strlcpy(g.pattern, d["pattern"], sizeof(g.pattern));
    if (!d["sweep"].isNull()) g.sweep = (SweepMode)(d["sweep"].as<int>());
    maybe(d["sw0"], g.sweepStart); maybe(d["sw1"], g.sweepStop);
    maybe(d["swT"], g.sweepTime); maybe(d["swLog"], g.sweepLog);
    for (int i = 0; i < 2; i++) g.freq[i] = constrain(g.freq[i], 0.0, 12500000.0);
    g.fsel &= 1; g.psel &= 1;
    if (g.sweep != SweepMode::Off) g.mod = ModMode::None;   // one at a time
    engine.apply(g);
    genDirty = true; genDirtyAt = millis();
  } else if (!strcmp(cmd, "scope")) {
    ScopeConfig c = scope.config();
    maybe(d["rate"], c.rate); maybe(d["levelAuto"], c.levelAuto); maybe(d["levelMv"], c.levelMv);
    maybe(d["rising"], c.rising); maybe(d["mode"], c.mode); maybe(d["run"], c.run); maybe(d["ets"], c.ets);
    scope.setConfig(c);
  } else if (!strcmp(cmd, "settings")) {
    DeviceSettings s = engine.settings();
    maybe(d["probeGain"], s.probeGain); maybe(d["potInvert"], s.potInvert);
    if (s.probeGain <= 0) s.probeGain = 1;
    engine.setSettings(s);
    Storage::saveSettings(s);
  } else if (!strcmp(cmd, "cal")) {
    xTaskCreatePinnedToCore(calTask, "cal", 4096, nullptr, 2, nullptr, 1);
  } else if (!strcmp(cmd, "calClear")) {
    cal = AmpCal();
    Storage::saveCal(cal);
  } else if (!strcmp(cmd, "preset")) {
    int slot = d["slot"] | -1;
    const char* action = d["action"] | "";
    if (!strcmp(action, "save")) Storage::savePreset(slot, d["name"] | "Preset", engine.state());
    else if (!strcmp(action, "delete")) Storage::deletePreset(slot);
    else if (!strcmp(action, "load")) {
      GenState g;
      if (Storage::loadPreset(slot, g)) { engine.apply(g); genDirty = true; genDirtyAt = millis(); }
    }
  }
  stateDirty = true;
}

void onWs(AsyncWebSocket*, AsyncWebSocketClient* client, AwsEventType type, void* arg, uint8_t* data, size_t len) {
  if (type == WS_EVT_CONNECT) {
    stateDirty = true;
  } else if (type == WS_EVT_DATA) {
    auto* info = (AwsFrameInfo*)arg;
    if (info->final && info->index == 0 && info->len == len && info->opcode == WS_TEXT) {
      JsonDocument d;
      if (deserializeJson(d, data, len) == DeserializationError::Ok) handleCommand(d);
    }
  }
}

// True when the browser asked for some other host name: a captive-portal probe
// or an arbitrary site typed while on the hotspot.
bool isCaptiveHost(AsyncWebServerRequest* r) {
  String h = r->host();
  return !(h == net.apIp().toString() || h.startsWith(HOSTNAME) || h == WiFi.localIP().toString());
}

void redirectHome(AsyncWebServerRequest* r) {
  r->redirect(String("http://") + net.apIp().toString() + "/");
}
}  // namespace

namespace WebUI {

void begin() {
  Storage::loadCal(cal);

  server.on("/", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (net.apActive() && isCaptiveHost(r)) return redirectHome(r);
    sendStatic(r, "text/html", index_html);
  });
  server.on("/app.js", HTTP_GET, [](AsyncWebServerRequest* r) { sendStatic(r, "application/javascript", app_js); });
  server.on("/style.css", HTTP_GET, [](AsyncWebServerRequest* r) { sendStatic(r, "text/css", style_css); });

  // OS captive-portal probes -> our page
  for (const char* p : {"/generate_204", "/gen_204", "/hotspot-detect.html", "/library/test/success.html",
                        "/ncsi.txt", "/connecttest.txt", "/redirect", "/fwlink", "/canonical.html"})
    server.on(p, HTTP_ANY, [](AsyncWebServerRequest* r) { redirectHome(r); });

  server.on("/api/net", HTTP_GET, [](AsyncWebServerRequest* r) { r->send(200, "application/json", net.statusJson()); });
  server.on("/api/scan", HTTP_GET, [](AsyncWebServerRequest* r) {
    if (r->hasParam("start")) net.startScan();
    r->send(200, "application/json", net.scanJson());
  });
  server.on("/api/connect", HTTP_POST, [](AsyncWebServerRequest* r) {
    if (!r->hasParam("ssid", true)) return r->send(400, "text/plain", "ssid missing");
    String ssid = r->getParam("ssid", true)->value();
    String pass = r->hasParam("pass", true) ? r->getParam("pass", true)->value() : "";
    net.connect(ssid, pass);
    r->send(200, "application/json", "{\"ok\":true}");
  });
  server.on("/api/forget", HTTP_POST, [](AsyncWebServerRequest* r) {
    r->send(200, "application/json", "{\"ok\":true}");
    Storage::clearWifi();
    rebootAt = true; rebootTime = millis() + 1000;
  });
  server.on("/api/hotspot", HTTP_POST, [](AsyncWebServerRequest* r) {
    net.forceHotspot();
    r->send(200, "application/json", "{\"ok\":true}");
  });

  // OTA firmware upload (.bin from PlatformIO: .pio/build/tdisplay/firmware.bin)
  server.on("/update", HTTP_POST,
    [](AsyncWebServerRequest* r) {
      bool ok = !Update.hasError();
      r->send(200, "text/plain", ok ? "Update OK - rebooting" : "Update FAILED");
      if (ok) { rebootAt = true; rebootTime = millis() + 1500; }
    },
    [](AsyncWebServerRequest*, const String&, size_t index, uint8_t* data, size_t len, bool final) {
      if (index == 0) Update.begin(UPDATE_SIZE_UNKNOWN);
      if (Update.isRunning()) Update.write(data, len);
      if (final) Update.end(true);
    });

  server.onNotFound([](AsyncWebServerRequest* r) {
    if (net.apActive() && isCaptiveHost(r)) return redirectHome(r);
    r->send(404, "text/plain", "Not found");
  });

  ws.onEvent(onWs);
  server.addHandler(&ws);
  server.begin();
}

// Called from loop(): broadcasts, client clean-up, debounced autosave (3 s) and
// delayed reboots requested by the API.
void loop() {
  static uint32_t lastStatus = 0, lastClean = 0;
  uint32_t now = millis();
  scope.streamWanted = ws.count() > 0;

  if (stateDirty) { stateDirty = false; ws.textAll(stateJson()); }
  if (now - lastStatus > 1000 || (engine.sweeping() && now - lastStatus > 250) ||
      (calRunning && now - lastStatus > 300)) {
    lastStatus = now;
    if (ws.count()) ws.textAll(statusJson());
  }
  if (now - lastClean > 2000) { lastClean = now; ws.cleanupClients(); }
  if (genDirty && now - genDirtyAt > 3000) { genDirty = false; Storage::saveGen(engine.state()); }
  if (rebootAt && (int32_t)(now - rebootTime) > 0) ESP.restart();
}

void markStateDirty() { stateDirty = true; }
bool calibrating() { return calRunning; }
int wsClients() { return ws.count(); }

}  // namespace WebUI

// Called by the scope task with a finished binary frame
// Frames are disposable: drop one rather than let a slow browser queue them until the heap runs out.
void webSendScopeFrame(const uint8_t* data, size_t len) {
  if (!ws.count() || !ws.availableForWriteAll()) return;
  if (heap_caps_get_largest_free_block(MALLOC_CAP_8BIT) < len + 16384) return;
  ws.binaryAll(data, len);
}
