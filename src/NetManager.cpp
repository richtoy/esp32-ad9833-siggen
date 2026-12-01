/**
 * @file    NetManager.cpp
 * @brief   Wi-Fi state machine with captive-portal hotspot fallback.
 *
 * States (see NetState):
 *   StaConnecting -> StaRun            saved network joined
 *   StaConnecting -> ApPortal          no network saved, or join timed out
 *   ApPortal      -> ApStaTrying       user submitted a network from the portal
 *   ApStaTrying   -> ApStaJoined       joined: credentials saved, hotspot kept 30 s
 *   ApStaTrying   -> ApPortal          join failed (error shown in the portal)
 *   ApStaJoined   -> StaRun            hotspot switched off
 *   StaRun        -> ApPortal          saved network lost for 60 s (keeps retrying)
 *
 * In the hotspot states a DNS server answers every name with 192.168.4.1, so
 * phones and laptops open the portal page automatically.
 */
#include "config.h"
#include "NetManager.h"
#include "Storage.h"
#include <DNSServer.h>
#include <ESPmDNS.h>
#include <ArduinoJson.h>

NetManager net;
static DNSServer dns;

// Build the hotspot SSID from the MAC, then try the saved network or go straight
// to the hotspot. forceAp skips the saved network (boot-button reset).
void NetManager::begin(bool forceAp) {
  uint8_t mac[6];
  WiFi.macAddress(mac);
  char buf[32];
  snprintf(buf, sizeof(buf), "%s%02X%02X", AP_SSID_PREFIX, mac[4], mac[5]);
  apSsid_ = buf;

  WiFi.persistent(false);
  WiFi.setHostname(HOSTNAME);
  WiFi.setAutoReconnect(true);

  if (!forceAp && Storage::loadWifi(staSsid_, staPass_)) {
    WiFi.mode(WIFI_STA);
    WiFi.begin(staSsid_.c_str(), staPass_.c_str());
    state_ = NetState::StaConnecting;
    deadline_ = millis() + STA_CONNECT_TIMEOUT_MS;
  } else {
    startAp();
  }
}

// AP+STA mode: the STA side is needed for scanning and for joining while the
// hotspot stays up.
void NetManager::startAp() {
  WiFi.disconnect();
  WiFi.mode(WIFI_AP_STA);                         // STA side is needed for scanning
  WiFi.softAPConfig(apIp(), apIp(), IPAddress(255, 255, 255, 0));
  WiFi.softAP(apSsid_.c_str(), AP_PASS);
  dns.setErrorReplyCode(DNSReplyCode::NoError);
  dns.start(53, "*", apIp());                     // captive portal: every name -> us
  dnsRunning_ = true;
  state_ = NetState::ApPortal;
  startMdns();
}

void NetManager::stopAp() {
  if (dnsRunning_) { dns.stop(); dnsRunning_ = false; }
  WiFi.softAPdisconnect(true);
  WiFi.mode(WIFI_STA);
}

bool NetManager::apActive() const {
  return state_ == NetState::ApPortal || state_ == NetState::ApStaTrying || state_ == NetState::ApStaJoined;
}

void NetManager::startMdns() {
  MDNS.end();
  if (MDNS.begin(HOSTNAME)) MDNS.addService("http", "tcp", 80);
}

// Called from loop(): services captive DNS and advances the state machine.
void NetManager::loop() {
  if (dnsRunning_) dns.processNextRequest();
  uint32_t now = millis();
  wl_status_t st = WiFi.status();

  switch (state_) {
    case NetState::StaConnecting:
      if (st == WL_CONNECTED) { state_ = NetState::StaRun; lostSince_ = 0; startMdns(); }
      else if ((int32_t)(now - deadline_) > 0) { lastError_ = "Could not join " + staSsid_; startAp(); }
      break;

    case NetState::StaRun:
      if (st != WL_CONNECTED) {
        if (!lostSince_) lostSince_ = now;
        else if (now - lostSince_ > 60000) {       // lost for a minute: offer the hotspot again
          lastError_ = "Lost connection to " + staSsid_;
          startAp();
          WiFi.begin(staSsid_.c_str(), staPass_.c_str());   // keep retrying in the background
        }
      } else lostSince_ = 0;
      break;

    case NetState::ApPortal:
      // If saved network comes back while the hotspot is up, return to it
      if (st == WL_CONNECTED && staSsid_.length()) {
        state_ = NetState::ApStaJoined;
        deadline_ = now + AP_DROP_DELAY_MS;
      }
      break;

    case NetState::ApStaTrying:
      if (st == WL_CONNECTED) {
        staSsid_ = trySsid_; staPass_ = tryPass_;
        Storage::saveWifi(staSsid_, staPass_);
        state_ = NetState::ApStaJoined;
        deadline_ = now + AP_DROP_DELAY_MS;       // give the browser time to see the new address
        startMdns();
      } else if ((int32_t)(now - deadline_) > 0) {
        lastError_ = "Could not join " + trySsid_ + " (check password)";
        WiFi.disconnect();
        state_ = NetState::ApPortal;
      }
      break;

    case NetState::ApStaJoined:
      if ((int32_t)(now - deadline_) > 0) {
        stopAp();
        state_ = NetState::StaRun;
        lostSince_ = 0;
        startMdns();
      }
      break;
  }
}

// Asynchronous scan; results are read back with scanJson().
void NetManager::startScan() {
  if (WiFi.scanComplete() == WIFI_SCAN_RUNNING) return;
  WiFi.scanDelete();
  WiFi.scanNetworks(true, false);
}

String NetManager::scanJson() {
  JsonDocument d;
  int n = WiFi.scanComplete();
  d["busy"] = (n == WIFI_SCAN_RUNNING);
  JsonArray arr = d["nets"].to<JsonArray>();
  if (n > 0) {
    // de-duplicate SSIDs, keep the strongest
    for (int i = 0; i < n; i++) {
      String s = WiFi.SSID(i);
      if (!s.length()) continue;
      bool dup = false;
      for (JsonObject o : arr) if (o["ssid"] == s) { dup = true; if (WiFi.RSSI(i) > o["rssi"].as<int>()) o["rssi"] = WiFi.RSSI(i); }
      if (dup) continue;
      JsonObject o = arr.add<JsonObject>();
      o["ssid"] = s;
      o["rssi"] = WiFi.RSSI(i);
      o["lock"] = WiFi.encryptionType(i) != WIFI_AUTH_OPEN;
    }
  }
  String out;
  serializeJson(d, out);
  return out;
}

// Join a network from the portal while keeping the hotspot running, so the
// browser can be told the new address before the hotspot disappears.
void NetManager::connect(const String& ssid, const String& pass) {
  trySsid_ = ssid; tryPass_ = pass;
  lastError_ = "";
  if (!apActive()) startAp();
  WiFi.begin(ssid.c_str(), pass.c_str());
  state_ = NetState::ApStaTrying;
  deadline_ = millis() + 20000;
}

void NetManager::forget() {
  Storage::clearWifi();
  delay(200);
  ESP.restart();
}

void NetManager::forceHotspot() {
  if (!apActive()) startAp();
}

const char* NetManager::stateName() const {
  switch (state_) {
    case NetState::StaConnecting: return "connecting";
    case NetState::StaRun: return "sta";
    case NetState::ApPortal: return "ap";
    case NetState::ApStaTrying: return "trying";
    case NetState::ApStaJoined: return "joined";
  }
  return "?";
}

String NetManager::statusJson() {
  JsonDocument d;
  d["state"] = stateName();
  d["apSsid"] = apSsid_;
  d["apIp"] = apIp().toString();
  d["staSsid"] = staSsid_;
  d["staIp"] = WiFi.status() == WL_CONNECTED ? WiFi.localIP().toString() : "";
  d["rssi"] = WiFi.status() == WL_CONNECTED ? WiFi.RSSI() : 0;
  d["host"] = String(HOSTNAME) + ".local";
  d["error"] = lastError_;
  d["trying"] = trySsid_;
  String out;
  serializeJson(d, out);
  return out;
}
