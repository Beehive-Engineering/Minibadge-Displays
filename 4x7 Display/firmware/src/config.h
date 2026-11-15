// =============================================================================
//  config.h — tunable constants. Every number here traces to a hardware value
//  or a design decision; the comment says which.
// =============================================================================
#pragma once
#include <stdint.h>

// ---- LED ring ------------------------------------------------------------------
// 29 x WS2812B-2020-V6 in one chain: top 10 (LED1-10) -> left 5 (LED11-15)
// -> bottom 10 (LED16-25) -> right 4 (LED26-29). Index 0 = LED1.
// The LEDs are powered from SYS (not SYS_FUSED), so they work with every
// socket rail off.
#define LED_COUNT               29
#define LED_TOP_FIRST           0
#define LED_LEFT_FIRST          10
#define LED_BOTTOM_FIRST        15
#define LED_RIGHT_FIRST         25
#define LED_FRAME_MS            10      // 100 fps; show() takes 0.87 ms of it

// Brightness levels, cycled in brightness mode: Low -> Med -> High -> Off.
// Values are perceptual (gamma 2.5 is applied after them), placeholders to
// tune on hardware: 96 ~ 9 % light output, 160 ~ 31 %, 255 = 100 %.
#define BRIGHT_OFF              0
#define BRIGHT_LOW              1
#define BRIGHT_MED              2
#define BRIGHT_HIGH             3
#define BRIGHTNESS_LEVELS       4
static const uint8_t BRIGHTNESS_TABLE[BRIGHTNESS_LEVELS] = { 0, 96, 160, 255 };
#define BRIGHT_DEFAULT          BRIGHT_MED
// Status overlays ignore the user level so they are always visible.
#define STATUS_LEVEL            128     // ~18 % light output

// LED current budget. With the LEDs on SYS the eFuse no longer limits them,
// so badges (eFuse max 3.96 A x 1.075 = 4.26 A) plus LEDs (29 x 36 mA =
// 1.04 A) could reach 5.3 A through the BQ24295 BATFET. Its over-current
// latch-off is 5.5 A min (SLUSBC1B Electrical Characteristics, IBATFET_OCP)
// and only a VBUS insertion clears it (8.3.5.5.3). Keep badge + LED current
// under 4.8 A whenever the battery carries load.
#define LED_MA_PER_CHANNEL      12      // WS2812B-2020-V6 constant-current sink
#define LED_BUDGET_TOTAL_MA     4800
#define LED_BUDGET_NONE         0xFFFF  // no cap (good USB power)
#define ILM_PERIOD_MS           100     // badge-current read rate for the budget

// ---- Socket clock (CLK_SOCKETS) ------------------------------------------------
// Minibadge CLK: 1 Hz alternating push-pull square wave (confirmed requirement).
#define CLK_HALF_PERIOD_MS      500

// ---- Battery voltage measurement -------------------------------------------------
// VBATT_SENSE = VBAT * R24 / (R23 + R24) = VBAT / 2 (both 1 MOhm 1%).
// ADC0 reference = internal 2.5 V (VREF.CTRLA ADC0REFSEL = 2V5), 10-bit result.
// VBAT_mV = code * 2500 * 2 / 1023.
#define VBAT_DIVIDER_RATIO      2
#define ADC_VREF_2V5_MV         2500
#define ADC_VREF_1V1_MV         1100
#define ADC_FULL_SCALE          1023

// Battery internal + path resistance used to correct a loaded reading back to
// open-circuit voltage (OCV ~= Vmeasured + I * R). Rough cell + PCM + BATFET.
// Tune after the capacity test on the real cell.
#define BATT_RINT_MOHM          80

// Thresholds (open-circuit-corrected, mV)
#define VBAT_LOW_WARN_MV        3500    // show low-battery indicator
#define VBAT_LED_BLANK_MV       3400    // WS2812B-2020-V6 min VDD is 3.3 V
#define VBAT_CUTOFF_MV          3400    // loads off, then ship mode
#define VBAT_CUTOFF_HOLD_MS     30000UL // must stay below cutoff this long

// No-cell operation (USB only). SLUSBC1B 8.3.1.2.1: with no battery attached
// the BATFET should be turned off (REG07[5]) to disable charging and
// supplement mode. Detection needs a bench check (README bring-up list).
#define VBAT_NO_BATTERY_MV      2000    // below this with USB present = no cell
#define VBAT_BATTERY_BACK_MV    2500    // above this in no-cell mode = cell fitted
#define NOBATT_DETECT_TICKS     2       // consecutive low readings before acting
#define NOBATT_REPROBE_S        64      // re-enable the charger this often, so a
                                        // cell with a tripped protection circuit
                                        // gets the charge pulse that resets it

// ---- Load current (eFuse ILM) --------------------------------------------------
// TPS2595 datasheet: I_ILM = I_OUT * G_IMON, G_IMON = 276 uA/A (typ).
// V_ILM = I_OUT * 276e-6 * R_ILM; R_ILM = R4 = 510 Ohm -> 0.1408 V/A.
// ADC1 reference = internal 1.1 V -> full scale ~7.8 A.
// With the LEDs on SYS this is badge current only.
#define ILM_UV_PER_MA           141     // 0.141 V/A = 141 uV/mA

// ---- Charger (BQ24295) ------------------------------------------------------------
#define CHARGE_CURRENT_MA       2048    // REG02 ICHG: 512..3008 mA, 64 mA steps
#define CHARGE_VOLTAGE_MV       4208    // REG04 VREG default (4.208 V); leave as is
#define WATCHDOG_KICK_MS        10000UL // BQ watchdog set to 160 s (min 112 s)
// After the ship-mode write SYS should collapse. If we are still running after
// this long, VBUS arrived (8.3.1.2.2 event 1) and we carry on as "off on USB".
#define SHIP_COLLAPSE_WAIT_MS   500

// USB Type-C sink thresholds on CC through Rd = 5.1 kOhm (USB Type-C spec,
// "vRd" voltage ranges seen by a sink). The 4.7 kOhm series resistor into the
// ADC pin carries no meaningful current, so the ADC sees the CC voltage.
#define CC_VRD_CONNECT_MV       200     // below: nothing attached on this CC
#define CC_VRD_1A5_MV           660     // >= this: source advertises 1.5 A
#define CC_VRD_3A0_MV           1230    // >= this: source advertises 3.0 A

// ---- Buttons ---------------------------------------------------------------------
#define BTN_DEBOUNCE_MS         30
#define BTN2_LONG_MS            1000    // BTN2 long press = brightness mode
#define BTN1_ON_HOLD_MS         2000    // hold power for 2 s = turn on
#define BTN1_OFF_HOLD_MS        3000    // hold power for 3 s = turn off
#define BTN1_HOLD_SHOW_MS       300     // hold animation starts after this
#define COMBO_HOLD_MS           3000    // BTN1 + BTN2 held = reserved action
#define BRIGHT_MODE_TIMEOUT_MS  4000    // brightness mode saves and exits when idle

// ---- Settings (EEPROM) -------------------------------------------------------------
#define SETTINGS_SAVE_DELAY_MS  3000    // write this long after the last change

// ---- Power states ------------------------------------------------------------------
#define INDICATE_MS             3000    // gauge / charge status while off
#define BATTERY_SHOW_MS         3000    // battery gauge overlay duration
#define CHARGE_SHOW_MS          3000    // charging / charged overlay duration
#define FAULT_SHOW_MS           5000    // fault blink code duration
#define SLEEP_PIT_PERIOD_S      16      // PIT wake interval while asleep
#define RAIL_STEP_DELAY_MS      2       // eFuse ramp ~1 ms, buck soft-start 0.8 ms
#define DRV_WAKE_US             100     // DRV8212P tWAKE, sleep -> active
