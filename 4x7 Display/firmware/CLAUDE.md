# 4x7 Minibadge Display — main-board firmware

Context for any Claude Code session working in this folder. Read this file, then
`docs/decision-tree.md`, then `src/pins.h` and `src/config.h` before changing code.

## Product

A slim, battery-powered desktop display that holds 28 minibadges (4 × 7 sockets) in a
two-board stack. The top board has only the sockets. The bottom (main) board has the
power path, the MCU and a ring of 29 addressable LEDs. Every socket gets 3.3 V, VBATT,
CLK and GND. Hardware is Rev R1 (KiCad 10); repo `Minibadge-Displays`, folder `4x7 Display`.
Designer: Kaydan (Beehive Engineering / 801 Labs).

## Working with Kaydan

- Direct and technically precise. Verdicts and comparison tables, not menus of options.
- Verify hardware claims against the datasheet before stating them; cite section, table and register.
- Don't re-explain settled decisions (listed below). Do push back on a weak requirement.
- "Review this" or "how does this look" means review it. Don't rewrite code unless asked.
- Diagrams are Mermaid (rendered), never ASCII art.
- Cost-sensitive and prefers simple designs. Don't add hardware or complexity unless it's needed.
- When a schematic or layout screenshot is ambiguous (layer colours especially), ask; don't guess.

## Status

- **Builds clean** with `-Wall` (megaTinyCore 2.6.11): 11,489 B flash (70.1 %), 588 B RAM (28.7 %).
  Build with `~/.platformio/penv/Scripts/pio.exe run` (pio is not on PATH on Kaydan's machine).
- **No hardware has been brought up yet.** Bring-up checks are in `README.md`. Every LED
  visual was written without seeing it.
- **The firmware assumes the LED ring is on SYS**, not SYS_FUSED (hardware change in
  progress; the checked-in KiCad files may still show SYS_FUSED).
- No host C++ compiler is installed here. The button decoder was checked with a Python
  port of its logic, not the compiled code.

## Hardware the firmware touches

`src/pins.h` is the source of truth for the pin map. It includes capability notes and the safe state at reset.

| Block | Part | What firmware needs to know |
|---|---|---|
| MCU | ATtiny1616-M (VQFN-20) | Runs from SYS (3.0–4.35 V), so **10 MHz** (20 MHz needs 4.5 V). Datasheet DS40002204A. Fully async wake pins: PA2, PA6, PB2, PC2 |
| Charger / power path | TI BQ24295 (I²C 0x6B) | NVDC. Host mode needs the watchdog kicked (set to 160 s, kicked every 10 s). INT is a 256 µs low pulse. BATFET over-current latch-off 5.5 A min, cleared only by VBUS insertion (§8.3.5.5.3). Datasheet SLUSBC1B, register map §8.6 |
| Load switch | TI TPS259530 eFuse (latch-off) | Feeds the sockets only. R4 510 Ω → limit 3.96 A typ, 3.66 A min, 4.26 A max. Load-current output (ILM) reads 0.141 V/A, badge current only. **Latched off after a fault until EN is cycled.** /FLT does not assert on UVLO |
| 3.3 V | Silergy SY8816 buck | EN on PC3. Soft-start ~0.8 ms |
| Socket CLK | TI DRV8212P | IN1 tied high, IN2 = PB4, so **CLK_SOCKETS is the inverse of PB4** (`clk_set()` hides this). nSLEEP = CLK_EN (PB5), tWAKE 100 µs. CLK is a **1 Hz** alternating push-pull square wave (confirmed requirement) |
| LEDs | 29 × WS2812B-2020-V6 (LCSC C52917434) on **SYS** | Powered whenever the MCU is. 3.3–5.3 V, DIN VIH = 0.55 × VDD, GRB, 12 mA per channel, 800 kbit/s. Idle current unverified. Chain order: top 0–9, left 10–14, bottom 15–24, right 25–28 |
| Battery | 1S LiPo, Bihuade 8080130, rated 12.5 Ah (expect 6–8 Ah real) | VBATT_SENSE = VBAT/2. The OCV table in `analog.cpp` is generic and gets replaced after the capacity test |
| USB-C | 5 V only, no PD | CC1/CC2 to ADC through 4.7 kΩ (Rd 5.1 kΩ). D+/D− go to the BQ24295, which does BC1.2 detection itself |
| Buttons | BTN1 on PB3 (also QON, active high), BTN2 on PA7 (active low) | Two buttons only. PA5 and PA6 are unconnected |

### Pending hardware changes that affect firmware

- **LEDs SYS_FUSED → SYS.** Already assumed by the firmware.
- **BTN1 PB3 → PA6** (async pin). Optional; only `pins.h` changes. On PB3 the firmware uses both-edges wake.
- These don't change firmware: H1 board-to-board pinout, LED_DATA series resistor, CLK 0 Ω footprint.

## Architecture

| File | Role |
|---|---|
| `main.cpp` | State machine (ACTIVE / INDICATE / SLEEP), ship mode, low-battery rules, charger handling, brightness mode, LED current budget |
| `power.*` | Socket rail sequencing, socket CLK, interrupts (handlers only set flags), RTC PIT, power-down sleep |
| `bq24295.*` | Charger driver, register-level |
| `analog.*` | ADC0/ADC1/VREF at register level: VBAT, CC1/CC2, ILM; OCV and percent conversion |
| `buttons.*` | Debounce and an event bitmask for two buttons plus the both-held combo. `buttons_decode()` is pure logic |
| `ring.*` | LED renderer (16-bit buffer, gamma, dithering, budget), patterns (picked by the user), overlays (status, ranked by priority) |
| `settings.*` | Brightness and pattern in EEPROM |
| `config.h` | Every threshold and timing constant, with where it comes from |

**States.** INDICATE: socket rails off, ring shows gauge, charge status or a fault code;
every reset lands here and BTN1 held 2 s turns on. ACTIVE: sockets, CLK and LEDs on.
SLEEP: **USB present only**; everything off, ring dark, power-down, woken by BTN1,
CHG_INT, or the 16 s PIT. **Ship mode is not a state:** "off" on battery sets BATFET off,
the MCU loses power, and the next QON press or USB plug-in restarts from `setup()`.
The firmware never sleeps on battery. Full branch-level detail is in `docs/decision-tree.md`.

### Invariants (don't break these)

1. **Rail order.** Up: eFuse → (wait 2 ms) → buck → (2 ms) → PB4 high (CLK idle) → CLK_EN → 100 µs.
   Down is the reverse. The ring is on SYS and is not part of the sequence; blank it
   (`ring_blank_now()`) before SLEEP or ship mode.
2. **Interrupt handlers only set flags.** All decisions happen in `loop()`.
3. **Ship mode.** BATFET_DIS and watchdog-off must land together (§8.3.1.2.2): read
   REG05–07, then one multi-byte write starting at REG05. On USB power, "off" means
   SLEEP. Wait for BTN1 to be released first, because QON needs a fresh edge to wake.
   If the MCU is still running 500 ms later, USB arrived: re-run `bq_init()`.
4. **Input current limit.** D+/D− detection sets REG00 *after* PG and INT (§8.3.1.4.2–3),
   and floating D+/D− leaves VBUS_STAT at 00. So the CC reading is re-applied on every
   charger poll. It may only **raise** the limit, never lower it.
5. **REG09 is latched.** Read it twice; the second read is the current state, the first
   holds what was latched. Unplugging sets CHRG_FAULT = input fault once, which is
   expected; suppress it.
6. **After a watchdog expiry** the charger reverts to default registers. Test the watchdog
   bit in **both** REG09 reads (a kick puts the charger back in host mode, §8.4.1), then
   re-run `bq_init()` and re-apply no-cell mode if set.
7. **eFuse fault** (/FLT low while rails are up): rails down (cycles EN, clears the latch),
   show code 1 for 5 s in INDICATE, then off.
8. **`tinyNeoPixel` `show()` disables interrupts** for 30 µs × LEDs (0.87 ms for 29). That
   has to stay under the `millis()` tick, so above ~33 LEDs this needs a different approach.
9. **Constants live in `config.h`, pins only in `pins.h`.** Comments cite the datasheet
   section or register and give the reason, not just what the line does.
10. **Red blinking and fill sweeps are reserved for status overlays** (fault and battery gauge). User patterns must not look like them.
11. **LED current budget.** Badge current (ILM) + estimated LED current ≤ 4.8 A whenever
    the battery carries load (no USB, or USB in DPM). The BATFET latches off at 5.5 A min.
12. **`int` is 16 bits.** Products like `uint8 × 220` overflow a signed int; keep them unsigned.

### Register facts (BQ24295, SLUSBC1B)

- REG00 bits 2:0 = IINLIM.
- REG01: bit 6 = watchdog reset, bit 5 = OTG, bit 4 = CHG, bits 3:1 = SYS_MIN (3.0 V + 0.1 V/step), bit 0 reserved = 1.
- REG02 bits 7:2 = ICHG (512 mA offset, 64 mA/step): 2048 mA = 0x60, 3008 mA = 0x9C (maximum).
- REG05: bits 5:4 = watchdog (11 = 160 s), EN_TIMER, CHG_TIMER (11 = 20 h). REG07 bit 5 = BATFET_DIS.
- REG08: bits 7:6 = VBUS_STAT (00 also means floating D+/D−), bits 5:4 = CHRG_STAT, bit 3 = DPM, bit 2 = PG. REG09 = faults (latched); bit 7 high = default mode.
- Multi-byte writes work across REG00–08 (§8.5.1.5.2). Host mode and watchdog: §8.4.

## Settled decisions (don't relitigate)

- PlatformIO + megaTinyCore. Uses `millis` (TCD0), `Wire`, `EEPROM`, `tinyNeoPixel_Static`
  and `attachInterrupt`; ADC, VREF, RTC and SLPCTRL are driven through registers.
- 10 MHz clock. I²C at 100 kHz. Charge current 2048 mA by default (cell may allow 3 A later).
- One latch-off eFuse is the only protection in front of the sockets. No per-rail switches.
- No USB PD. Input current comes from BC1.2 plus the CC advertisement.
- Low-battery cutoff: 3.40 V OCV held for 30 s, then ship mode. LEDs blank below 3.40 V
  (rated from 3.3 V), warning below 3.50 V. Turn-on is refused below the cutoff.
- **Never sleep on battery** (LED idle draw on SYS is unverified). SLEEP is USB-only.
- **Two buttons.** BTN1: hold 2 s = on; press = battery gauge; hold 3 s = off. A short
  press while off shows status for 3 s. BTN2: short = next pattern (fires on release);
  long = brightness mode.
- **Brightness mode:** BTN2 steps Low → Med → High → Off (fires on press). Saves and exits
  after 4 s idle or on a BTN1 press, which shows no gauge. Looks: live pattern pulsing
  about once a second, four corner LEDs steady white.
- **Brightness Off** blanks the pattern only; status overlays still show. A BTN2 short
  press while Off restores the last non-off level. There is no "off" pattern.
- **BTN1 + BTN2 held 3 s** is reserved: cyan acknowledge and an empty `on_combo_hold()`.
  Probably a developer mode later. Both held cancels each button's own action.
- **USB plugged in while off:** show charge status, keep sockets off, charge. No auto-on.
- **EEPROM** keeps brightness and pattern.
- **No-cell operation on USB is supported.** Detection: VBAT under 2.0 V twice running;
  re-probed every 64 s.
- LED budget applies on the battery path only; uncapped on good USB power.
- Patterns: solid, gradient, rainbow, comet, twinkle, breathe, fire.
- Overlay priority, low to high: low battery < brightness < pattern number < combo
  acknowledge < battery gauge < charging < charged < power-on fill < shutdown drain
  < fault. Fault blink codes 1–7 are in `ring.cpp` and `main.cpp`.

## Backlog (priority order)

1. **Bring-up.** Work through the README list on real hardware. The no-cell signature,
   input-limit timing and LED idle current each decide a piece of firmware behaviour.
2. **Tune the visuals** once they can be seen: `BRIGHTNESS_TABLE`, `STATUS_LEVEL`, pattern
   speeds and colours, hold and gauge animations.
3. **Capacity test:** replace the OCV table and the fixed 163 mV charging offset.
4. **Combo hold action** (`on_combo_hold()`): ask Kaydan what developer mode should do.
   A ring readout of VBAT, load, CC and charger state is one option; there is no free UART pin.
5. Remaining gaps are in section 17 of `docs/decision-tree.md`.
6. Flash headroom is about 4.9 KB. `attachInterrupt` and `Wire` are the largest
   removable costs if it gets tight; ask before replacing either.

## How to verify

- No hardware is available yet. "Done" means it builds clean, sizes are reported, and the
  logic has been checked against `docs/decision-tree.md`.
- **Update the matching Mermaid chart in the same change as the code.** The decision tree must always describe the current code.
- Anything that needs a bench (ADC scaling, CC thresholds, ship mode, DRV polarity, ADC1
  channel for PC1, LED visuals) goes in the README bring-up list. Don't claim it's verified.

## Datasheets

- ATtiny1614/16/17: Microchip DS40002204A (Table 5-1 I/O multiplexing; ADC, VREF, RTC/PIT, SLPCTRL chapters)
- BQ24295: https://www.ti.com/lit/ds/symlink/bq24295.pdf (SLUSBC1B)
- TPS2595: https://www.ti.com/lit/ds/symlink/tps2595.pdf
- DRV8212P: https://www.ti.com/lit/ds/symlink/drv8212p.pdf
- SY8816: LCSC C5440878. WS2812B-2020-V6: LCSC C52917434
