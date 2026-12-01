/**
 * @file    DigiPot.h
 * @brief   Driver for the Microchip MCP41010 / MCP41050 / MCP41100 single digital
 *          potentiometer (8-bit, 256 steps) that sets the module's output amplitude.
 *
 * Protocol: SPI mode 0, CS low, command byte, data byte, CS high. Write-only
 * (the MCP41xxx has no data output pin).
 *   0x11 nn  write wiper position nn
 *   0x21 xx  shutdown: terminal A opens and the wiper connects to B (output muted)
 *
 * Not thread-safe; SignalEngine serialises access.
 */
#pragma once
#include <Arduino.h>
#include <SPI.h>

class DigiPot {
 public:
  /// Remember the bus and chip-select pin; CS idles high.
  void begin(SPIClass* spi, int csPin) {
    spi_ = spi; cs_ = csPin;
    pinMode(cs_, OUTPUT);
    digitalWrite(cs_, HIGH);
  }
  /// Set the wiper (0..255). Also leaves shutdown mode.
  void write(uint8_t value) { send(0x11, value); value_ = value; shutdown_ = false; }
  /// Enter shutdown (mutes the output). The next write() leaves it.
  void shutdown() { send(0x21, 0x00); shutdown_ = true; }
  /// Last wiper value written.
  uint8_t value() const { return value_; }
  /// True while in shutdown.
  bool isShutdown() const { return shutdown_; }

 private:
  /// One two-byte transaction. Mode 0 is re-applied each time because the
  /// AD9833 on the same bus uses mode 2.
  void send(uint8_t cmd, uint8_t data) {
    static const SPISettings s(4000000, MSBFIRST, SPI_MODE0);
    spi_->beginTransaction(s);
    digitalWrite(cs_, LOW);
    spi_->transfer(cmd);
    spi_->transfer(data);
    digitalWrite(cs_, HIGH);
    spi_->endTransaction();
  }
  SPIClass* spi_ = nullptr;
  int cs_ = -1;
  uint8_t value_ = 0;
  bool shutdown_ = false;
};
