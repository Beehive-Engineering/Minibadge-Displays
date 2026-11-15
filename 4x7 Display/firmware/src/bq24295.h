// =============================================================================
//  bq24295.h — TI BQ24295 I2C charger driver
//  Reference: TI SLUSBC1B (Sept 2013, rev. Dec 2016), section 8.6 "Register Maps"
//  I2C address 0x6B (7-bit). REG00–REG07 R/W, REG08–REG0A read-only.
//  Multi-byte read/write is supported for REG00–REG08 (section 8.5.1.5.2);
//  REG09 supports single-byte reads only (Table 16 note 1).
// =============================================================================
#pragma once
#include <stdint.h>
#include <stdbool.h>

#define BQ_ADDR          0x6B

// ---- Register addresses ---------------------------------------------------------
#define BQ_REG00_INPUT   0x00  // Input Source Control
#define BQ_REG01_POC     0x01  // Power-On Configuration
#define BQ_REG02_ICHG    0x02  // Charge Current Control
#define BQ_REG03_IPRE    0x03  // Pre-Charge / Termination Current
#define BQ_REG04_VREG    0x04  // Charge Voltage Control
#define BQ_REG05_TIMER   0x05  // Charge Termination / Timer Control
#define BQ_REG06_BOOST   0x06  // Boost Voltage / Thermal Regulation
#define BQ_REG07_MISC    0x07  // Misc Operation Control
#define BQ_REG08_STATUS  0x08  // System Status (RO)
#define BQ_REG09_FAULT   0x09  // New Fault (RO, latched)
#define BQ_REG0A_ID      0x0A  // Vendor / Part / Revision (RO)

// ---- REG00 Input Source Control (Table 7) ------------------------------------------
#define BQ_EN_HIZ        (1u << 7)
#define BQ_IINLIM_MASK   0x07        // bits 2:0
#define BQ_IINLIM_100MA  0x00
#define BQ_IINLIM_150MA  0x01
#define BQ_IINLIM_500MA  0x02
#define BQ_IINLIM_900MA  0x03
#define BQ_IINLIM_1A0    0x04
#define BQ_IINLIM_1A5    0x05
#define BQ_IINLIM_2A0    0x06
#define BQ_IINLIM_3A0    0x07
// Actual input limit = lower of IINLIM and the ILIM pin (R15 150 Ohm -> 2.6–3.2 A).

// ---- REG01 Power-On Configuration (Table 8) ----------------------------------------
#define BQ_REG_RESET     (1u << 7)   // reset all registers to default
#define BQ_WD_RESET      (1u << 6)   // write 1 to kick the I2C watchdog
#define BQ_OTG_CONFIG    (1u << 5)   // 1 = boost (OTG) enable — we never want this
#define BQ_CHG_CONFIG    (1u << 4)   // 1 = charge enable
#define BQ_SYSMIN_SHIFT  1           // bits 3:1, 3.0 V + 0.1 V/step
#define BQ_SYSMIN_MASK   (0x07u << 1)
#define BQ_REG01_RSVD    (1u << 0)   // reserved, reads 1, write 1

// ---- REG02 Charge Current (Table 9) ------------------------------------------------
// ICHG bits 7:2 = 2048/1024/512/256/128/64 mA, offset 512 mA, max 3008 mA.
// Examples: 2048 mA -> 0x60, 3008 mA -> 0x9C.
#define BQ_ICHG_SHIFT    2
#define BQ_ICHG_OFFSET   512
#define BQ_ICHG_STEP     64
#define BQ_ICHG_MAX      3008

// ---- REG05 Termination / Timer (Table 12) -------------------------------------------
#define BQ_EN_TERM       (1u << 7)
#define BQ_WDT_MASK      (0x03u << 4)
#define BQ_WDT_OFF       (0x00u << 4)
#define BQ_WDT_40S       (0x01u << 4)
#define BQ_WDT_80S       (0x02u << 4)
#define BQ_WDT_160S      (0x03u << 4)
#define BQ_EN_TIMER      (1u << 3)
#define BQ_CHG_TIMER_20H (0x03u << 1)

// ---- REG07 Misc (Table 14) ----------------------------------------------------------
#define BQ_DPDM_EN       (1u << 7)   // force D+/D- source detection
#define BQ_TMR2X_EN      (1u << 6)
#define BQ_BATFET_DIS    (1u << 5)   // 1 = turn BATFET off (ship mode on battery)
#define BQ_REG07_RSVD3   (1u << 3)   // reserved, reset value 1
#define BQ_INT_MASK1     (1u << 1)   // INT on CHRG_FAULT
#define BQ_INT_MASK0     (1u << 0)   // INT on BAT_FAULT

// ---- REG08 System Status (Table 15) ---------------------------------------------------
#define BQ_VBUS_STAT(r)  (((r) >> 6) & 0x03) // 0 unknown, 1 USB host, 2 adapter, 3 OTG
#define BQ_CHRG_STAT(r)  (((r) >> 4) & 0x03) // 0 none, 1 pre, 2 fast, 3 done
#define BQ_DPM_STAT      (1u << 3)
#define BQ_PG_STAT       (1u << 2)           // good input source present
#define BQ_THERM_STAT    (1u << 1)
#define BQ_VSYS_STAT     (1u << 0)

// ---- REG09 Faults (Table 16) ----------------------------------------------------------
#define BQ_FLT_WATCHDOG  (1u << 7)
#define BQ_FLT_OTG       (1u << 6)
#define BQ_FLT_CHRG(r)   (((r) >> 4) & 0x03) // 0 ok, 1 input, 2 thermal, 3 timer
#define BQ_FLT_BAT       (1u << 3)
#define BQ_FLT_NTC_COLD  (1u << 1)
#define BQ_FLT_NTC_HOT   (1u << 0)

enum ChargeState : uint8_t {
  CHG_NONE = 0, CHG_PRECHARGE = 1, CHG_FAST = 2, CHG_DONE = 3
};

struct BqStatus {
  bool     ok;          // I2C transaction succeeded
  uint8_t  reg08;       // raw status
  uint8_t  reg09;       // current faults (second of two reads)
  uint8_t  reg09Latched;// first read: faults latched since the previous read
  bool     powerGood;   // USB input present and valid
  ChargeState charge;
  bool     inDpm;       // input-limited (source is maxed out)
};

bool     bq_init(void);                    // put charger into host mode with our config
bool     bq_kick_watchdog(void);
bool     bq_read_status(BqStatus *s);
bool     bq_set_input_limit(uint8_t iinlim_code);
bool     bq_set_charge_current(uint16_t mA);
bool     bq_set_charge_enable(bool en);
bool     bq_set_no_battery_mode(bool noBattery);
bool     bq_enter_ship_mode(void);         // BATFET off + watchdog off, same transaction
bool     bq_read(uint8_t reg, uint8_t *val);
bool     bq_write(uint8_t reg, uint8_t val);
