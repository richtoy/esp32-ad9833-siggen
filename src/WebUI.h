/**
 * @file    WebUI.h
 * @brief   Web server, captive-portal redirects, WebSocket control and scope
 *          streaming, amplitude calibration and OTA updates.
 */
#pragma once
#include <Arduino.h>


namespace WebUI {
void begin();                ///< Register routes and start the server
void loop();                 ///< Broadcasts, clean-up, autosave; call from loop()
void markStateDirty();       ///< Broadcast the full state soon (after a change made elsewhere)
bool calibrating();          ///< Amplitude calibration is running
int  wsClients();            ///< Connected WebSocket clients
}
