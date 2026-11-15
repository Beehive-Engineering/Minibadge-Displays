// =============================================================================
//  ring.h — LED ring: patterns (user-selected) and overlays (status, on top)
//
//  The LEDs are on SYS, so the ring can be drawn in any state while the MCU
//  is awake. None of the visuals have been seen on hardware yet.
// =============================================================================
#pragma once
#include <stdint.h>
#include <stdbool.h>

// Base patterns, cycled by a BTN2 short press. "Off" is a brightness level,
// not a pattern. Keep them slow and ambient: the badges are the exhibit.
enum Pattern : uint8_t {
  PAT_SOLID = 0,    // warm white
  PAT_GRADIENT,     // two-hue blend around the ring, drifting slowly
  PAT_RAINBOW,      // full hue wheel rotating around the ring
  PAT_COMET,        // anti-aliased head with a fading tail
  PAT_TWINKLE,      // dim base with individual LEDs swelling and fading
  PAT_BREATHE,      // whole ring fades in and out
  PAT_FIRE,         // warm flicker, strongest on the bottom edge
  PAT_COUNT
};

// Status overlays drawn over (or instead of) the pattern.
// Enum order = priority: a new overlay replaces the current one only if it is
// higher, or the current one has expired. Requesting the overlay that is
// already showing just updates its parameter and deadline.
// Red blinking and fill sweeps are reserved for these; patterns must not
// look like them.
enum Overlay : uint8_t {
  OVL_NONE = 0,
  OVL_LOW_BATTERY,  // one red LED pulsing every 2 s over the pattern
  OVL_BRIGHTNESS,   // brightness mode: white corners, pattern pulses (see ring_tick)
  OVL_PATTERN_SEL,  // white dots on the top edge: pattern number (param = index)
  OVL_COMBO_ACK,    // cyan flashes: BTN1 + BTN2 hold recognised
  OVL_BATTERY,      // battery gauge: fill to % (green / amber / red)
  OVL_CHARGING,     // green fill to %, leading LED breathing
  OVL_CHARGED,      // solid dim green
  OVL_POWER_ON,     // white grows out from top centre over the turn-on hold (param = %)
  OVL_SHUTDOWN,     // white shrinks back to top centre over the turn-off hold (param = %)
  OVL_FAULT         // red blink code (param = fault number)
};

void    ring_init(void);
bool    ring_tick(uint32_t nowMs);              // call every loop; true when a frame was just sent
void    ring_blank_now(void);                   // immediate all-off, LED_DATA left low

void    ring_set_pattern(Pattern p);
Pattern ring_get_pattern(void);
void    ring_set_brightness_level(uint8_t level);  // BRIGHT_OFF..BRIGHT_HIGH
uint8_t ring_get_brightness_level(void);

// Upper limit for LED current in mA; LED_BUDGET_NONE = uncapped, 0 = dark.
void    ring_set_budget_mA(uint16_t mA);

// Overlays carry one parameter: battery %, fault code, hold progress % or pattern index.
void    ring_show_overlay(Overlay o, uint8_t param, uint16_t durationMs); // 0 = until cleared
void    ring_clear_overlay(Overlay o);
