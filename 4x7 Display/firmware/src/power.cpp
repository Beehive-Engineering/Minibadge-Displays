// =============================================================================
//  power.cpp — power-rail sequencing, socket clock, sleep
//
//  Power tree (schematic Rev R1):
//    USB-C -> BQ24295 -> SYS ─┬─ ATtiny1616 (always on while SYS exists)
//                             ├─ LEDs (29 x WS2812B), always powered with the MCU
//                             └─ TPS259530 eFuse (EFUSE_EN) -> SYS_FUSED ─┬─ VBATT socket pins
//                                                                          ├─ DRV8212P VCC/IN1
//                                                                          └─ SY8816 buck (BUCK_EN) -> +3.3V
//                                                                                ├─ 3.3 V socket pins
//                                                                                └─ DRV8212P VM (CLK swing)
//  Order up:   EFUSE_EN -> 2 ms -> BUCK_EN -> 2 ms -> CLK idle -> CLK_EN -> >=100 us
//  Order down: CLK stop -> CLK_EN -> BUCK_EN -> EFUSE_EN
//  Reasons are given at each step below.
//
//  The LEDs moved from SYS_FUSED to SYS so status can be shown with every
//  socket rail off. They share the MCU's supply, so LED_DATA can no longer
//  back-power LED1 and the rails don't need to blank the ring.
// =============================================================================
#include <Arduino.h>
#include <avr/sleep.h>
#include "power.h"
#include "pins.h"
#include "config.h"

volatile bool g_evtButton   = false;
volatile bool g_evtCharger  = false;
volatile bool g_evtEfuseFlt = false;
volatile bool g_evtPit      = false;

static bool     s_railsUp   = false;
static bool     s_clkLevel  = false;
static uint32_t s_clkLastMs = 0;

// ---- Pin setup -------------------------------------------------------------------
void power_pins_init(void) {
  // Outputs, driven to the "everything off" state the pull resistors already
  // hold. Writing the level before switching to output avoids a glitch.
  digitalWrite(PIN_EFUSE_EN, LOW);  pinMode(PIN_EFUSE_EN, OUTPUT);
  digitalWrite(PIN_BUCK_EN,  LOW);  pinMode(PIN_BUCK_EN,  OUTPUT);
  digitalWrite(PIN_CLK_EN,   LOW);  pinMode(PIN_CLK_EN,   OUTPUT);
  digitalWrite(PIN_CLK,      LOW);  pinMode(PIN_CLK,      OUTPUT);
  digitalWrite(PIN_LED_DATA, LOW);  pinMode(PIN_LED_DATA, OUTPUT);

  // Inputs with external pull-ups (R11, R7 to SYS): no internal pull-up.
  pinMode(PIN_CHG_INT,   INPUT);
  pinMode(PIN_EFUSE_FLT, INPUT);
  // BTN1 is active-high from +BATT through R16; the pull-down is the
  // BQ24295's internal 1 MOhm on QON (seen through R17 100k). No internal pull.
  pinMode(PIN_BTN1,      INPUT);

  // PA5 and PA6 are unconnected in Rev R1. A floating pin with its digital
  // input buffer on draws extra current, which matters in power-down.
  PORTA.PIN5CTRL = PORT_ISC_INPUT_DISABLE_gc;
  PORTA.PIN6CTRL = PORT_ISC_INPUT_DISABLE_gc;
}

// ---- Interrupts ------------------------------------------------------------------
// tinyAVR 1-series: only Px2/Px6 are fully asynchronous. Other pins can wake
// the CPU from power-down only with BOTHEDGES or LEVEL sense (datasheet,
// PORT chapter, "Asynchronous Sensing Pin Properties").
//   BTN1      on PB3 (not async) -> CHANGE (= BOTHEDGES)
//   CHG_INT   on PB2 (async)     -> FALLING; the 256 us pulse is caught asleep
//   EFUSE_FLT on PC2 (async)     -> FALLING
static void isr_button(void)   { g_evtButton   = true; }
static void isr_charger(void)  { g_evtCharger  = true; }
static void isr_efuseflt(void) { g_evtEfuseFlt = true; }

// RTC Periodic Interrupt Timer runs from the internal 32 kHz ULP oscillator
// (1.024 kHz tap) and keeps running in power-down. We use it to wake every
// SLEEP_PIT_PERIOD_S seconds to kick the charger watchdog and count idle time.
ISR(RTC_PIT_vect) {
  RTC.PITINTFLAGS = RTC_PI_bm;   // clear flag (write 1)
  g_evtPit = true;
}

void power_irq_init(void) {
  attachInterrupt(digitalPinToInterrupt(PIN_BTN1),      isr_button,   CHANGE);
  attachInterrupt(digitalPinToInterrupt(PIN_CHG_INT),   isr_charger,  FALLING);
  attachInterrupt(digitalPinToInterrupt(PIN_EFUSE_FLT), isr_efuseflt, FALLING);

  // RTC PIT: CLKSEL = INT1K (1.024 kHz from OSCULP32K).
  // PERIOD = CYC16384 -> 16 s. Wait for PITCTRLA sync before writing.
  RTC.CLKSEL = RTC_CLKSEL_INT1K_gc;
  while (RTC.PITSTATUS & RTC_CTRLBUSY_bm) { }
  RTC.PITCTRLA   = RTC_PERIOD_CYC16384_gc | RTC_PITEN_bm;
  RTC.PITINTCTRL = RTC_PI_bm;
}

// ---- Rails -----------------------------------------------------------------------
bool rails_are_up(void) { return s_railsUp; }

bool rails_up(void) {
  if (s_railsUp) return true;

  // 1) eFuse on. Its dVdt cap (C4 10 nF) ramps SYS_FUSED at ~4.2 V/ms, so it
  //    reaches full voltage in ~1 ms. This powers the VBATT pins, the CLK
  //    driver logic and the buck input. FLT is high (R7) unless it faults.
  digitalWrite(PIN_EFUSE_EN, HIGH);
  delay(RAIL_STEP_DELAY_MS);
  if (digitalRead(PIN_EFUSE_FLT) == LOW) { rails_down(); return false; }

  // 2) Buck on, only after SYS_FUSED is up: the SY8816 must see its input
  //    before EN or EN back-feeds through its ESD diode (limited by R8 100k).
  //    Internal soft-start ~0.8 ms (SY8816 datasheet, tSS).
  digitalWrite(PIN_BUCK_EN, HIGH);
  delay(RAIL_STEP_DELAY_MS);

  // 3) Wake the DRV8212P only once +3.3V (its VM) exists. Set IN2 to give
  //    CLK_SOCKETS a defined idle level first, then nSLEEP high and wait
  //    tWAKE = 100 us (DRV8212P datasheet, "Turnon time").
  clk_set(false);
  digitalWrite(PIN_CLK_EN, HIGH);
  delayMicroseconds(DRV_WAKE_US);

  s_railsUp   = true;
  s_clkLastMs = millis();
  return true;
}

void rails_down(void) {
  // 1) Stop the clock in a known state, then sleep the bridge (outputs Hi-Z)
  //    so nothing drives CLK into badges whose 3.3 V is about to drop.
  clk_set(false);
  digitalWrite(PIN_CLK_EN, LOW);
  digitalWrite(PIN_CLK,    LOW);   // IN2 low; with VCC gone, keep inputs low

  // 2) Buck off: +3.3V decays.
  digitalWrite(PIN_BUCK_EN, LOW);

  // 3) eFuse off: SYS_FUSED (VBATT pins, DRV logic) off.
  //    Re-enabling EN also clears a latched eFuse fault (TPS2595 Table 2).
  digitalWrite(PIN_EFUSE_EN, LOW);

  s_railsUp = false;
}

// ---- Socket clock ----------------------------------------------------------------
// DRV8212P PWM interface with IN1 = 1 (tied high): IN2 = 0 -> OUT1 high,
// IN2 = 1 -> OUT1 low (brake, low-side on). So the pin is the inverse of CLK_SOCKETS.
// (Confirm against the DRV8212P truth table before bring-up.)
void clk_set(bool socketLevelHigh) {
  s_clkLevel = socketLevelHigh;
  digitalWrite(PIN_CLK, socketLevelHigh ? LOW : HIGH);
}

void clk_service(uint32_t nowMs) {
  if (!s_railsUp) return;
  if (nowMs - s_clkLastMs >= CLK_HALF_PERIOD_MS) {
    s_clkLastMs += CLK_HALF_PERIOD_MS;
    clk_set(!s_clkLevel);
  }
}

// ---- Sleep -----------------------------------------------------------------------
// Power-down: all clocks stop except OSCULP32K (RTC/PIT). Wake sources:
// BTN1, CHG_INT, EFUSE_FLT (pin interrupts) and the PIT.
// Typical draw here: ATtiny power-down + PIT ~1–2 uA, BQ24295 battery-only
// quiescent (datasheet IBAT, "BATFET on, no VBUS"), plus 2 uA in the VBAT divider.
void sleep_until_event(void) {
  set_sleep_mode(SLEEP_MODE_PWR_DOWN);
  cli();
  if (!(g_evtButton || g_evtCharger || g_evtEfuseFlt || g_evtPit)) {
    sleep_enable();
    sei();            // the instruction after SEI always executes: no lost wake
    sleep_cpu();
    sleep_disable();
  }
  sei();
}
