/**
 * @file    AD9833.cpp
 * @brief   AD9833 DDS driver implementation (see AD9833.h for the register map).
 */
#include "AD9833.h"

/// 10 MHz is comfortably below the AD9833's 40 MHz SCLK limit; mode 2 = CPOL 1, CPHA 0.
static const SPISettings kAdSpi(10000000, MSBFIRST, SPI_MODE2);

void AD9833::begin(SPIClass* spi, int fsyncPin, double mclkHz) {
  spi_ = spi;
  fsync_ = fsyncPin;
  mclk_ = mclkHz;
  pinMode(fsync_, OUTPUT);
  digitalWrite(fsync_, HIGH);
  // Datasheet init: hold in reset, load registers, release reset
  ctrl_ = B28 | RESET;
  write16(ctrl_);
  setFrequency(0, 1000);
  setFrequency(1, 1000);
  setPhase(0, 0);
  setPhase(1, 0);
}

// Each word is framed by FSYNC low ... high. The transaction also re-applies
// mode 2, because the MCP41010 on the same bus uses mode 0.
void AD9833::write16(uint16_t w) {
  spi_->beginTransaction(kAdSpi);
  digitalWrite(fsync_, LOW);
  spi_->transfer16(w);
  digitalWrite(fsync_, HIGH);
  spi_->endTransaction();
}

void AD9833::setControl(uint16_t ctrl) {
  ctrl_ = (ctrl | B28) & ~HLB;
  write16(ctrl_);
}

// Tuning word = f x 2^28 / MCLK, rounded. With B28 set, the chip expects the
// 14 LSBs then the 14 MSBs, each tagged with the register address bits.
void AD9833::setFrequency(uint8_t reg, double hz) {
  if (hz < 0) hz = 0;
  double w = hz * 268435456.0 / mclk_ + 0.5;   // 2^28
  uint32_t word = (w > 268435455.0) ? 0x0FFFFFFF : (uint32_t)w;
  lastWord_ = word;
  uint16_t addr = reg ? 0x8000 : 0x4000;
  write16(ctrl_ | B28);                          // B28: two consecutive 14-bit writes
  write16(addr | (word & 0x3FFF));               // LSBs
  write16(addr | ((word >> 14) & 0x3FFF));       // MSBs
}

// 12-bit phase word: 4096 steps per full cycle.
void AD9833::setPhase(uint8_t reg, float degrees) {
  while (degrees < 0) degrees += 360.0f;
  while (degrees >= 360.0f) degrees -= 360.0f;
  uint16_t p = (uint16_t)(degrees * 4096.0f / 360.0f + 0.5f) & 0x0FFF;
  write16((reg ? 0xE000 : 0xC000) | p);
}
