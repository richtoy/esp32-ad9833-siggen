/**
 * @file    main.cpp
 * @brief   SigGen entry point: boot sequence and the Arduino loop.
 *
 * Boot order matters: the engine starts first so the output is defined before
 * Wi-Fi comes up; settings are restored but sweeps/keying are never resumed
 * automatically.
 */

#include <Arduino.h>
#include "config.h"
#include "State.h"
#include "Storage.h"
#include "SignalEngine.h"
#include "Scope.h"
#include "NetManager.h"
#include "WebUI.h"
#include "Display.h"

void webSendScopeFrame(const uint8_t* data, size_t len);   // in WebUI.cpp

void setup() {
  Serial.begin(115200);
  Display::begin();

  // Hold the left button (GPIO0) for 3 s while powering up to forget Wi-Fi
  bool forceAp = false;
  pinMode(PIN_BTN_A, INPUT_PULLUP);
  if (digitalRead(PIN_BTN_A) == LOW) {
    Display::showBootMessage("Keep holding...", "to forget Wi-Fi");
    uint32_t t0 = millis();
    while (digitalRead(PIN_BTN_A) == LOW && millis() - t0 < 3000) delay(10);
    if (millis() - t0 >= 3000) {
      Storage::clearWifi();
      forceAp = true;
      Display::showBootMessage("Wi-Fi forgotten", "starting hotspot");
      while (digitalRead(PIN_BTN_A) == LOW) delay(10);
    }
  } else {
    Display::showBootMessage("SigGen", "starting...");
  }

  engine.begin();
  DeviceSettings s;
  Storage::loadSettings(s);
  engine.setSettings(s);
  GenState g;
  Storage::loadGen(g);                 // keeps defaults if nothing saved
  g.sweep = SweepMode::Off;            // never start sweeping/keying by surprise
  g.mod = ModMode::None;
  engine.apply(g);

  scope.begin(webSendScopeFrame);
  net.begin(forceAp);
  WebUI::begin();
  Serial.printf("SigGen ready. Hotspot %s / %s\n", net.apSsid().c_str(), AP_PASSWORD);
}

void loop() {
  net.loop();
  WebUI::loop();
  Display::loop();
  delay(5);
}
