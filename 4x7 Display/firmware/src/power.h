// =============================================================================
//  power.h — rail sequencing, socket clock, sleep, wake sources
// =============================================================================
#pragma once
#include <stdint.h>
#include <stdbool.h>

// Wake / event flags set from interrupts, consumed by main.cpp.
extern volatile bool g_evtButton;    // BTN1 edge
extern volatile bool g_evtCharger;   // BQ24295 INT pulse
extern volatile bool g_evtEfuseFlt;  // eFuse /FLT asserted
extern volatile bool g_evtPit;       // RTC periodic interrupt (sleep housekeeping)

void power_pins_init(void);          // drive every output to its safe level
void power_irq_init(void);           // attach BTN1 / CHG_INT / EFUSE_FLT interrupts

// Socket rails: eFuse (VBATT pins) -> buck (+3.3V) -> CLK driver.
// The LED ring is on SYS and does not depend on these.
bool rails_up(void);                 // false if the eFuse reports a fault
void rails_down(void);               // reverse order; also clears an eFuse latch
bool rails_are_up(void);

void clk_set(bool socketLevelHigh);  // drive CLK_SOCKETS (handles inversion)
void clk_service(uint32_t nowMs);    // toggle CLK at CLK_HALF_PERIOD_MS

void sleep_until_event(void);        // power-down until button/charger/PIT
