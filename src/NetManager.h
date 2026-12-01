/**
 * @file    NetManager.h
 * @brief   Wi-Fi connection management: join the saved network, otherwise run
 *          a hotspot with a captive portal from which a network can be chosen.
 *
 * See NetManager.cpp for the state transitions. Use the global instance `net`.
 */
#pragma once
#include <Arduino.h>
#include <WiFi.h>
#include "config.h"

/// Connection states.
enum class NetState : uint8_t {
  StaConnecting,  ///< Joining the saved network after boot
  StaRun,         ///< Connected to the LAN, hotspot off
  ApPortal,       ///< Hotspot + captive portal, waiting for the user
  ApStaTrying,    ///< Hotspot up, joining the network the user chose
  ApStaJoined     ///< Joined; hotspot kept up briefly so the browser learns the new address
};

class NetManager {
 public:
  /// Start networking. @param forceAp skip the saved network and start the hotspot.
  void begin(bool forceAp = false);
  /// Service DNS and the state machine; call often from loop().
  void loop();

  void startScan();                 ///< Start an asynchronous Wi-Fi scan
  String scanJson();                ///< `{"busy":bool,"nets":[{"ssid","rssi","lock"}]}`, de-duplicated
  /// Join a network chosen in the portal; credentials are saved only if it works.
  void connect(const String& ssid, const String& pass);
  void forget();                    ///< Clear saved credentials and reboot into the hotspot
  void forceHotspot();              ///< Switch the hotspot on (keeps any LAN connection)

  /// @name Status
  ///@{
  NetState state() const { return state_; }
  bool apActive() const;                                     ///< Hotspot is running
  String apSsid() const { return apSsid_; }
  String apPass() const { return AP_PASS; }
  IPAddress apIp() const { return IPAddress(192, 168, 4, 1); }
  String staSsid() const { return staSsid_; }
  IPAddress staIp() const { return WiFi.localIP(); }
  int rssi() const { return WiFi.RSSI(); }
  int apClients() const { return WiFi.softAPgetStationNum(); }
  String lastError() const { return lastError_; }            ///< Last join failure, for the portal
  String statusJson();                                       ///< Status for /api/net and the WebSocket
  const char* stateName() const;                             ///< "connecting", "sta", "ap", "trying", "joined"
  ///@}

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

/// The single network manager instance.
extern NetManager net;
