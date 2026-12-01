/**
 * @file    Storage.h
 * @brief   Flash (NVS) persistence for Wi-Fi credentials, generator state,
 *          device settings, amplitude calibration and 10 named presets.
 *
 * Each call opens its own Preferences handle, so it is safe from any task.
 */
#pragma once
#include <Arduino.h>
#include "State.h"

#define PRESET_SLOTS 10



namespace Storage {
bool loadWifi(String& ssid, String& pass);
void saveWifi(const String& ssid, const String& pass);
void clearWifi();

bool loadGen(GenState& g);
void saveGen(const GenState& g);

bool loadSettings(DeviceSettings& s);
void saveSettings(const DeviceSettings& s);

bool loadCal(AmpCal& c);
void saveCal(const AmpCal& c);

String presetName(int slot);                 // "" if empty
bool savePreset(int slot, const char* name, const GenState& g);
bool loadPreset(int slot, GenState& g);
void deletePreset(int slot);
}  // namespace Storage
