#pragma once
#include <Arduino.h>
#include <SPI.h>

// Register-level driver for the Analog Devices AD9833 DDS.
// SPI mode 2, 16-bit words, FSYNC active low.
class AD9833 {
 public:
  // Control register bits
  static constexpr uint16_t B28     = 1 << 13;
  static constexpr uint16_t HLB     = 1 << 12;
  static constexpr uint16_t FSELECT = 1 << 11;
  static constexpr uint16_t PSELECT = 1 << 10;
  static constexpr uint16_t RESET   = 1 << 8;
  static constexpr uint16_t SLEEP1  = 1 << 7;
  static constexpr uint16_t SLEEP12 = 1 << 6;
  static constexpr uint16_t OPBITEN = 1 << 5;
  static constexpr uint16_t DIV2    = 1 << 3;
  static constexpr uint16_t MODE    = 1 << 1;

  void begin(SPIClass* spi, int fsyncPin, double mclkHz);
  void setMclk(double hz) { mclk_ = hz; }
  double mclk() const { return mclk_; }

  void setFrequency(uint8_t reg, double hz);   // reg 0/1
  void setPhase(uint8_t reg, float degrees);   // reg 0/1
  void setControl(uint16_t ctrl);              // B28 is always added
  uint16_t control() const { return ctrl_; }
  uint32_t lastFreqWord() const { return lastWord_; }

  double resolution() const { return mclk_ / 268435456.0; }

 private:
  void write16(uint16_t w);
  SPIClass* spi_ = nullptr;
  int fsync_ = -1;
  double mclk_ = 25e6;
  uint16_t ctrl_ = B28 | RESET;
  uint32_t lastWord_ = 0;
};
