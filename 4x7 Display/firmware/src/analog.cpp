// =============================================================================
//  analog.cpp — direct ADC0 / ADC1 / VREF register access
//
//  ATtiny1614/16/17 datasheet DS40002204A:
//    "VREF" chapter — internal references, separate selects for ADC0/ADC1
//    "ADC" chapter  — CTRLA..CTRLE, SAMPCTRL, MUXPOS, COMMAND, RES
//  The ATtiny1616 has two identical ADCs. ADC0 serves Port A/B pins
//  (CC1, CC2, VBATT); ADC1 serves PA4–PA7 and Port C (LOAD_ISENSE on PC1).
//
//  We avoid analogRead() so the reference and sample timing are explicit, and
//  so ADC1 (which the Arduino API doesn't expose) works the same way.
// =============================================================================
#include <Arduino.h>
#include "analog.h"
#include "pins.h"
#include "config.h"

// ---- Generic single conversion on either ADC ------------------------------------
//
// Settings, and why:
//  CTRLA  RESSEL=0 (10-bit), ENABLE=1
//  CTRLB  SAMPNUM = ACC16: hardware accumulates 16 samples, we divide by 16.
//         Averages out LED/buck noise without a software loop.
//  CTRLC  SAMPCAP=1 (recommended for reference >= 1 V, ADC chapter, CTRLC),
//         REFSEL=INTREF, PRESC=DIV16 -> 10 MHz / 16 = 625 kHz ADC clock
//         (within the 50 kHz–1.5 MHz range for full 10-bit accuracy).
//  CTRLD  INITDLY = 32 CLK_ADC: lets the internal reference settle after enable.
//  SAMPCTRL = 31: longest sample time. The battery divider is 500 kOhm source
//         impedance; C19 (100 nF) at the pin supplies the charge, but a long
//         sample time costs nothing here and helps the 1 kOhm/4.7 kOhm sources.
static uint16_t adc_convert(ADC_t *adc, uint8_t muxpos) {
  adc->CTRLA    = 0;                                   // off while configuring
  adc->CTRLB    = ADC_SAMPNUM_ACC16_gc;
  adc->CTRLC    = ADC_SAMPCAP_bm | ADC_REFSEL_INTREF_gc | ADC_PRESC_DIV16_gc;
  adc->CTRLD    = ADC_INITDLY_DLY32_gc;
  adc->SAMPCTRL = 31;
  adc->MUXPOS   = muxpos;
  adc->CTRLA    = ADC_ENABLE_bm;                       // 10-bit, single conversion
  adc->INTFLAGS = ADC_RESRDY_bm;                       // clear stale flag
  adc->COMMAND  = ADC_STCONV_bm;
  while (!(adc->INTFLAGS & ADC_RESRDY_bm)) { }         // 16 x (33 sample + 13 convert)
                                                       // cycles @625 kHz = 1.18 ms
  uint16_t acc = adc->RES;                             // sum of 16 samples
  adc->CTRLA    = 0;                                   // off between reads (saves power)
  return acc >> 4;                                     // 0..1023
}

void analog_init(void) {
  // VREF.CTRLA ADC0REFSEL = 2.5 V: VBATT (max 4.35/2 = 2.18 V) and CC (max ~2 V)
  //   both fit under 2.5 V.
  // VREF.CTRLC ADC1REFSEL = 1.1 V: LOAD_ISENSE is 0.141 V/A, so 4 A = 0.56 V;
  //   1.1 V full scale gives ~7.6 mA per LSB.
  // (Register/field names per the device header; verify they match
  //  the VREF register description in DS40002204A for your toolchain version.)
  VREF.CTRLA = (VREF.CTRLA & ~VREF_ADC0REFSEL_gm) | VREF_ADC0REFSEL_2V5_gc;
  VREF.CTRLC = (VREF.CTRLC & ~VREF_ADC1REFSEL_gm) | VREF_ADC1REFSEL_1V1_gc;

  // Analog pins: disable the digital input buffer (PINnCTRL ISC = INPUT_DISABLE)
  // so a mid-rail voltage doesn't cause extra current in the input stage.
  PORTA.PIN1CTRL = PORT_ISC_INPUT_DISABLE_gc;   // CC1_SENSE
  PORTA.PIN2CTRL = PORT_ISC_INPUT_DISABLE_gc;   // CC2_SENSE
  PORTA.PIN4CTRL = PORT_ISC_INPUT_DISABLE_gc;   // VBATT_SENSE
  PORTC.PIN1CTRL = PORT_ISC_INPUT_DISABLE_gc;   // LOAD_ISENSE
}

uint16_t analog_vbat_mV(void) {
  uint32_t code = adc_convert(&ADC0, ADC0_MUX_VBATT);
  return (uint16_t)(code * ADC_VREF_2V5_MV * VBAT_DIVIDER_RATIO / ADC_FULL_SCALE);
}

uint16_t analog_load_mA(void) {
  uint32_t code = adc_convert(&ADC1, ADC1_MUX_ILOAD);
  uint32_t uV   = code * ADC_VREF_1V1_MV * 1000UL / ADC_FULL_SCALE;
  return (uint16_t)(uV / ILM_UV_PER_MA);
}

uint16_t analog_cc_mV(uint8_t which) {
  uint32_t code = adc_convert(&ADC0, which == 1 ? ADC0_MUX_CC1 : ADC0_MUX_CC2);
  return (uint16_t)(code * ADC_VREF_2V5_MV / ADC_FULL_SCALE);
}

// USB Type-C: the source's Rp pulls the connected CC line up; our Rd (5.1 kOhm)
// pulls it down. The resulting voltage tells us what current the source offers.
// Only one CC line is connected (the other floats near 0 V), so take the max.
CcAdvert analog_cc_advert(void) {
  uint16_t v1 = analog_cc_mV(1), v2 = analog_cc_mV(2);
  uint16_t v  = v1 > v2 ? v1 : v2;
  if (v < CC_VRD_CONNECT_MV) return CC_NONE;
  if (v < CC_VRD_1A5_MV)     return CC_DEFAULT;
  if (v < CC_VRD_3A0_MV)     return CC_1A5;
  return CC_3A0;
}

// The divider measures the cell terminal voltage, which sags under load by
// I * R_internal. Adding that back estimates the open-circuit voltage, which
// is what the state-of-charge curve below is based on.
// load_mA is the eFuse output (badges). LED current on SYS is not measured,
// so the estimate reads slightly low while the ring is bright.
uint16_t vbat_ocv_mV(uint16_t vbat_mV, uint16_t load_mA) {
  return vbat_mV + (uint16_t)((uint32_t)load_mA * BATT_RINT_MOHM / 1000UL);
}

// Generic 1S LiPo open-circuit-voltage curve (approximate). Replace with
// numbers from the capacity test of the actual Bihuade 8080130 cell.
static const uint16_t OCV_MV[]  = { 3300, 3400, 3500, 3600, 3650, 3700, 3750, 3800, 3900, 4000, 4100, 4200 };
static const uint8_t  OCV_PCT[] = {    0,    3,    8,   15,   25,   35,   45,   55,   68,   80,   90,  100 };

uint8_t vbat_to_percent(uint16_t mv) {
  const uint8_t n = sizeof(OCV_MV) / sizeof(OCV_MV[0]);
  if (mv <= OCV_MV[0])     return 0;
  if (mv >= OCV_MV[n - 1]) return 100;
  for (uint8_t i = 1; i < n; i++) {
    if (mv < OCV_MV[i]) {   // linear interpolation between table points
      uint16_t span = OCV_MV[i] - OCV_MV[i - 1];
      uint16_t into = mv - OCV_MV[i - 1];
      return OCV_PCT[i - 1] + (uint8_t)((uint32_t)(OCV_PCT[i] - OCV_PCT[i - 1]) * into / span);
    }
  }
  return 100;
}
