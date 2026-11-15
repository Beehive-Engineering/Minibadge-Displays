// =============================================================================
//  settings.cpp — EEPROM layout:
//    0  magic (SETTINGS_MAGIC)
//    1  brightness level (0..BRIGHTNESS_LEVELS-1)
//    2  pattern (0..PAT_COUNT-1)
//    3  check = brightness ^ pattern ^ SETTINGS_MAGIC
//  EEPROM.update() only writes a cell whose value differs, and writes happen
//  only after a user change, so wear is negligible (100k cycles per cell).
//  The BOD fuse (2.6 V, platformio.ini) keeps a write from running in brown-out.
// =============================================================================
#include <Arduino.h>
#include <EEPROM.h>
#include "settings.h"
#include "config.h"
#include "ring.h"

#define SETTINGS_MAGIC  0xB7

static bool     s_dirty   = false;
static uint32_t s_dirtyMs = 0;

void settings_load(void) {
  uint8_t b = EEPROM.read(1), p = EEPROM.read(2);
  bool ok = EEPROM.read(0) == SETTINGS_MAGIC &&
            EEPROM.read(3) == (uint8_t)(b ^ p ^ SETTINGS_MAGIC) &&
            b < BRIGHTNESS_LEVELS && p < PAT_COUNT;
  ring_set_brightness_level(ok ? b : BRIGHT_DEFAULT);
  ring_set_pattern(ok ? (Pattern)p : PAT_SOLID);
}

void settings_mark_dirty(uint32_t now) { s_dirty = true; s_dirtyMs = now; }

void settings_flush(void) {
  if (!s_dirty) return;
  s_dirty = false;
  uint8_t b = ring_get_brightness_level(), p = ring_get_pattern();
  EEPROM.update(0, SETTINGS_MAGIC);
  EEPROM.update(1, b);
  EEPROM.update(2, p);
  EEPROM.update(3, (uint8_t)(b ^ p ^ SETTINGS_MAGIC));
}

void settings_service(uint32_t now) {
  if (s_dirty && now - s_dirtyMs >= SETTINGS_SAVE_DELAY_MS) settings_flush();
}
