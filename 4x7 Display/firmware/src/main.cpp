// =============================================================================
//  4x7 Minibadge Display — main-board firmware
//  MCU: ATtiny1616 @ 10 MHz on SYS.  Hardware: Rev R1 with the LED ring moved
//  from SYS_FUSED to SYS (see pins.h).
//
//  States
//  ──────
//   ACTIVE    Sockets powered (3.3 V, VBATT, CLK), LED ring running a pattern.
//   INDICATE  Every socket rail off. The ring (on SYS) shows the battery
//             gauge, charge status or a fault code for a few seconds. This is
//             where a reset lands, and where BTN1 held for 2 s turns the
//             display on.
//   SLEEP     USB present only: all loads off, ring dark, MCU in power-down
//             while the charger works. Wakes on BTN1, charger INT or the
//             16 s PIT (watchdog kick).
//   (SHIP)    Not a state: on battery, "off" means BATFET off. SYS collapses,
//             the MCU loses power, and the next QON press or USB plug-in
//             starts again from reset in setup(). The firmware never sleeps
//             on battery, because the LEDs on SYS draw idle current.
//
//  Events → actions
//  ────────────────
//   BTN1 hold 2 s (off)     turn on
//   BTN1 short (off)        battery gauge / charge status for 3 s, then off
//   BTN1 press (ACTIVE)     battery gauge
//   BTN1 hold 3 s (ACTIVE)  off: ship mode on battery, SLEEP if USB present
//   BTN2 short              next pattern (or ring back on, if brightness is Off)
//   BTN2 long               brightness mode: BTN2 steps Low/Med/High/Off;
//                           4 s idle or a BTN1 press saves and leaves
//   BTN1 + BTN2 hold 3 s    reserved (on_combo_hold)
//   USB plug-in             raise input current limit from CC, show charging
//   Charger fault           fault blink code
//   eFuse /FLT              sockets off, fault code for 5 s, then off
//   VBAT < cutoff (30 s)    off
// =============================================================================
#include <Arduino.h>
#include <Wire.h>
#include "pins.h"
#include "config.h"
#include "bq24295.h"
#include "analog.h"
#include "power.h"
#include "ring.h"
#include "buttons.h"
#include "settings.h"

enum State : uint8_t { ST_ACTIVE, ST_INDICATE, ST_SLEEP };

// Starts as SLEEP so a fault found during setup() is held as pending and
// shown by the first INDICATE.
static State       s_state        = ST_SLEEP;
static BqStatus    s_bq           = {};
static bool        s_prevPG       = false;
static ChargeState s_prevCharge   = CHG_NONE;
static uint8_t     s_pendingFault = 0;       // found while asleep; shown at the next wake

static bool     s_noBattery    = false;      // USB only, no cell: charger and BATFET off
static uint8_t  s_lowVbatTicks = 0;
static uint8_t  s_noBattSecs   = 0;

static bool     s_brightMode    = false;
static uint32_t s_brightModeMs  = 0;         // last activity in brightness mode
static uint8_t  s_lastOnLevel   = BRIGHT_DEFAULT;
static bool     s_suppressGauge = false;     // this BTN1 press left brightness mode
static bool     s_ledsBlank     = false;     // battery too low for the LEDs

static uint16_t s_vbat_mV = 0, s_ocv_mV = 0, s_load_mA = 0;
static uint8_t  s_batPct  = 0;
static uint32_t s_belowCutoffSince = 0;
static uint32_t s_lastHousekeep = 0, s_lastKick = 0, s_lastIlm = 0, s_indicateUntil = 0;

// Fault codes shown by OVL_FAULT (blink count). Keep in sync with ring.cpp.
enum Fault : uint8_t {
  FLT_NONE = 0, FLT_EFUSE = 1, FLT_CHG_INPUT = 2, FLT_CHG_THERMAL = 3,
  FLT_CHG_TIMER = 4, FLT_BAT_OVP = 5, FLT_NTC = 6, FLT_I2C = 7
};

// Charging current makes the terminal voltage read high; subtract a rough
// I*R so the gauge doesn't jump to "full" the moment USB is plugged in.
// (Fixed at the programmed charge current, so it reads low through the CV
// phase. Replace along with the OCV table after the capacity test.)
#define CHARGE_VBAT_OFFSET_MV  ((uint16_t)((uint32_t)CHARGE_CURRENT_MA * BATT_RINT_MOHM / 1000UL))

// Reserved for the BTN1 + BTN2 hold. Probably a developer mode later.
static void on_combo_hold(void) { }

// ---- Faults -----------------------------------------------------------------------
// The ring is on SYS, so a code can be shown whenever the MCU is awake.
static void report_fault(uint8_t code) {
  if (s_state == ST_SLEEP) s_pendingFault = code;
  else                     ring_show_overlay(OVL_FAULT, code, FAULT_SHOW_MS);
}

// ---- Measurements -----------------------------------------------------------------
static void measure(void) {
  s_vbat_mV = analog_vbat_mV();
  s_load_mA = rails_are_up() ? analog_load_mA() : 0;
  bool charging = s_bq.powerGood && (s_bq.charge == CHG_PRECHARGE || s_bq.charge == CHG_FAST);
  if (charging)             s_ocv_mV = s_vbat_mV > CHARGE_VBAT_OFFSET_MV ? s_vbat_mV - CHARGE_VBAT_OFFSET_MV : 0;
  else if (!s_bq.powerGood) s_ocv_mV = vbat_ocv_mV(s_vbat_mV, s_load_mA);  // on battery: add back I*R
  else                      s_ocv_mV = s_vbat_mV;                         // USB, not charging
  s_batPct = vbat_to_percent(s_ocv_mV);
}

// LED current budget (config.h, LED_BUDGET_TOTAL_MA). The BATFET carries the
// load on battery, and also in supplement mode when a weak source is in DPM
// (REG08[3]). With good USB power the ring is uncapped.
static void update_led_budget(void) {
  uint16_t b = LED_BUDGET_NONE;
  if (s_ledsBlank) b = 0;
  else if (!s_bq.powerGood || s_bq.inDpm)
    b = s_load_mA >= LED_BUDGET_TOTAL_MA ? 0 : LED_BUDGET_TOTAL_MA - s_load_mA;
  ring_set_budget_mA(b);
}

// ---- Charger ------------------------------------------------------------------------
// USB-C input current. The charger raises PG (REG08[2]) and INT as soon as
// the source qualifies (8.3.1.4.2), and only then runs D+/D- detection, which
// overwrites REG00[2:0] when it finishes (8.3.1.4.3): charging port -> 3 A,
// dividers -> 2 A / 1 A, host or floating -> 500 mA (Tables 2 & 3). A USB-C
// charger usually leaves D+/D- floating, and that case ends with REG08[7:6]
// still 00, so there is no status bit to wait for. Instead this runs on every
// charger poll while PG is set: it only ever raises the limit, so repeating
// it is harmless and it wins as soon as detection is done.
static void configure_input_limit(void) {
  uint8_t want, r00;
  switch (analog_cc_advert()) {
    case CC_3A0: want = BQ_IINLIM_3A0; break;
    case CC_1A5: want = BQ_IINLIM_1A5; break;
    default: return;   // default USB power or A-to-C cable: keep the D+/D- result
  }
  if (bq_read(BQ_REG00_INPUT, &r00) && (r00 & BQ_IINLIM_MASK) < want) bq_set_input_limit(want);
}

static uint8_t charger_fault_code(uint8_t r09) {
  switch (BQ_FLT_CHRG(r09)) {
    case 1: return FLT_CHG_INPUT;
    case 2: return FLT_CHG_THERMAL;
    case 3: return FLT_CHG_TIMER;
  }
  if (r09 & BQ_FLT_BAT) return FLT_BAT_OVP;
  if (r09 & (BQ_FLT_NTC_HOT | BQ_FLT_NTC_COLD)) return FLT_NTC;
  return FLT_NONE;
}

static void charger_update(void) {
  if (!bq_read_status(&s_bq)) { report_fault(FLT_I2C); return; }

  // Watchdog expiry puts the charger back in default mode with default
  // registers (8.4.1). Check both REG09 reads: a write since the expiry
  // (a kick) has already returned it to host mode, leaving only the latched bit.
  if ((s_bq.reg09 | s_bq.reg09Latched) & BQ_FLT_WATCHDOG) {
    bq_init();
    if (s_noBattery) bq_set_no_battery_mode(true);
  }
  if (s_bq.powerGood) configure_input_limit();

  bool plugged   = s_bq.powerGood && !s_prevPG;
  bool unplugged = !s_bq.powerGood && s_prevPG;
  s_prevPG = s_bq.powerGood;
  // If we are still running after an unplug, the BATFET is on and a cell is there.
  if (unplugged) { s_noBattery = false; s_lowVbatTicks = 0; }

  if (s_state == ST_ACTIVE) {
    if (plugged)
      ring_show_overlay(OVL_CHARGING, s_batPct, CHARGE_SHOW_MS);
    else if (s_bq.powerGood && s_bq.charge == CHG_DONE && s_prevCharge != CHG_DONE)
      ring_show_overlay(OVL_CHARGED, 100, CHARGE_SHOW_MS);
  }
  s_prevCharge = s_bq.charge;

  // Unplugging sets CHRG_FAULT = input fault once (Table 16 note 3);
  // that's expected, not a fault.
  uint8_t code = unplugged ? FLT_NONE : charger_fault_code(s_bq.reg09);
  if (code) report_fault(code);
}

// No-cell operation (USB only). Called after a VBAT reading, once a second
// while awake and once per PIT wake while asleep.
//  - VBAT under VBAT_NO_BATTERY_MV for NOBATT_DETECT_TICKS readings in a row:
//    charger and BATFET off (8.3.1.2.1), SYS runs from the input.
//  - In that mode the BATFET is open, so VBATT_SENSE shows the bare cell
//    terminal. If it rises, a cell was fitted: back to normal.
//  - Every NOBATT_REPROBE_S the charger is re-enabled anyway. A cell whose
//    protection circuit has opened also reads ~0 V, and needs charge current
//    to recover; without the re-probe it would be shut out for good.
static void nobatt_service(uint8_t seconds) {
  if (!s_bq.powerGood) return;
  if (s_noBattery) {
    s_noBattSecs += seconds;
    if (s_vbat_mV > VBAT_BATTERY_BACK_MV || s_noBattSecs >= NOBATT_REPROBE_S) {
      s_noBattery = false; s_lowVbatTicks = 0;
      bq_set_no_battery_mode(false);
    }
  } else if (s_vbat_mV < VBAT_NO_BATTERY_MV) {
    if (++s_lowVbatTicks >= NOBATT_DETECT_TICKS) {
      s_noBattery = true; s_noBattSecs = 0;
      bq_set_no_battery_mode(true);
    }
  } else {
    s_lowVbatTicks = 0;
  }
}

// ---- State transitions ---------------------------------------------------------------
static void enter_sleep(void) {
  rails_down();
  settings_flush();
  ring_blank_now();            // LEDs stay powered from SYS: make sure they are dark
  s_brightMode = false;
  s_state = ST_SLEEP;
}

// "Off". With USB present that is SLEEP (ship mode needs VBUS absent). On
// battery it is ship mode: BATFET off, SYS collapses, the MCU stops here.
// The QON exit needs a fresh low->high edge (>= 2 ms, tQON), so wait for the
// user to let go of BTN1 first.
static void power_off(void) {
  enter_sleep();
  charger_update();
  if (s_bq.powerGood) return;
  uint32_t t0 = millis();
  while (digitalRead(PIN_BTN1) == BTN1_ACTIVE_LEVEL && millis() - t0 < 10000UL) { }
  delay(50);
  if (bq_enter_ship_mode()) {
    delay(SHIP_COLLAPSE_WAIT_MS);
    // Still running: VBUS arrived in the meantime, which turns the BATFET back
    // on (8.3.1.2.2). The watchdog is off after the ship-mode write; restore it.
    bq_init();
  }
  // Left in SLEEP. If there is still no USB, the next PIT wake tries again.
}

// What a glance at the device should show. Returns how long it is shown for.
static uint16_t show_status(void) {
  measure();
  if (s_pendingFault) {
    ring_show_overlay(OVL_FAULT, s_pendingFault, FAULT_SHOW_MS);
    s_pendingFault = 0;
    return FAULT_SHOW_MS;
  }
  if (s_bq.powerGood) {
    ring_show_overlay(s_bq.charge == CHG_DONE ? OVL_CHARGED : OVL_CHARGING, s_batPct, CHARGE_SHOW_MS);
    return CHARGE_SHOW_MS;
  }
  ring_show_overlay(OVL_BATTERY, s_batPct, BATTERY_SHOW_MS);
  return BATTERY_SHOW_MS;
}

// Rails must already be down. `ms` = how long before going off again.
static void enter_indicate(uint16_t ms) {
  s_state = ST_INDICATE;
  s_brightMode = s_suppressGauge = s_ledsBlank = false;
  update_led_budget();
  s_indicateUntil = millis() + ms;
}

// From reset or from SLEEP.
static void wake_to_indicate(void) {
  uint32_t now = millis();
  buttons_reset(now);          // a BTN1 hold that started the wake counts from here
  s_lastHousekeep = s_lastKick = now;
  s_state = ST_INDICATE;       // before show_status(), so a fault is shown, not held
  enter_indicate(show_status());
}

// eFuse tripped (latch-off part: /FLT stays low until EN is cycled, TPS2595
// Table 1 / 8.3.4). rails_down() cycles EN. Show the code, then go off.
static void efuse_fault(void) {
  rails_down();
  ring_clear_overlay(OVL_BRIGHTNESS);
  enter_indicate(FAULT_SHOW_MS);
  ring_show_overlay(OVL_FAULT, FLT_EFUSE, FAULT_SHOW_MS);
}

// BTN1 was held for BTN1_ON_HOLD_MS in INDICATE.
static void turn_on(void) {
  buttons_ignore_until_release();   // the same hold must not run into the off hold
  ring_clear_overlay(OVL_POWER_ON);
  measure();
  if (!s_bq.powerGood && s_ocv_mV < VBAT_CUTOFF_MV) {
    // Too low to run: show the (red) gauge and go off again.
    ring_show_overlay(OVL_BATTERY, s_batPct, BATTERY_SHOW_MS);
    s_indicateUntil = millis() + BATTERY_SHOW_MS;
    return;
  }
  if (!rails_up()) {                 // eFuse refused
    ring_show_overlay(OVL_FAULT, FLT_EFUSE, FAULT_SHOW_MS);
    s_indicateUntil = millis() + FAULT_SHOW_MS;
    return;
  }
  s_state = ST_ACTIVE;
  s_belowCutoffSince = 0;
  s_lastIlm = millis();
  show_status();
}

// ---- Brightness mode ---------------------------------------------------------------
static void bright_mode_exit(void) {
  s_brightMode = false;
  ring_clear_overlay(OVL_BRIGHTNESS);
  uint8_t l = ring_get_brightness_level();
  if (l != BRIGHT_OFF) s_lastOnLevel = l;
  settings_flush();
}

// ---- Housekeeping (1 Hz, ACTIVE and INDICATE) ---------------------------------------
static void housekeeping(uint32_t now) {
  measure();
  charger_update();            // poll as well as INT, in case a pulse was missed
  nobatt_service(1);
  if (s_state != ST_ACTIVE) return;

  // /FLT is also an interrupt; this catches an edge that was missed.
  if (digitalRead(PIN_EFUSE_FLT) == LOW) { efuse_fault(); return; }

  // Battery-voltage rules (only on battery).
  if (!s_bq.powerGood) {
    // WS2812B-2020-V6 is rated from 3.3 V; blank the ring before SYS gets there.
    s_ledsBlank = s_ocv_mV < VBAT_LED_BLANK_MV;
    if (s_ocv_mV < VBAT_LOW_WARN_MV) ring_show_overlay(OVL_LOW_BATTERY, s_batPct, 0);
    else                             ring_clear_overlay(OVL_LOW_BATTERY);

    // Cutoff: the eFuse's own UVLO (3.08 V) doesn't flag /FLT and would
    // re-enable at 3.36 V, so firmware owns the low-battery shutdown.
    if (s_ocv_mV < VBAT_CUTOFF_MV) {
      if (!s_belowCutoffSince) s_belowCutoffSince = now | 1;
      else if (now - s_belowCutoffSince >= VBAT_CUTOFF_HOLD_MS) { power_off(); return; }
    } else s_belowCutoffSince = 0;
  } else {
    s_ledsBlank = false;
    ring_clear_overlay(OVL_LOW_BATTERY);
    s_belowCutoffSince = 0;
  }
  update_led_budget();
}

// I2C, ADC and EEPROM work, run right after a frame has gone out so it never
// delays one. At most one job per frame.
static void jobs(uint32_t now) {
  if      (now - s_lastHousekeep >= 1000)        { s_lastHousekeep = now; housekeeping(now); }
  else if (now - s_lastKick >= WATCHDOG_KICK_MS) { s_lastKick = now; bq_kick_watchdog(); }
  else                                           settings_service(now);
}

// ---- State ticks -----------------------------------------------------------------------
static void active_tick(uint32_t now) {
  g_evtButton = false;
  uint8_t ev = buttons_poll(now);

  if (s_brightMode) {
    ring_show_overlay(OVL_BRIGHTNESS, 0, 0);   // re-assert: a status overlay may have taken the slot
    if (ev & EV_B1_PRESS) {
      bright_mode_exit();
      s_suppressGauge = true;                  // this press only leaves the mode
    } else if (ev & EV_B2_PRESS) {             // Low -> Med -> High -> Off
      ring_set_brightness_level((ring_get_brightness_level() + 1) % BRIGHTNESS_LEVELS);
      settings_mark_dirty(now);
      s_brightModeMs = now;
    } else if (now - s_brightModeMs >= BRIGHT_MODE_TIMEOUT_MS) {
      bright_mode_exit();
    }
  } else {
    if (ev & EV_B1_PRESS) ring_show_overlay(OVL_BATTERY, s_batPct, BATTERY_SHOW_MS);
    if (ev & EV_B2_SHORT) {
      if (ring_get_brightness_level() == BRIGHT_OFF) {
        ring_set_brightness_level(s_lastOnLevel);     // dark ring: bring it back first
      } else {
        Pattern p = (Pattern)((ring_get_pattern() + 1) % PAT_COUNT);
        ring_set_pattern(p);
        ring_show_overlay(OVL_PATTERN_SEL, p, 600);
      }
      settings_mark_dirty(now);
    }
    if (ev & EV_B2_LONG) { s_brightMode = true; s_brightModeMs = now; }
  }

  // BTN1 hold: gauge on press, drain from 0.3 s, off at 3 s.
  uint16_t held = buttons_b1_held_ms(now);
  if (held >= BTN1_OFF_HOLD_MS) { power_off(); return; }
  if (held >= BTN1_HOLD_SHOW_MS) ring_show_overlay(OVL_SHUTDOWN, held / (BTN1_OFF_HOLD_MS / 100), 200);
  if (ev & EV_B1_SHORT) {
    ring_clear_overlay(OVL_SHUTDOWN);
    if (!s_suppressGauge) ring_show_overlay(OVL_BATTERY, s_batPct, BATTERY_SHOW_MS);
    s_suppressGauge = false;
  }

  // Both buttons: neither does its own thing.
  if (ev & EV_COMBO_START) {
    ring_clear_overlay(OVL_SHUTDOWN);
    ring_clear_overlay(OVL_BATTERY);
    if (s_brightMode) bright_mode_exit();
    s_suppressGauge = false;
  }
  if (ev & EV_COMBO) { ring_show_overlay(OVL_COMBO_ACK, 0, 640); on_combo_hold(); }

  if (ring_tick(now)) {
    // Badge current for the LED budget, 10 Hz (1.18 ms per read).
    if (now - s_lastIlm >= ILM_PERIOD_MS) {
      s_lastIlm = now;
      s_load_mA = analog_load_mA();
      update_led_budget();
    } else {
      jobs(now);
      if (s_state != ST_ACTIVE) return;
    }
  }
  clk_service(now);
}

static void indicate_tick(uint32_t now) {
  g_evtButton = false;
  uint8_t ev = buttons_poll(now);

  uint16_t held = buttons_b1_held_ms(now);
  if (held >= BTN1_ON_HOLD_MS) { turn_on(); return; }
  if (held >= BTN1_HOLD_SHOW_MS) ring_show_overlay(OVL_POWER_ON, held / (BTN1_ON_HOLD_MS / 100), 200);
  if (ev & (EV_B1_PRESS | EV_B1_SHORT)) {      // a tap, or a hold given up early
    ring_clear_overlay(OVL_POWER_ON);
    s_indicateUntil = now + show_status();
  }

  if (ring_tick(now)) jobs(now);

  // Don't go off under the user's finger: wait for BTN1 to be released.
  if (!buttons_b1_down() && (int32_t)(now - s_indicateUntil) >= 0) power_off();
}

static void sleep_cycle(void) {
  sleep_until_event();
  bool pit = g_evtPit; g_evtPit = false;

  if (g_evtButton) {
    g_evtButton = false;
    if (digitalRead(PIN_BTN1) == BTN1_ACTIVE_LEVEL) { wake_to_indicate(); return; }
  }
  if (g_evtCharger || pit) {
    g_evtCharger = false;
    bool wasPG = s_prevPG;
    if (pit) bq_kick_watchdog();              // 160 s watchdog, 16 s PIT
    charger_update();
    if (s_bq.powerGood && !wasPG) { wake_to_indicate(); return; }   // just plugged in
    if (pit) { s_vbat_mV = analog_vbat_mV(); nobatt_service(SLEEP_PIT_PERIOD_S); }
  }
  // SLEEP is for USB power only. Without it (unplugged, or a ship-mode
  // attempt that failed) go to ship mode.
  if (s_bq.ok && !s_bq.powerGood) power_off();
}

// ---- Arduino entry points -------------------------------------------------------------
void setup(void) {
  power_pins_init();          // every socket load off, before anything else
  buttons_init();
  analog_init();
  Wire.begin();               // TWI0 on PB0/PB1, 10k pull-ups to SYS on the board
  Wire.setClock(100000);      // BQ24295 supports up to 400 kHz; 100 kHz is plenty
  ring_init();                // LEDs are already powered: send an all-off frame
  settings_load();
  if (ring_get_brightness_level() != BRIGHT_OFF) s_lastOnLevel = ring_get_brightness_level();
  power_irq_init();

  if (!bq_init()) s_pendingFault = FLT_I2C;
  charger_update();           // sets s_prevPG, raises the input limit if PG

  // Came out of reset: QON press after ship mode, USB plug-in, or a cell being
  // connected. Show status with the sockets off; BTN1 held for 2 s turns on.
  wake_to_indicate();
}

void loop(void) {
  uint32_t now = millis();

  // Interrupt-driven events (all states)
  if (g_evtCharger && s_state != ST_SLEEP) { g_evtCharger = false; charger_update(); }
  if (g_evtEfuseFlt) {
    g_evtEfuseFlt = false;
    if (rails_are_up() && digitalRead(PIN_EFUSE_FLT) == LOW) efuse_fault();
  }

  switch (s_state) {
    case ST_ACTIVE:   active_tick(now);   break;
    case ST_INDICATE: indicate_tick(now); break;
    case ST_SLEEP:    sleep_cycle();      break;
  }
}
