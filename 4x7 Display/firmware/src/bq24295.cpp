// =============================================================================
//  bq24295.cpp — charger driver. All section/table numbers refer to TI SLUSBC1B.
// =============================================================================
#include <Arduino.h>
#include <Wire.h>
#include "bq24295.h"
#include "config.h"

// ---- Low-level I2C ---------------------------------------------------------------
bool bq_read(uint8_t reg, uint8_t *val) {
  Wire.beginTransmission(BQ_ADDR);
  Wire.write(reg);
  if (Wire.endTransmission(false) != 0) return false;   // repeated start
  if (Wire.requestFrom((uint8_t)BQ_ADDR, (uint8_t)1) != 1) return false;
  *val = Wire.read();
  return true;
}

bool bq_write(uint8_t reg, uint8_t val) {
  Wire.beginTransmission(BQ_ADDR);
  Wire.write(reg);
  Wire.write(val);
  return Wire.endTransmission() == 0;
}

// Read-modify-write helper: only the bits in `mask` change.
static bool bq_update(uint8_t reg, uint8_t mask, uint8_t bits) {
  uint8_t v;
  if (!bq_read(reg, &v)) return false;
  v = (v & ~mask) | (bits & mask);
  return bq_write(reg, v);
}

// ---- Configuration ---------------------------------------------------------------
//
// Section 8.4 "Device Functional Modes": after POR the charger is in default
// mode. Any I2C write moves it to host mode; it stays there only while the
// host keeps kicking the watchdog (REG01[6]) or disables it (REG05[5:4] = 00).
// If our MCU hangs, the watchdog expires and the charger falls back to its own
// safe defaults (1 A charge, 12 h timer). We keep the watchdog ON for that reason
// and kick it from both the active loop and the sleep-wake PIT.
bool bq_init(void) {
  bool ok = true;

  // REG05: change watchdog period safely. Section 8.4 recommends disabling
  // the watchdog first, then writing the new value, so the timer restarts.
  //   EN_TERM=1 (stop charging at termination current)
  //   WATCHDOG=160 s (tWDT min 112 s; we kick every WATCHDOG_KICK_MS)
  //   EN_TIMER=1, CHG_TIMER=20 h — a 10–12 Ah cell from a 500 mA USB host
  //   port would trip the default 12 h safety timer before full.
  ok &= bq_update(BQ_REG05_TIMER, BQ_WDT_MASK, BQ_WDT_OFF);
  ok &= bq_write (BQ_REG05_TIMER, BQ_EN_TERM | BQ_WDT_160S | BQ_EN_TIMER | BQ_CHG_TIMER_20H);

  // REG01: OTG off, charge on, VSYSMIN 3.5 V (default 101), reserved bit 1.
  //   OTG_CONFIG defaults to 1 (Table 8). The OTG pin is grounded so boost
  //   can't start, but clear the bit too so register state matches hardware.
  ok &= bq_write(BQ_REG01_POC, BQ_CHG_CONFIG | (0x05u << BQ_SYSMIN_SHIFT) | BQ_REG01_RSVD);

  // REG02: fast-charge current.
  ok &= bq_set_charge_current(CHARGE_CURRENT_MA);

  // REG04 left at default 4.208 V / 3.0 V precharge threshold / 100 mV recharge.
  // REG07 left at default 0x4B: INT on both fault types, BATFET allowed on.

  return ok;
}

bool bq_kick_watchdog(void) {
  // REG01[6] = 1 resets the watchdog; the bit self-clears. Datasheet note:
  // consecutive kicks need >= 20 us between them (we kick every ~10 s).
  return bq_update(BQ_REG01_POC, BQ_WD_RESET, BQ_WD_RESET);
}

bool bq_set_charge_current(uint16_t mA) {
  if (mA < BQ_ICHG_OFFSET) mA = BQ_ICHG_OFFSET;
  if (mA > BQ_ICHG_MAX)    mA = BQ_ICHG_MAX;
  uint8_t code = (uint8_t)((mA - BQ_ICHG_OFFSET) / BQ_ICHG_STEP);   // 0..39
  // Bits 1:0 (BCOLD, FORCE_20PCT) = 0: normal boost-cold threshold, full ICHG.
  return bq_write(BQ_REG02_ICHG, (uint8_t)(code << BQ_ICHG_SHIFT));
}

bool bq_set_input_limit(uint8_t iinlim_code) {
  // Only touch IINLIM; keep EN_HIZ and VINDPM as they are (VINDPM default 4.76 V
  // lets the charger back off when a weak source starts to sag).
  return bq_update(BQ_REG00_INPUT, BQ_IINLIM_MASK, iinlim_code);
}

bool bq_set_charge_enable(bool en) {
  return bq_update(BQ_REG01_POC, BQ_CHG_CONFIG, en ? BQ_CHG_CONFIG : 0);
}

// No cell attached but USB present: stop the charger pulsing into an open BAT
// pin and run SYS from the input only. Raise VSYSMIN to its 3.7 V maximum
// (REG01 SYS_MIN = 111) so the buck converter has the most headroom.
bool bq_set_no_battery_mode(bool noBattery) {
  bool ok = true;
  ok &= bq_update(BQ_REG01_POC, BQ_SYSMIN_MASK | BQ_CHG_CONFIG,
                  noBattery ? (0x07u << BQ_SYSMIN_SHIFT)
                            : ((0x05u << BQ_SYSMIN_SHIFT) | BQ_CHG_CONFIG));
  ok &= bq_update(BQ_REG07_MISC, BQ_BATFET_DIS, noBattery ? BQ_BATFET_DIS : 0);
  return ok;
}

// ---- Status --------------------------------------------------------------------
bool bq_read_status(BqStatus *s) {
  uint8_t f1, f2;
  s->ok = bq_read(BQ_REG08_STATUS, &s->reg08);
  // REG09 is latched: the first read returns (and clears) the faults since the
  // last read, the second returns what is present now (Section 8.3.4.2).
  s->ok &= bq_read(BQ_REG09_FAULT, &f1);
  s->ok &= bq_read(BQ_REG09_FAULT, &f2);
  s->reg09     = f2 | (f1 & (BQ_FLT_NTC_COLD | BQ_FLT_NTC_HOT)); // NTC isn't latched
  // Keep the first read too. The watchdog bit lives only there once any
  // write (a kick, for instance) has put the charger back in host mode (8.4.1).
  s->reg09Latched = f1;
  s->powerGood = (s->reg08 & BQ_PG_STAT) != 0;
  s->charge    = (ChargeState)BQ_CHRG_STAT(s->reg08);
  s->inDpm     = (s->reg08 & BQ_DPM_STAT) != 0;
  return s->ok;
}

// ---- Ship mode -----------------------------------------------------------------
//
// Section 8.3.1.2.2: "the host has to disable the watchdog timer
// (REG05[5:4] = 00) and disable BATFET (REG07[5] = 1) at the same time."
// REG05..REG07 are consecutive and multi-byte writes are supported, so we
// write all three in one I2C transaction (REG06 written back unchanged).
//
// Only meaningful on battery: with USB present SYS stays powered from VBUS and
// BATFET-off just stops charging. Caller must check powerGood first.
// Exit: QON low->high held >= 2 ms (tQON), USB plug-in, or watchdog/register reset.
bool bq_enter_ship_mode(void) {
  uint8_t r05, r06, r07;
  if (!bq_read(BQ_REG05_TIMER, &r05)) return false;
  if (!bq_read(BQ_REG06_BOOST, &r06)) return false;
  if (!bq_read(BQ_REG07_MISC,  &r07)) return false;

  r05 = (r05 & ~BQ_WDT_MASK) | BQ_WDT_OFF;
  r07 |= BQ_BATFET_DIS;

  Wire.beginTransmission(BQ_ADDR);
  Wire.write(BQ_REG05_TIMER);   // auto-increment: 05, 06, 07
  Wire.write(r05);
  Wire.write(r06);
  Wire.write(r07);
  return Wire.endTransmission() == 0;
  // If this succeeds, SYS collapses and the MCU loses power shortly after.
}
