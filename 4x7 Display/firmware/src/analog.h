// =============================================================================
//  analog.h — battery voltage, USB-C CC advertisement, and load current
// =============================================================================
#pragma once
#include <stdint.h>

enum CcAdvert : uint8_t {
  CC_NONE = 0,     // no Type-C source (or A-to-C cable: CC left to the cable's Rp)
  CC_DEFAULT,      // default USB power (500/900 mA) — leave BC1.2 result alone
  CC_1A5,          // source advertises 1.5 A
  CC_3A0           // source advertises 3.0 A
};

void     analog_init(void);
uint16_t analog_vbat_mV(void);          // measured at +BATT (loaded)
uint16_t analog_load_mA(void);          // eFuse output current (SYS_FUSED)
uint16_t analog_cc_mV(uint8_t which);   // which = 1 or 2
CcAdvert analog_cc_advert(void);        // higher of CC1/CC2
uint16_t vbat_ocv_mV(uint16_t vbat_mV, uint16_t load_mA); // IR-corrected
uint8_t  vbat_to_percent(uint16_t ocv_mV);
