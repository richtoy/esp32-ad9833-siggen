/**
 * @file    Display.cpp
 * @brief   T-Display user interface: four pages drawn into a full-screen sprite
 *          (flicker-free, ~5 fps) plus short/long-press handling for both buttons.
 *
 * Pages: Network (addresses + QR code), Signal (frequency, waveform, mode),
 * Scope (mini trace + measurements), System (supply, uptime, heap).
 */
#include "Display.h"
#include "config.h"
#include "NetManager.h"
#include "SignalEngine.h"
#include "Scope.h"
#include "Storage.h"
#include "WebUI.h"
#include <TFT_eSPI.h>
#include <qrcode.h>

namespace {
TFT_eSPI tft;
TFT_eSprite spr(&tft);
enum Page { PG_NET, PG_SIGNAL, PG_SCOPE, PG_SYSTEM, PG_COUNT };
int page = PG_NET;
uint32_t lastDraw = 0;
int presetCursor = -1;

const uint16_t C_BG = TFT_BLACK, C_FG = TFT_WHITE, C_ACC = 0x07FF, C_DIM = 0x7BEF, C_OK = 0x07E0, C_WARN = 0xFD20;

/// Debounced button with short-press (released < 800 ms) and long-press events.
struct Button {
  int pin; bool down = false; uint32_t t0 = 0; bool longFired = false;
  // returns 0 none, 1 short, 2 long
  int poll() {
    bool d = digitalRead(pin) == LOW;
    uint32_t now = millis();
    if (d && !down) { down = true; t0 = now; longFired = false; }
    else if (d && down && !longFired && now - t0 > 800) { longFired = true; return 2; }
    else if (!d && down) { down = false; if (!longFired && now - t0 > 30) return 1; }
    return 0;
  }
};
Button btnA{PIN_BTN_A}, btnB{PIN_BTN_B};

/// Frequency with an auto-selected unit.
String fmtFreq(double f) {
  char b[24];
  if (f >= 1e6) snprintf(b, sizeof(b), "%.6f MHz", f / 1e6);
  else if (f >= 1e3) snprintf(b, sizeof(b), "%.3f kHz", f / 1e3);
  else snprintf(b, sizeof(b), "%.2f Hz", f);
  return b;
}

/// Draw a QR code, picking the smallest version (3..6) that fits the text.
void drawQr(const String& text, int x, int y, int maxPx) {
  QRCode qr;
  static uint8_t buf[256];
  int ver = 3;
  while (ver <= 6 && qrcode_initText(&qr, buf, ver, ECC_LOW, text.c_str()) != 0) ver++;
  if (ver > 6) return;
  int scale = max(1, maxPx / (qr.size + 2));
  int sz = (qr.size + 2) * scale;
  spr.fillRect(x, y, sz, sz, TFT_WHITE);
  for (int yy = 0; yy < qr.size; yy++)
    for (int xx = 0; xx < qr.size; xx++)
      if (qrcode_getModule(&qr, xx, yy)) spr.fillRect(x + (xx + 1) * scale, y + (yy + 1) * scale, scale, scale, TFT_BLACK);
}

void header(const char* title) {
  spr.fillRect(0, 0, 240, 18, 0x18E3);
  spr.setTextColor(C_ACC, 0x18E3);
  spr.setTextFont(2);
  spr.setTextDatum(TL_DATUM);
  spr.drawString(title, 4, 1);
  // page dots
  for (int i = 0; i < PG_COUNT; i++) spr.fillCircle(200 + i * 10, 9, 3, i == page ? C_ACC : C_DIM);
}

// Hotspot: show SSID, password, IP and a Wi-Fi join QR code.
// Station: show the LAN address, mDNS name and a QR code of the URL.
void pageNet() {
  header("Network");
  spr.setTextFont(2);
  spr.setTextColor(C_FG, C_BG);
  NetState s = net.state();
  String qr;
  int y = 24;
  auto line = [&](const String& a, uint16_t col = C_FG) { spr.setTextColor(col, C_BG); spr.drawString(a, 4, y); y += 17; };
  if (net.apActive()) {
    line("Hotspot:", C_DIM);
    line(net.apSsid(), C_ACC);
    line("Pass: " + net.apPass());
    line("http://" + net.apIp().toString(), C_OK);
    if (s == NetState::ApStaTrying) line("Joining Wi-Fi...", C_WARN);
    else if (s == NetState::ApStaJoined) line("LAN " + net.staIp().toString(), C_OK);
    else line(String(net.apClients()) + " connected", C_DIM);
    qr = "WIFI:T:WPA;S:" + net.apSsid() + ";P:" + net.apPass() + ";;";
  } else if (s == NetState::StaConnecting) {
    line("Connecting to", C_DIM);
    line(net.staSsid(), C_ACC);
    line("...", C_WARN);
  } else {
    line("Wi-Fi: " + net.staSsid(), C_DIM);
    line(net.staIp().toString(), C_ACC);
    line(String(HOSTNAME) + ".local", C_OK);
    line("RSSI " + String(net.rssi()) + " dBm", C_DIM);
    line(String(WebUI::wsClients()) + " browser(s)", C_DIM);
    qr = "http://" + net.staIp().toString() + "/";
  }
  if (qr.length()) drawQr(qr, 128, 22, 112);
}

void pageSignal() {
  header("Signal");
  GenState g = engine.state();
  spr.setTextDatum(TL_DATUM);
  spr.setTextFont(4);
  spr.setTextColor(g.output ? C_FG : C_DIM, C_BG);
  spr.drawString(fmtFreq(engine.currentFreq()), 4, 26);
  spr.setTextFont(2);
  const char* wn[] = {"Sine", "Triangle", "Square", "Square /2"};
  spr.setTextColor(C_ACC, C_BG);
  spr.drawString(wn[(int)g.wave], 4, 58);
  spr.setTextColor(C_FG, C_BG);
  spr.drawString(String("Amp ") + g.amp + "/255", 100, 58);
  spr.drawString(String("F") + g.fsel + "  P" + g.psel + "  " + String(g.phase[g.psel], 1) + " deg", 4, 78);
  String badge = !g.output ? "OUTPUT OFF" : engine.sweeping() ? "SWEEP" : engine.modulating() ? (g.mod == ModMode::FSK ? "FSK" : "PSK") : "CW";
  spr.setTextColor(!g.output ? TFT_RED : C_OK, C_BG);
  spr.drawString(badge, 4, 98);
  if (presetCursor >= 0) {
    String n = Storage::presetName(presetCursor);
    spr.setTextColor(C_WARN, C_BG);
    spr.drawString("Preset " + String(presetCursor + 1) + ": " + (n.length() ? n : "(empty)"), 4, 116);
  }
  // waveform icon
  int x0 = 170, y0 = 100, w = 64, h = 26;
  for (int i = 0; i < w - 1; i++) {
    auto f = [&](int x) -> float {
      float p = fmodf(x / 32.0f, 1.0f);
      switch (g.wave) {
        case Wave::Sine: return sinf(p * 6.283f);
        case Wave::Triangle: return p < 0.5f ? 4 * p - 1 : 3 - 4 * p;
        default: return p < 0.5f ? 1 : -1;
      }
    };
    spr.drawLine(x0 + i, y0 - f(i) * h / 2, x0 + i + 1, y0 - f(i + 1) * h / 2, C_ACC);
  }
}

void pageScope() {
  header("Scope");
  ScopeMeas m = scope.meas();
  float tr[200];
  int n = scope.miniTrace(tr, 200);
  int x0 = 20, y0 = 22, w = 200, h = 80;
  spr.drawRect(x0 - 1, y0 - 1, w + 2, h + 2, C_DIM);
  for (int i = 1; i < 4; i++) spr.drawFastHLine(x0, y0 + i * h / 4, w, 0x2104);
  for (int i = 1; i < 10; i++) spr.drawFastVLine(x0 + i * w / 10, y0, h, 0x2104);
  for (int i = 1; i < n; i++)
    spr.drawLine(x0 + i - 1, y0 + h - 1 - tr[i - 1] * (h - 2), x0 + i, y0 + h - 1 - tr[i] * (h - 2), TFT_YELLOW);
  float g = engine.settings().probeGain;
  spr.setTextFont(2);
  spr.setTextColor(C_FG, C_BG);
  spr.drawString(m.valid ? fmtFreq(m.freq) : "no signal", 4, 108);
  spr.drawString(String((m.vmax - m.vmin) * g, 2) + " Vpp", 150, 108);
}

void pageSystem() {
  header("System");
  spr.setTextFont(2);
  spr.setTextColor(C_FG, C_BG);
  int y = 24;
  auto line = [&](const String& s) { spr.drawString(s, 4, y); y += 17; };
  float b = scope.batteryVolts();
  line("Supply: " + String(b, 2) + " V" + (b > 4.3f ? " (USB)" : ""));
  line("Uptime: " + String(millis() / 60000) + " min");
  line("Free heap: " + String(ESP.getFreeHeap() / 1024) + " kB");
  line("DDS res: " + String(engine.resolution(), 4) + " Hz");
  spr.setTextColor(C_DIM, C_BG);
  line("A: output on/off  (hold: hotspot)");
  line("B: next page  (hold: presets)");
}
}  // namespace

namespace Display {

void begin() {
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  pinMode(PIN_BTN_B, INPUT);           // external pull-up on the board
  tft.init();
  tft.setRotation(1);                  // landscape, USB on the right
  tft.fillScreen(C_BG);
  spr.setColorDepth(16);
  spr.createSprite(240, 135);
}

void showBootMessage(const char* l1, const char* l2) {
  tft.fillScreen(C_BG);
  tft.setTextDatum(MC_DATUM);
  tft.setTextColor(C_ACC, C_BG);
  tft.drawString(l1, 120, 55, 4);
  tft.setTextColor(C_FG, C_BG);
  tft.drawString(l2, 120, 90, 2);
}

void loop() {
  int a = btnA.poll(), b = btnB.poll();
  if (a == 1) {
    if (presetCursor >= 0) {           // confirm preset
      GenState g;
      if (Storage::loadPreset(presetCursor, g)) engine.apply(g);
      presetCursor = -1;
    } else {
      GenState g = engine.state();
      g.output = !g.output;
      engine.apply(g);
    }
    WebUI::markStateDirty();
  } else if (a == 2) {
    net.forceHotspot();
    page = PG_NET;
  }
  if (b == 1) {
    if (presetCursor >= 0) presetCursor = (presetCursor + 1) % PRESET_SLOTS;
    else page = (page + 1) % PG_COUNT;
  } else if (b == 2) {
    page = PG_SIGNAL;
    presetCursor = presetCursor >= 0 ? -1 : 0;   // toggle preset picker (A loads)
  }

  scope.displayWanted = (page == PG_SCOPE);
  if (millis() - lastDraw < 200) return;
  lastDraw = millis();
  spr.fillSprite(C_BG);
  switch (page) {
    case PG_NET: pageNet(); break;
    case PG_SIGNAL: pageSignal(); break;
    case PG_SCOPE: pageScope(); break;
    case PG_SYSTEM: pageSystem(); break;
  }
  spr.pushSprite(0, 0);
}

}  // namespace Display
