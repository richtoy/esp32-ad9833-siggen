#pragma once
// ---------------------------------------------------------------------------
//  Pin map and build-time settings  (see wiring sheet in the project docs)
// ---------------------------------------------------------------------------

// Signal generator module (second SPI bus, HSPI).
// Chosen so the module's 6-pin header (CS DAT CLK FSY GND VCC) plugs into the
// breadboard right beside the T-Display's right-hand header pins 33 25 26 27 G 5V.
// If your module's pin order differs, just swap these four numbers.
#define PIN_POT_CS        33   // module pin CS  (MCP41010)
#define PIN_SPI_MOSI      25   // module pin DAT
#define PIN_SPI_SCLK      26   // module pin CLK
#define PIN_AD9833_FSYNC  27   // module pin FSY

// Scope input: GPIO32 = ADC1 channel 4 (must be ADC1 - ADC2 is unusable with Wi-Fi).
// (GPIO36 avoided: the T-Display has a 270 pF capacitor between GPIO36 and 37.)
#define PIN_SCOPE         32
#define SCOPE_ADC_CHANNEL ADC_CHANNEL_4

// Sync / marker output (sweep start pulse, modulation symbol)
#define PIN_SYNC_OUT      17

// T-Display on-board
#define PIN_BTN_A         0    // left button (also BOOT)
#define PIN_BTN_B         35   // right button
#define PIN_BAT_ADC       34   // ADC1 channel 6, 100k/100k divider
#define BAT_ADC_CHANNEL   ADC_CHANNEL_6
#define PIN_BAT_EN        14   // enables the battery divider

// AD9833 master clock (module crystal)
#define AD9833_MCLK_HZ    25000000.0

// Set true if raising the pot value REDUCES the output on your module
#define POT_INVERT_DEFAULT false

// Network
#define HOSTNAME          "siggen"          // -> http://siggen.local
#define AP_SSID_PREFIX    "SigGen-"
#define AP_PASSWORD       "siggen123"       // min 8 characters
#define STA_CONNECT_TIMEOUT_MS 15000
#define AP_DROP_DELAY_MS       30000        // keep hotspot up this long after joining Wi-Fi

// Scope
#define SCOPE_POINTS      1000              // points per displayed frame
#define SCOPE_CAPTURE     2000              // samples captured per frame (for trigger search)
#define SCOPE_ADC_MIN_HZ  20000             // ESP32 continuous-mode lower limit
#define SCOPE_ADC_MAX_HZ  1000000
