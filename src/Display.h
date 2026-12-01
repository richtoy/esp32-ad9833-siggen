/**
 * @file    Display.h
 * @brief   T-Display (135x240 ST7789) pages and the two buttons.
 *
 * Left button: short = output on/off (or load the selected preset), long = hotspot on.
 * Right button: short = next page (or next preset), long = preset picker.
 */
#pragma once
#include <Arduino.h>


namespace Display {
void begin();                ///< Initialise the screen and buttons
/// Full-screen message used during boot.
void showBootMessage(const char* line1, const char* line2 = "");
void loop();                 ///< Handle buttons and redraw (~5 fps); call from loop()
}
