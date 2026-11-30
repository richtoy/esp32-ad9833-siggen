#pragma once
#include <Arduino.h>

// TTGO T-Display (135x240 ST7789) pages + the two buttons.
namespace Display {
void begin();
void showBootMessage(const char* line1, const char* line2 = "");
void loop();          // call from loop(); handles buttons and redraws ~5 fps
}
