/**
 * @file    AD9833.h
 * @brief   Register-level driver for the Analog Devices AD9833 DDS waveform generator.
 *
 * The AD9833 takes 16-bit words over SPI mode 2 (clock idles high, data latched
 * on the falling edge) with FSYNC held low for each word. The top two bits of a
 * word select the destination:
 *
 * | D15 D14 | Destination                         |
 * |---------|-------------------------------------|
 * | 0 0     | Control register                    |
 * | 0 1     | FREQ0 (14 bits per write)           |
 * | 1 0     | FREQ1 (14 bits per write)           |
 * | 1 1 0   | PHASE0 (12 bits)                    |
 * | 1 1 1   | PHASE1 (12 bits)                    |
 *
 * With B28 set, two consecutive writes to a frequency register load the
 * 14 LSBs then the 14 MSBs of the 28-bit tuning word:
 *   f_out = word x MCLK / 2^28   (0.093 Hz steps with a 25 MHz crystal)
 *
 * This class is not thread-safe; SignalEngine serialises access to it.
 */
#pragma once
#include <Arduino.h>
#include <SPI.h>

class AD9833 {
 public:
  /// @name Control register bits
  ///@{
  static constexpr uint16_t B28     = 1 << 13;  ///< Load 28-bit frequency words as two consecutive writes
  static constexpr uint16_t HLB     = 1 << 12;  ///< With B28 = 0: write MSBs (1) or LSBs (0)
  static constexpr uint16_t FSELECT = 1 << 11;  ///< Output uses FREQ1 instead of FREQ0
  static constexpr uint16_t PSELECT = 1 << 10;  ///< Output uses PHASE1 instead of PHASE0
  static constexpr uint16_t RESET   = 1 << 8;   ///< Hold the phase accumulator at zero (output at mid-scale)
  static constexpr uint16_t SLEEP1  = 1 << 7;   ///< Disable the internal MCLK (output freezes)
  static constexpr uint16_t SLEEP12 = 1 << 6;   ///< Power down the DAC
  static constexpr uint16_t OPBITEN = 1 << 5;   ///< Route the comparator (square) to VOUT instead of the DAC
  static constexpr uint16_t DIV2    = 1 << 3;   ///< With OPBITEN: square at fout (1) or fout/2 (0)
  static constexpr uint16_t MODE    = 1 << 1;   ///< Triangle instead of sine (DAC output only)
  ///@}

  /**
   * @brief Initialise the chip: hold in reset, load both frequency and phase registers.
   * @param spi       SPI bus (already started with the right pins)
   * @param fsyncPin  GPIO wired to FSYNC
   * @param mclkHz    Master clock frequency (crystal on the module)
   * @note  Leaves the chip in RESET; the caller releases it with setControl().
   */
  void begin(SPIClass* spi, int fsyncPin, double mclkHz);

  /// Set the master clock used for frequency calculations (e.g. after a ppm trim).
  void setMclk(double hz) { mclk_ = hz; }
  /// Master clock frequency currently used for calculations.
  double mclk() const { return mclk_; }

  /**
   * @brief Load a frequency register.
   * @param reg 0 = FREQ0, 1 = FREQ1
   * @param hz  Frequency in Hz; clamped to 0 .. MCLK/2^28 x (2^28 - 1)
   */
  void setFrequency(uint8_t reg, double hz);

  /**
   * @brief Load a phase register.
   * @param reg      0 = PHASE0, 1 = PHASE1
   * @param degrees  Phase offset; wrapped into 0..360 (0.088 degree steps)
   */
  void setPhase(uint8_t reg, float degrees);

  /// Write the control register. B28 is always set and HLB always cleared.
  void setControl(uint16_t ctrl);
  /// Last control word written.
  uint16_t control() const { return ctrl_; }
  /// Last 28-bit tuning word written to either frequency register.
  uint32_t lastFreqWord() const { return lastWord_; }

  /// Frequency step size in Hz (MCLK / 2^28).
  double resolution() const { return mclk_ / 268435456.0; }

 private:
  void write16(uint16_t w);   ///< One 16-bit SPI transaction framed by FSYNC
  SPIClass* spi_ = nullptr;
  int fsync_ = -1;
  double mclk_ = 25e6;
  uint16_t ctrl_ = B28 | RESET;
  uint32_t lastWord_ = 0;
};
