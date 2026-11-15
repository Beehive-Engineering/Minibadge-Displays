// =============================================================================
//  pins.h — ATtiny1616-M (20-pin VQFN) pin map for the 4x7 Minibadge Display
// =============================================================================
//
//  Source of truth: schematic "4x7 Display.kicad_sch", Rev R1 (2026-11-11 PDF).
//  Pin capabilities: ATtiny1614/16/17 datasheet DS40002204A, Table 5-1
//  "I/O Multiplexing and Considerations".
//
//  Legend for the "Caps" column:
//    A0 = ADC0 input (AINn)       A1 = ADC1 input (AINn)
//    AS = fully asynchronous pin-change detection (Px2 / Px6 only). These can
//         wake the CPU from power-down on any edge, even very short pulses.
//         Other pins can only wake on BOTHEDGES or LEVEL while clocks are off.
//    I2C, UART, TCA = hardware peripheral pin options
//
//  ┌──────┬───────┬────────────────┬──────┬───────────┬─────────────────────────────────────────┐
//  │ Port │ VQFN# │ Net            │ Dir  │ Caps      │ Notes                                   │
//  ├──────┼───────┼────────────────┼──────┼───────────┼─────────────────────────────────────────┤
//  │ PA0  │  19   │ UPDI           │  —   │ UPDI      │ Programming only (J3). Fixed.           │
//  │ PA1  │  20   │ CC1_SENSE      │ in   │ A0:AIN1   │ USB-C CC1 via R20 4.7k, Rd R18 5.1k     │
//  │ PA2  │   1   │ CC2_SENSE      │ in   │ A0:AIN2 AS│ USB-C CC2 via R21 4.7k, Rd R19 5.1k     │
//  │ PA3  │   2   │ LED_DATA       │ out  │ A0:AIN3   │ WS2812B-2020-V6 chain DIN (29 LEDs,     │
//  │      │       │                │      │           │ powered from SYS, same rail as the MCU) │
//  │ PA4  │   5   │ VBATT_SENSE    │ in   │ A0:AIN4   │ +BATT / 2 (R23/R24 1M/1M, C19 100n)     │
//  │ PA5  │   6   │ (spare)        │  —   │ A0:AIN5   │ Unconnected; input buffer disabled      │
//  │ PA6  │   7   │ (spare)        │  —   │ A0:AIN6 AS│ Unconnected; input buffer disabled.     │
//  │      │       │                │      │           │ Async: a better home for BTN1 if moved  │
//  │ PA7  │   8   │ BTN2           │ in   │ A0:AIN7   │ LED button, to GND, internal pull-up    │
//  │ PB0  │  14   │ SCL            │ i2c  │ I2C SCL   │ TWI0 default. 10k pull-up R13 to SYS    │
//  │ PB1  │  13   │ SDA            │ i2c  │ I2C SDA   │ TWI0 default. 10k pull-up R12 to SYS    │
//  │ PB2  │  12   │ CHG_INT        │ in   │ AS        │ BQ24295 INT (open-drain, 256 us low     │
//  │      │       │                │      │           │ pulse). 10k pull-up R11 to SYS          │
//  │ PB3  │  11   │ BTN1           │ in   │ —         │ Power/QON button, ACTIVE-HIGH (from     │
//  │      │       │                │      │           │ +BATT via R16 1k, R17 100k). Pull-down  │
//  │      │       │                │      │           │ is the BQ24295's internal 1M on QON.    │
//  │ PB4  │  10   │ CLK            │ out  │ A0:AIN9   │ DRV8212P IN2. TCA0 WO1 (alternate) if   │
//  │      │       │                │      │ TCA WO1alt│ CLK ever moves to a hardware timer.     │
//  │ PB5  │   9   │ CLK_EN         │ out  │ A0:AIN8   │ DRV8212P nSLEEP (internal pull-down)    │
//  │ PC0  │  15   │ EFUSE_EN       │ out  │ A1:AIN6   │ Top of eFuse EN/UVLO divider (R5 180k / │
//  │      │       │                │      │           │ R6 100k). High = on (UVLO 3.08/3.36 V)  │
//  │ PC1  │  16   │ LOAD_ISENSE    │ in   │ A1:AIN7   │ eFuse ILM via R25 1k. 0.141 V/A         │
//  │ PC2  │  17   │ EFUSE_FLT      │ in   │ A1:AIN8 AS│ eFuse /FLT, open-drain, R7 10k to SYS   │
//  │ PC3  │  18   │ BUCK_EN        │ out  │ A1:AIN9   │ SY8816 EN via R8 100k, R3 1M to GND     │
//  └──────┴───────┴────────────────┴──────┴───────────┴─────────────────────────────────────────┘
//
//  ADC1 channel numbers for PC0–PC3 are read from Table 5-1; confirm against
//  the datasheet before relying on LOAD_ISENSE readings (see analog.cpp).
//
//  Safe state at reset (all pins are inputs / Hi-Z until setup() runs):
//    EFUSE_EN : R6 100k pulls EN/UVLO low   -> eFuse off  -> SYS_FUSED off
//    BUCK_EN  : R3 1M pulls EN low          -> buck off   -> +3.3V off
//    CLK_EN   : DRV8212P internal pull-down -> bridge asleep, outputs Hi-Z
//    CLK      : DRV8212P internal pull-down on IN2
//    LED_DATA : LEDs are on SYS, so they power up with the MCU. A WS2812 with
//               no data stays dark; setup() sends an all-off frame anyway.
//  So the board powers up with every socket load off, regardless of firmware.
// =============================================================================
#pragma once
#include <Arduino.h>

// ---- Programming -------------------------------------------------------------
// PA0 is UPDI; never touch it in firmware.

// ---- USB-C configuration-channel sensing (ADC0) ------------------------------
#define PIN_CC1_SENSE       PIN_PA1
#define ADC0_MUX_CC1        ADC_MUXPOS_AIN1_gc
#define PIN_CC2_SENSE       PIN_PA2
#define ADC0_MUX_CC2        ADC_MUXPOS_AIN2_gc

// ---- Battery voltage (ADC0) ---------------------------------------------------
#define PIN_VBATT_SENSE     PIN_PA4
#define ADC0_MUX_VBATT      ADC_MUXPOS_AIN4_gc

// ---- Load current from eFuse ILM (ADC1) ---------------------------------------
#define PIN_LOAD_ISENSE     PIN_PC1
#define ADC1_MUX_ILOAD      ADC_MUXPOS_AIN7_gc   // PC1 = ADC1 AIN7 (verify, Table 5-1)

// ---- LED ring -----------------------------------------------------------------
#define PIN_LED_DATA        PIN_PA3

// ---- I2C to BQ24295 (TWI0 default pins, used by Wire) -------------------------
#define PIN_SCL             PIN_PB0
#define PIN_SDA             PIN_PB1

// ---- Interrupt / status inputs ------------------------------------------------
#define PIN_CHG_INT         PIN_PB2   // active-low pulse, async pin
#define PIN_EFUSE_FLT       PIN_PC2   // active-low, latched by eFuse, async pin

// ---- Buttons ------------------------------------------------------------------
#define PIN_BTN1            PIN_PB3   // power / QON — ACTIVE HIGH, no internal pull
#define BTN1_ACTIVE_LEVEL   HIGH
#define PIN_BTN2            PIN_PA7   // LEDs: pattern / brightness — active low, internal pull-up

// ---- Power-rail enables (outputs) ----------------------------------------------
#define PIN_EFUSE_EN        PIN_PC0
#define PIN_BUCK_EN         PIN_PC3
#define PIN_CLK_EN          PIN_PB5

// ---- Socket clock -------------------------------------------------------------
// DRV8212P: IN1 is tied high (SYS_FUSED), IN2 = this pin, OUT1 = CLK_SOCKETS.
// With IN1 = 1: IN2 = 0 -> OUT1 high (forward); IN2 = 1 -> OUT1 low (brake).
// So CLK_SOCKETS is the INVERSE of this pin. clk_set() in power.cpp hides that.
#define PIN_CLK             PIN_PB4
