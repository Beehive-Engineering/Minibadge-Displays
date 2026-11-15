# 4x7 Minibadge Display — main-board firmware

ATtiny1616 @ 10 MHz, megaTinyCore on PlatformIO.

**Hardware assumption:** Rev R1 with the LED ring moved from SYS_FUSED to **SYS**.
On a board that still has the LEDs on SYS_FUSED the ring stays dark whenever the
sockets are off, so the status displays and the turn-on animation will not show.

**Status:** builds clean with `-Wall` (megaTinyCore 2.6.11, avr-gcc 7.3.0):
11,489 B flash of 16,384 (70.1 %), 588 B RAM of 2,048 (28.7 %). Nothing has run on
hardware. The button decoder's logic was checked off-target; everything in the
bring-up list below is unverified.

## Build / flash
```
pio run                       # build
pio run -t fuses              # once: BOD 2.6 V, EEPROM kept across chip erase
pio run -t upload             # SerialUPDI on J3 (SYS / UPDI / GND)
```

## Controls
| Input | Device off | Device on |
|---|---|---|
| BTN1 short | Battery gauge (or charge status on USB) for 3 s | Battery gauge for 3 s |
| BTN1 hold | 2 s: turn on | 3 s: turn off |
| BTN2 short | — | Next pattern. If brightness is Off: ring back on |
| BTN2 long (1 s) | — | Brightness mode: BTN2 steps Low → Med → High → Off. Saves and leaves after 4 s, or on BTN1 |
| BTN1 + BTN2 hold 3 s | — | Reserved (`on_combo_hold()` in `main.cpp`), cyan acknowledge |

"Off" is ship mode on battery (MCU unpowered) and SLEEP on USB (charging continues).
Plugging in USB while off shows the charge status and leaves the sockets off.
Brightness and pattern are kept in EEPROM.

## Files
| File | Contents |
|---|---|
| `src/pins.h` | Full pin table with VQFN pin numbers, nets, ADC/async capability, reset-safe states |
| `src/config.h` | Every threshold and timing constant, with where it comes from |
| `src/bq24295.*` | Charger driver; register map from TI SLUSBC1B §8.6 |
| `src/analog.*` | ADC0/ADC1/VREF register-level reads: VBAT, CC1/CC2, eFuse ILM |
| `src/power.*` | Socket rail sequencing, socket CLK, interrupts, RTC PIT, power-down sleep |
| `src/buttons.*` | Debounce and event decoding for two buttons and the both-held combo |
| `src/ring.*` | LED renderer (gamma, dithering, current budget), seven patterns, ten overlays |
| `src/settings.*` | Brightness and pattern in EEPROM |
| `src/main.cpp` | State machine: ACTIVE / INDICATE / SLEEP, ship mode, low battery, charger handling |
| `docs/decision-tree.md` | Every branch as Mermaid flowcharts. Kept in step with the code |

## Things to verify at bring-up
1. **ADC1 channel for PC1** (`ADC1_MUX_ILOAD` = AIN7) against datasheet Table 5-1.
2. **DRV8212P truth table**: CLK_SOCKETS should be the inverse of PB4 (`clk_set()`).
3. **CC thresholds**: read `analog_cc_mV()` with a 1.5 A and a 3 A USB-C charger.
4. **VBAT scaling**: compare `analog_vbat_mV()` with a meter at the cell. The internal
   2.5 V reference tolerance moves the 3.40 V cutoff and 3.50 V warning directly.
5. **ILM scaling**: 0.141 V/A with R4 = 510 Ω; check against a bench load. It now reads
   badge current only.
6. **Ship mode**: hold BTN1 3 s on battery → SYS should go to 0 V; a 2 s QON hold turns on.
   A short QON press should show the gauge and return to ship mode.
7. **OCV table** in `analog.cpp`: replace with the real cell's discharge curve, and
   replace the fixed 163 mV charging offset in `main.cpp` at the same time.
8. **CLK waveform**: scope CLK_SOCKETS for a 1 Hz alternating push-pull square wave.
9. **Input current limit**: with a 3 A USB-C charger, read REG00 a few seconds after
   plug-in. It should be 3 A (`0x.7`), not the 500 mA that D+/D− detection leaves.
10. **No-cell signature**: with no cell and USB in, log `analog_vbat_mV()` for 10 s with
    the charger enabled. If it does not sit under 2.0 V, `nobatt_service()` needs a
    different test. Then fit a cell and confirm the mode clears.
11. **LED idle current on SYS**: measure SYS current with the ring dark. It decides
    whether the firmware could ever sleep on battery (today it never does).
12. **LED budget**: on battery with a bench load on the sockets near 4 A and the ring at
    High, confirm battery current stays under about 4.8 A.
13. **LED chain direction**: `pat_fire` assumes top → left side downwards → bottom →
    right side upwards. Battery gauge and hold animations follow chain order too.
14. **EEPROM**: change brightness and pattern, power off on battery, power on, confirm
    both come back.
15. **All LED visuals**: brightness table, status level, gamma and every animation were
    written blind. Low is 96/255 before gamma, which may be too dim or flicker.

## Known hardware-dependent choices
- BTN1 is on PB3 (not async) per Rev R1, so it uses CHANGE (both-edges) wake.
  Moving it to PA6 would only change `pins.h`.
- PA5 and PA6 are unconnected; their input buffers are disabled.
- BOD fuse: 2.6 V, enabled while running, off in sleep (PlatformIO writes BODCFG 0x54).
- REG02 charge current is computed from `CHARGE_CURRENT_MA` (2048 → 0x60, 3008 → 0x9C).
