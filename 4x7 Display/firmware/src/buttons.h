// =============================================================================
//  buttons.h — debounced events for the two buttons
//
//  BTN1 (power): the decoder reports press and short release; main.cpp reads
//    the hold time itself because the threshold depends on the state
//    (2 s to turn on, 3 s to turn off).
//  BTN2 (LEDs): short = released before BTN2_LONG_MS, long fires once while held.
//  Both held: each button's own events are cancelled; COMBO fires once after
//    COMBO_HOLD_MS.
// =============================================================================
#pragma once
#include <stdint.h>
#include <stdbool.h>

// Event bits. Several can be set in one poll.
#define EV_B1_PRESS     0x01   // debounced press
#define EV_B1_SHORT     0x02   // released, and nothing consumed the press
#define EV_B2_PRESS     0x04
#define EV_B2_SHORT     0x08   // released before BTN2_LONG_MS
#define EV_B2_LONG      0x10   // held for BTN2_LONG_MS
#define EV_COMBO_START  0x20   // both buttons are now down
#define EV_COMBO        0x40   // both held for COMBO_HOLD_MS

void     buttons_init(void);
uint8_t  buttons_poll(uint32_t nowMs);                         // reads the pins
uint8_t  buttons_decode(uint32_t nowMs, bool b1Down, bool b2Down); // pure logic

// Take the current pin levels as the debounced state without raising events.
// A button that is already down counts as pressed from now, so a hold that
// started before the MCU was awake (QON wake, wake from sleep) still works.
void     buttons_reset(uint32_t nowMs);

// Cancel the current press on both buttons: no short, long or hold from it.
void     buttons_ignore_until_release(void);

bool     buttons_b1_down(void);
uint16_t buttons_b1_held_ms(uint32_t nowMs);   // 0 if up or the press was consumed
