/**
 * @file    Storage.cpp
 * @brief   NVS persistence using the Arduino Preferences library.
 *
 * Namespaces: "net" (Wi-Fi credentials), "gen" (autosaved GenState),
 * "cfg" (DeviceSettings), "cal" (AmpCal), "presets" (keys p0..p9).
 * Structs are stored as raw byte blobs; a blob whose size no longer matches
 * the struct (after a firmware change) is treated as absent.
 */
#include "Storage.h"
#include <Preferences.h>

namespace {
/// A preset as stored in flash: a display name plus the full generator state.
struct PresetBlob {
  char name[24];
  GenState gen;
};

/// Read a struct blob; returns false if missing or the size does not match.
template <typename T>
bool loadBlob(const char* ns, const char* key, T& out) {
  Preferences p;
  if (!p.begin(ns, false)) return false;   // RW: read-only fails (and logs) if ns never written
  bool ok = p.isKey(key) &&   // silent check; getBytesLength logs an error if the key is missing
            p.getBytesLength(key) == sizeof(T) && p.getBytes(key, &out, sizeof(T)) == sizeof(T);
  p.end();
  return ok;
}
template <typename T>
void saveBlob(const char* ns, const char* key, const T& in) {
  Preferences p;
  if (!p.begin(ns, false)) return;
  p.putBytes(key, &in, sizeof(T));
  p.end();
}
String slotKey(int slot) { return String("p") + slot; }
}  // namespace

namespace Storage {

bool loadWifi(String& ssid, String& pass) {
  Preferences p;
  if (!p.begin("net", true)) return false;
  ssid = p.getString("ssid", "");
  pass = p.getString("pass", "");
  p.end();
  return ssid.length() > 0;
}
void saveWifi(const String& ssid, const String& pass) {
  Preferences p;
  p.begin("net", false);
  p.putString("ssid", ssid);
  p.putString("pass", pass);
  p.end();
}
void clearWifi() {
  Preferences p;
  p.begin("net", false);
  p.clear();
  p.end();
}

bool loadGen(GenState& g) {
  GenState tmp;
  if (!loadBlob("gen", "state", tmp) || tmp.version != GenState().version) return false;
  g = tmp;
  return true;
}
void saveGen(const GenState& g) { saveBlob("gen", "state", g); }

bool loadSettings(DeviceSettings& s) { return loadBlob("cfg", "settings", s); }
void saveSettings(const DeviceSettings& s) { saveBlob("cfg", "settings", s); }

bool loadCal(AmpCal& c) { return loadBlob("cal", "amp", c); }
void saveCal(const AmpCal& c) { saveBlob("cal", "amp", c); }

String presetName(int slot) {
  PresetBlob b;
  if (slot < 0 || slot >= PRESET_SLOTS) return "";
  if (!loadBlob("presets", slotKey(slot).c_str(), b)) return "";
  b.name[sizeof(b.name) - 1] = 0;
  return String(b.name);
}
bool savePreset(int slot, const char* name, const GenState& g) {
  if (slot < 0 || slot >= PRESET_SLOTS) return false;
  PresetBlob b;
  memset(&b, 0, sizeof(b));
  strlcpy(b.name, (name && *name) ? name : "Preset", sizeof(b.name));
  b.gen = g;
  saveBlob("presets", slotKey(slot).c_str(), b);
  return true;
}
bool loadPreset(int slot, GenState& g) {
  PresetBlob b;
  if (slot < 0 || slot >= PRESET_SLOTS) return false;
  if (!loadBlob("presets", slotKey(slot).c_str(), b)) return false;
  if (b.gen.version != GenState().version) return false;
  g = b.gen;
  return true;
}
void deletePreset(int slot) {
  Preferences p;
  if (!p.begin("presets", false)) return;
  p.remove(slotKey(slot).c_str());
  p.end();
}

}  // namespace Storage
