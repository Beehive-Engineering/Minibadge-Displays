// =============================================================================
//  buttons.cpp — polling debounce and event decoding. BTN1 is active-high
//  (QON circuit), BTN2 is active-low with the internal pull-up.
// =============================================================================
#include <Arduino.h>
#include "buttons.h"
#include "pins.h"
#include "config.h"

struct Btn {
  bool     stable;        // debounced "pressed"
  bool     raw;
  bool     consumed;      // this press already produced its action (or was cancelled)
  uint32_t changedMs;
  uint32_t pressedMs;
};

static Btn      s_b1, s_b2;
static bool     s_combo, s_comboFired;
static uint32_t s_comboMs;

static bool b1_pin(void) { return digitalRead(PIN_BTN1) == BTN1_ACTIVE_LEVEL; }
static bool b2_pin(void) { return digitalRead(PIN_BTN2) == LOW; }

void buttons_init(void) {
  // BTN1: plain input (configured in power_pins_init; external pull-down).
  pinMode(PIN_BTN2, INPUT_PULLUP);   // SW2 to GND
}

static void reset_one(Btn &b, bool down, uint32_t now) {
  b.stable = b.raw = down;
  b.consumed = false;
  b.changedMs = b.pressedMs = now;
}

void buttons_reset(uint32_t now) {
  reset_one(s_b1, b1_pin(), now);
  reset_one(s_b2, b2_pin(), now);
  s_combo = false;
}

void buttons_ignore_until_release(void) { s_b1.consumed = s_b2.consumed = true; }

// Returns +1 on debounced press, -1 on debounced release, 0 otherwise.
static int8_t debounce(Btn &b, bool down, uint32_t now) {
  if (down != b.raw) { b.raw = down; b.changedMs = now; }
  if (b.raw != b.stable && (now - b.changedMs) >= BTN_DEBOUNCE_MS) {
    b.stable = b.raw;
    if (b.stable) { b.pressedMs = now; b.consumed = false; return +1; }
    return -1;
  }
  return 0;
}

bool buttons_b1_down(void) { return s_b1.stable; }

uint16_t buttons_b1_held_ms(uint32_t now) {
  if (!s_b1.stable || s_b1.consumed) return 0;
  uint32_t held = now - s_b1.pressedMs;
  return held > 0xFFFF ? 0xFFFF : (uint16_t)held;
}

uint8_t buttons_decode(uint32_t now, bool b1Down, bool b2Down) {
  uint8_t ev = 0;
  int8_t e1 = debounce(s_b1, b1Down, now);
  int8_t e2 = debounce(s_b2, b2Down, now);
  if (e1 > 0) ev |= EV_B1_PRESS;
  if (e2 > 0) ev |= EV_B2_PRESS;

  // Both down: the gesture belongs to the combo, whichever was pressed first.
  if (s_b1.stable && s_b2.stable) {
    if (!s_combo) {
      s_combo = true; s_comboFired = false; s_comboMs = now;
      s_b1.consumed = s_b2.consumed = true;
      ev |= EV_COMBO_START;
    } else if (!s_comboFired && now - s_comboMs >= COMBO_HOLD_MS) {
      s_comboFired = true;
      ev |= EV_COMBO;
    }
  } else {
    s_combo = false;
  }

  if (e1 < 0 && !s_b1.consumed) ev |= EV_B1_SHORT;
  if (e2 < 0 && !s_b2.consumed) ev |= EV_B2_SHORT;
  if (s_b2.stable && !s_b2.consumed && now - s_b2.pressedMs >= BTN2_LONG_MS) {
    s_b2.consumed = true;
    ev |= EV_B2_LONG;
  }
  return ev;
}

uint8_t buttons_poll(uint32_t now) { return buttons_decode(now, b1_pin(), b2_pin()); }
