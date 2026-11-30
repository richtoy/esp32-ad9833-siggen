#pragma once
#include <Arduino.h>

// HTTP server, captive-portal redirects, WebSocket control/streaming, OTA, calibration.
namespace WebUI {
void begin();
void loop();                 // call from loop()
void markStateDirty();       // broadcast full state soon
bool calibrating();
int  wsClients();
}
