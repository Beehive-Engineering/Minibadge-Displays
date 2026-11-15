// =============================================================================
//  settings.h — brightness level and pattern, kept in EEPROM
//
//  On battery "off" is ship mode: the MCU loses power, so anything that should
//  survive has to be in EEPROM. The values themselves live in ring.cpp; this
//  module only loads them at boot and writes them back when they change.
// =============================================================================
#pragma once
#include <stdint.h>

void settings_load(void);                 // apply stored values (or defaults) to the ring
void settings_mark_dirty(uint32_t nowMs); // a value changed; write after SETTINGS_SAVE_DELAY_MS
void settings_service(uint32_t nowMs);    // call regularly; does the delayed write
void settings_flush(void);                // write now if anything changed (before power-off)
