#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include "config.h"

enum class NetState : uint8_t { StaConnecting, StaRun, ApPortal, ApStaTrying, ApStaJoined };

// Wi-Fi state machine: saved network -> STA, otherwise hotspot with captive portal.
class NetManager {
 public:
  void begin(bool forceAp = false);
  void loop();                                   // call often from loop()

  void startScan();
  String scanJson();                             // {"busy":bool,"nets":[...]}
  void connect(const String& ssid, const String& pass);
  void forget();                                 // clear creds and reboot into hotspot
  void forceHotspot();

  NetState state() const { return state_; }
  bool apActive() const;
  String apSsid() const { return apSsid_; }
  String apPass() const { return AP_PASS; }
  IPAddress apIp() const { return IPAddress(192, 168, 4, 1); }
  String staSsid() const { return staSsid_; }
  IPAddress staIp() const { return WiFi.localIP(); }
  int rssi() const { return WiFi.RSSI(); }
  int apClients() const { return WiFi.softAPgetStationNum(); }
  String lastError() const { return lastError_; }
  String statusJson();
  const char* stateName() const;

 private:
  void startAp();
  void stopAp();
  void startMdns();
  static constexpr const char* AP_PASS = AP_PASSWORD;

  NetState state_ = NetState::StaConnecting;
  String apSsid_, staSsid_, staPass_, trySsid_, tryPass_, lastError_;
  uint32_t deadline_ = 0, lostSince_ = 0;
  bool dnsRunning_ = false;
};

extern NetManager net;
