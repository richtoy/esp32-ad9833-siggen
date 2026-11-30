#pragma once
#include <Arduino.h>
#include <SPI.h>

// Microchip MCP41010 / MCP41050 / MCP41100 single digital potentiometer.
// SPI mode 0, command byte + data byte. Write-only.
class DigiPot {
 public:
  void begin(SPIClass* spi, int csPin) {
    spi_ = spi; cs_ = csPin;
    pinMode(cs_, OUTPUT);
    digitalWrite(cs_, HIGH);
  }
  void write(uint8_t value) { send(0x11, value); value_ = value; shutdown_ = false; }
  void shutdown() { send(0x21, 0x00); shutdown_ = true; }  // terminal A open, wiper to B
  uint8_t value() const { return value_; }
  bool isShutdown() const { return shutdown_; }

 private:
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
