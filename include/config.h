/**
 * @file    config.h
 * @brief   Pin map and build-time settings for SigGen.
 *
 * Everything hardware-specific lives here. The default pins are chosen so that
 * the AD9833/MCP41010 module's 6-pin header (CS DAT CLK FSY GND VCC) plugs into
 * a breadboard directly beside the T-Display's right-hand header pins
 * 33 25 26 27 GND 5V — no jumper wires for power or SPI.
 *
 * If your module's pins are in a different order, swap the four SPI pin numbers.
 * Any output-capable GPIO works: the second SPI bus is routed through the
 * ESP32's GPIO matrix.
 */
#pragma once

// ---------------------------------------------------------------------------
//  Signal generator module (HSPI bus, separate from the display's VSPI bus)
// ---------------------------------------------------------------------------
#define PIN_POT_CS        33   ///< Module pin CS  — MCP41010 chip select (active low)
#define PIN_SPI_MOSI      25   ///< Module pin DAT — shared SPI data to both chips
#define PIN_SPI_SCLK      26   ///< Module pin CLK — shared SPI clock to both chips
#define PIN_AD9833_FSYNC  27   ///< Module pin FSY — AD9833 frame sync / chip select (active low)

// ---------------------------------------------------------------------------
//  Scope input
//  Must be an ADC1 pin: ADC2 cannot be used while Wi-Fi is running.
//  GPIO36 is avoided because the T-Display has a 270 pF capacitor between GPIO36 and 37.
// ---------------------------------------------------------------------------
#define PIN_SCOPE         32              ///< Scope input pin (via the conditioning network)
#define SCOPE_ADC_CHANNEL ADC_CHANNEL_4   ///< GPIO32 = ADC1 channel 4

/// Sync / marker output: pulses at each sweep start, follows the symbol while keying.
#define PIN_SYNC_OUT      17

// ---------------------------------------------------------------------------
//  T-Display on-board hardware
// ---------------------------------------------------------------------------
#define PIN_BTN_A         0               ///< Left button (also the BOOT strap), active low
#define PIN_BTN_B         35              ///< Right button, active low, external pull-up
#define PIN_BAT_ADC       34              ///< Battery/USB voltage via a 100k/100k divider
#define BAT_ADC_CHANNEL   ADC_CHANNEL_6   ///< GPIO34 = ADC1 channel 6
#define PIN_BAT_EN        14              ///< Drive high to enable the battery divider

// ---------------------------------------------------------------------------
//  Signal chain
// ---------------------------------------------------------------------------
#define AD9833_MCLK_HZ    25000000.0      ///< Module crystal oscillator frequency
#define POT_INVERT_DEFAULT false          ///< true if a higher pot value REDUCES the output on your module

// ---------------------------------------------------------------------------
//  Network
// ---------------------------------------------------------------------------
#define HOSTNAME          "siggen"        ///< mDNS name -> http://siggen.local
#define AP_SSID_PREFIX    "SigGen-"       ///< Hotspot SSID = prefix + last 4 hex digits of the MAC
#define AP_PASSWORD       "siggen123"     ///< Hotspot WPA2 password (minimum 8 characters)
#define STA_CONNECT_TIMEOUT_MS 15000      ///< Give up on the saved network after this long at boot
#define AP_DROP_DELAY_MS       30000      ///< Keep the hotspot up this long after joining Wi-Fi

// ---------------------------------------------------------------------------
//  Scope
// ---------------------------------------------------------------------------
#define SCOPE_POINTS      1000            ///< Points per displayed frame (10 divisions x 100)
#define SCOPE_CAPTURE     2000            ///< Samples captured per frame (extra room for the trigger search)
#define SCOPE_ADC_MIN_HZ  20000           ///< ESP32 continuous-mode lower limit; slower rates are decimated
#define SCOPE_ADC_MAX_HZ  1000000         ///< Highest requested ADC rate (the real rate is measured)
