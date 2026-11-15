# Firmware decision tree

Every branch in the current firmware, one flowchart per function or loop phase. Boxes like `[[Charger update (8)]]` call into the section with that number. This describes the code **as it is now**, including the gaps listed in section 17. Keep it in sync: when a branch changes in code, change the chart here in the same commit.

Shapes: `{ }` decision, `[ ]` action, `[[ ]]` call into another section, `( )` exit or state result.

Hardware assumption: the LED ring is powered from **SYS**, not SYS_FUSED. The ring works with every socket rail off.

## 0. States at a glance

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  R(["Reset: QON press, USB plug-in, cell connected"]) --> I
  I["INDICATE: socket rails off, ring shows gauge, charge status or fault code"]
  I -- "BTN1 held 2 s" --> A["ACTIVE: sockets, CLK, ring pattern"]
  I -- "timeout, USB present" --> S["SLEEP (USB only): ring dark, MCU power-down, charging continues"]
  I -- "timeout, on battery" --> SH(["Ship mode: BATFET off, MCU unpowered"])
  S -- "BTN1 press, or USB plugged in again" --> I
  S -- "USB removed" --> SH
  A -- "BTN1 held 3 s, or below cutoff for 30 s" --> O{"USB present?"}
  A -- "eFuse fault: rails down, code 1 for 5 s" --> I
  O -- no --> SH
  O -- yes --> S
  SH -- "QON press or USB plug-in" --> R
```

## 1. Main loop

Runs forever after boot. Interrupt flags are handled first, then the current state's tick runs. In SLEEP the charger flag is left for the SLEEP cycle, which needs it to detect a plug-in.

Source: `main.cpp · loop()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  R(["Reset / power-on"]) --> S[["Boot (2)"]] --> L["loop(): now = millis()"]
  L --> C{"Charger INT flag set AND not in SLEEP?"}
  C -- yes --> CU[["Charger update (8)"]] --> E
  C -- no --> E{"eFuse fault flag set?"}
  E -- yes --> E2{"Rails up AND /FLT reads low?"}
  E2 -- yes --> EF[["eFuse fault (11)"]] --> ST
  E2 -- no --> ST
  E -- no --> ST{"Current state?"}
  ST -- ACTIVE --> A[["ACTIVE tick (3)"]]
  ST -- INDICATE --> I[["INDICATE tick (6)"]]
  ST -- SLEEP --> Z[["SLEEP cycle (7)"]]
  A --> L
  I --> L
  Z --> L
```

## 2. Boot

Runs after any reset: waking from ship mode by QON press, USB plug-in into a dead board, or a cell being connected. The board's pull resistors hold every socket load off before this code runs. Boot never powers the sockets; it lands in INDICATE.

Source: `main.cpp · setup()`, `power.cpp · power_pins_init(), power_irq_init()`, `settings.cpp · settings_load()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Drive outputs to safe levels: EFUSE_EN, BUCK_EN, CLK_EN, CLK, LED_DATA all low. PA5 / PA6 input buffers off"] --> b["BTN2 input with pull-up"]
  b --> c["ADC refs: ADC0 = 2.5 V, ADC1 = 1.1 V; analog pins' digital buffers off"]
  c --> d["I2C (TWI0) at 100 kHz"] --> e["Ring: send an all-off frame (LEDs are already powered)"]
  e --> e2{"EEPROM magic and check byte valid?"}
  e2 -- yes --> e3["Brightness and pattern from EEPROM"] --> f
  e2 -- no --> e4["Defaults: Med, solid"] --> f
  f["Interrupts: BTN1 both edges, CHG_INT falling, EFUSE_FLT falling; RTC PIT every 16 s"]
  f --> g{"Charger init (10) succeeded?"}
  g -- no --> h["pendingFault = I2C (code 7)"] --> i
  g -- yes --> i[["Charger update (8)"]]
  i --> j[["wake_to_indicate (11)"]]
```

## 3. ACTIVE tick

Sockets, clock and LEDs are running. Both buttons are decoded every pass and several events can arrive together. Slow work runs only right after a frame has been sent.

Source: `main.cpp · active_tick()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  s["Clear button wake flag; poll buttons (14)"] --> m{"Brightness mode?"}
  m -- yes --> BM[["Brightness mode (3a)"]] --> h1
  m -- no --> p1{"BTN1 press?"}
  p1 -- yes --> g1["Battery gauge 3 s"] --> p2
  p1 -- no --> p2{"BTN2 short?"}
  p2 -- yes --> p3{"Brightness is Off?"}
  p3 -- yes --> p4["Restore last non-off level; mark settings dirty"] --> p6
  p3 -- no --> p5["Next pattern; pattern-number dots 600 ms; mark settings dirty"] --> p6
  p2 -- no --> p6{"BTN2 long?"}
  p6 -- yes --> p7["Enter brightness mode"] --> h1
  p6 -- no --> h1{"BTN1 hold time?"}
  h1 -- "≥ 3 s" --> off[["power_off (12)"]] --> X(["return"])
  h1 -- "0.3 to 3 s" --> h2["Shutdown drain at hold %"] --> r1
  h1 -- "under 0.3 s, or press consumed" --> r1{"BTN1 short release?"}
  r1 -- yes --> r2["Clear drain; battery gauge 3 s unless this press left brightness mode"] --> c1
  r1 -- no --> c1{"Both buttons just went down?"}
  c1 -- yes --> c2["Clear drain and gauge; leave brightness mode"] --> c3
  c1 -- no --> c3{"Both held 3 s?"}
  c3 -- yes --> c4["Cyan acknowledge 640 ms; on_combo_hold() (empty)"] --> f1
  c3 -- no --> f1{"Frame due? (15)"}
  f1 -- no --> clk
  f1 -- yes --> f2{"100 ms since last ILM read?"}
  f2 -- yes --> f3["Read badge current; LED budget (5)"] --> clk
  f2 -- no --> f4[["Jobs (4)"]] --> f5{"Still ACTIVE?"}
  f5 -- no --> X
  f5 -- yes --> clk{"500 ms since last CLK edge?"}
  clk -- yes --> t["Toggle CLK_SOCKETS"] --> X
  clk -- no --> X
```

### 3a. Brightness mode

Entered by a BTN2 long press. The pattern keeps running at the candidate level and dips to about 63 % once a second; the four corner LEDs are steady white. At Off only the corners show.

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Re-assert the brightness overlay"] --> b{"BTN1 press?"}
  b -- yes --> c["Leave mode; this press shows no gauge (a 3 s hold still turns off)"]
  b -- no --> d{"BTN2 press?"}
  d -- yes --> e["Next level: Low → Med → High → Off → Low; mark settings dirty; restart 4 s timer"]
  d -- no --> f{"4 s since last BTN2 press?"}
  f -- yes --> g["Leave mode"]
  f -- no --> h(["stay"])
  c --> x["Leave: clear overlay; remember level if not Off; write EEPROM now"]
  g --> x
```

## 4. Jobs and housekeeping

I2C, ADC and EEPROM work runs right after `show()`, at most one job per frame, so it never delays a frame. Housekeeping runs once a second in ACTIVE and INDICATE.

Source: `main.cpp · jobs(), housekeeping()`, `config.h · VBAT_*`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  j{"Which job is due?"}
  j -- "1 s since housekeeping" --> m[["Measure (5)"]] --> cu[["Charger update (8)"]] --> nb[["No-cell check (9a), 1 s tick"]] --> st{"State is ACTIVE?"}
  j -- "else 10 s since watchdog kick" --> k["Kick charger watchdog: REG01 bit 6"]
  j -- "else" --> sv{"Settings dirty for 3 s?"}
  sv -- yes --> sw["Write changed bytes to EEPROM"]
  st -- no --> out(["done"])
  st -- yes --> fl{"/FLT reads low?"}
  fl -- yes --> ef[["eFuse fault (11)"]]
  fl -- no --> bat{"On battery?"}
  bat -- no --> u["LEDs not blanked; clear low-battery overlay; reset cutoff timer"] --> bud
  bat -- yes --> v1["Blank LEDs if OCV under 3.40 V (LEDs rated from 3.3 V)"] --> v2{"OCV under 3.50 V?"}
  v2 -- yes --> lw["Show low-battery overlay (no timeout)"] --> v3
  v2 -- no --> lc["Clear low-battery overlay"] --> v3
  v3{"OCV under 3.40 V cutoff?"}
  v3 -- no --> rs["Reset cutoff timer"] --> bud
  v3 -- yes --> t0{"Cutoff timer running?"}
  t0 -- no --> ts["Start cutoff timer"] --> bud
  t0 -- yes --> t1{"Below cutoff for 30 s?"}
  t1 -- no --> bud[["LED budget (5)"]]
  t1 -- yes --> sh[["power_off (12)"]]
```

## 5. Measure and LED budget

The % table is an open-circuit curve and the terminal voltage moves with current, so the raw reading is corrected first. ILM is badge current only now that the LEDs are on SYS.

Source: `main.cpp · measure(), update_led_budget()`, `analog.cpp`, `ring.cpp · ring_set_budget_mA()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["VBAT = ADC0 PA4 × 2 (2.5 V ref, 16-sample average)"] --> b{"Socket rails up?"}
  b -- yes --> c["Load = ADC1 PC1 ÷ 0.141 V/A (1.1 V ref)"] --> d
  b -- no --> c0["Load = 0"] --> d
  d{"Charger state?"}
  d -- "USB in, pre-charge or fast charge" --> e["OCV = VBAT − 163 mV (2.048 A × 80 mΩ)"]
  d -- "On battery" --> f["OCV = VBAT + load × 80 mΩ"]
  d -- "USB in, not charging" --> g["OCV = VBAT"]
  e --> h["Battery % = interpolated OCV table (3.30 V = 0 %, 4.20 V = 100 %)"]
  f --> h
  g --> h
```

The budget protects the BQ24295 BATFET: its over-current latch-off is 5.5 A minimum (SLUSBC1B Electrical Characteristics, IBATFET_OCP) and only a VBUS insertion clears it (§8.3.5.5.3). Badges can reach 4.26 A (eFuse maximum) and the ring 1.04 A.

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a{"LEDs blanked for low voltage?"} -- yes --> z["Budget = 0 mA"]
  a -- no --> b{"On battery, OR USB in DPM (REG08 bit 3)?"}
  b -- no --> n["No cap"]
  b -- yes --> c{"Badge current ≥ 4.8 A?"}
  c -- yes --> z
  c -- no --> d["Budget = 4.8 A − badge current"]
```

## 6. INDICATE tick

Socket rails are off. The ring shows status, and this is the only place the display can be turned on from.

Source: `main.cpp · indicate_tick(), turn_on()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Clear button wake flag; poll buttons (14)"] --> b{"BTN1 hold time?"}
  b -- "≥ 2 s" --> T[["turn_on"]] --> X(["return"])
  b -- "0.3 to 2 s" --> c["Power-on fill at hold %"] --> d
  b -- "under 0.3 s, or press consumed" --> d{"BTN1 press, or short release?"}
  d -- yes --> e["Clear power-on fill; show_status (11); restart the timeout"] --> f
  d -- no --> f{"Frame due? (15)"}
  f -- yes --> g[["Jobs (4)"]] --> h
  f -- no --> h{"BTN1 up AND timeout passed?"}
  h -- yes --> off[["power_off (12)"]]
  h -- no --> X
```

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["turn_on: ignore BTN1 until released; clear power-on fill; measure (5)"] --> b{"On battery AND OCV under 3.40 V?"}
  b -- yes --> c["Battery gauge 3 s (red); timeout = 3 s; stay in INDICATE"]
  b -- no --> d[["Rails up (13)"]] --> e{"Succeeded?"}
  e -- no --> f["Fault code 1 for 5 s; timeout = 5 s; stay in INDICATE"]
  e -- yes --> g["State = ACTIVE; reset cutoff timer"] --> h[["show_status (11)"]]
```

## 7. SLEEP cycle

Only used with USB present. All loads off, ring dark, MCU in power-down. Every 16 s the RTC wakes it to keep the charger in host mode. Without USB the firmware goes to ship mode instead, because the LEDs on SYS draw idle current.

Source: `main.cpp · sleep_cycle()`, `power.cpp · sleep_until_event()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a{"Any event flag already set?"}
  a -- no --> a1["Power-down; wait for BTN1 edge, CHG_INT, /FLT or PIT"] --> b
  a -- yes --> b{"Button flag?"}
  b -- yes --> b2{"BTN1 pin high (pressed)?"}
  b2 -- yes --> W[["wake_to_indicate (11)"]]
  b2 -- "no: release edge" --> c
  b -- no --> c{"Charger flag or PIT flag?"}
  c -- no --> s
  c -- yes --> c1{"PIT?"}
  c1 -- yes --> c2["Kick watchdog"] --> cu
  c1 -- no --> cu[["Charger update (8)"]] --> c3{"USB just plugged in?"}
  c3 -- yes --> W
  c3 -- no --> c4{"PIT?"}
  c4 -- yes --> c5["Read VBAT"] --> c6[["No-cell check (9a), 16 s tick"]] --> s
  c4 -- no --> s{"Last charger read OK AND no USB power?"}
  s -- yes --> off[["power_off (12)"]]
  s -- no --> Z(["stay in SLEEP"])
```

An eFuse fault flag raised during sleep is ignored at the top of the main loop (1) because the rails are down.

## 8. Charger update

Reads charger status and faults, re-applies configuration if the charger dropped out of host mode, raises the input limit, and handles plug-in and unplug. Runs on every charger INT, once a second while awake, and on every PIT wake.

Source: `main.cpp · charger_update(), charger_fault_code(), report_fault()`, `bq24295.cpp · bq_read_status()`, `SLUSBC1B §8.4.1, Tables 15, 16`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Read REG08; read REG09 twice (1st = latched since last read, 2nd = current)"] --> b{"I2C OK?"}
  b -- no --> f[["report_fault: I2C (code 7)"]] --> X(["return"])
  b -- yes --> c{"Watchdog bit set in either REG09 read?"}
  c -- yes --> c1[["Charger init (10)"]] --> c2{"No-cell mode?"}
  c2 -- yes --> c3["Re-apply no-cell mode"] --> d
  c2 -- no --> d
  c -- no --> d{"Power good?"}
  d -- yes --> d1[["Input current limit (9)"]] --> e
  d -- no --> e{"Power good last time but not now? (unplug)"}
  e -- yes --> e1["Clear no-cell mode flags (still running means a cell is there)"] --> g
  e -- no --> g{"State is ACTIVE?"}
  g -- yes --> g1{"Just plugged in?"}
  g1 -- yes --> g2["Charging overlay 3 s"] --> h
  g1 -- no --> g3{"Charge state just became Done?"}
  g3 -- yes --> g4["Charged overlay 3 s"] --> h
  g3 -- no --> h
  g -- no --> h{"Unplug this time?"}
  h -- yes --> X2(["return: unplug sets input fault once, expected"])
  h -- no --> i{"Current REG09 fault?"}
  i -- "CHRG_FAULT 01" --> i1["code 2: input fault"]
  i -- "CHRG_FAULT 10" --> i2["code 3: thermal shutdown"]
  i -- "CHRG_FAULT 11" --> i3["code 4: safety timer"]
  i -- "BAT_FAULT" --> i4["code 5: battery overvoltage"]
  i -- "NTC hot or cold" --> i5["code 6: battery temperature"]
  i -- none --> X2
  i1 --> j
  i2 --> j
  i3 --> j
  i4 --> j
  i5 --> j{"State is SLEEP?"}
  j -- yes --> j1["Hold as pendingFault; shown at the next wake"]
  j -- no --> j2["Fault blink code 5 s"]
```

## 9. Input current limit

The charger raises PG and INT as soon as the source qualifies (§8.3.1.4.2) and runs D+/D− detection afterwards, overwriting REG00[2:0] when it finishes (§8.3.1.4.3). With floating D+/D− the result is 500 mA and REG08[7:6] stays 00, so there is no status bit to wait for. This therefore runs on every charger update while PG is set. It only raises the limit, never lowers it.

Source: `main.cpp · configure_input_limit()`, `analog.cpp · analog_cc_advert()`, `SLUSBC1B Tables 2–3, 7`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Read CC1 and CC2 (ADC0, 2.5 V ref); use the higher"] --> b{"CC voltage?"}
  b -- "under 0.20 V" --> n["No Type-C source: keep D+/D− result"]
  b -- "0.20 to 0.66 V" --> n2["Default USB power: keep D+/D− result"]
  b -- "0.66 to 1.23 V" --> c{"REG00 IINLIM below 1.5 A?"}
  c -- yes --> c1["REG00 IINLIM = 1.5 A"]
  c -- no --> n3["Keep"]
  b -- "≥ 1.23 V" --> d{"REG00 IINLIM below 3 A?"}
  d -- yes --> d1["REG00 IINLIM = 3 A"]
  d -- no --> n3
```

| D+/D− detection (hardware) | REG00 after detection |
|---|---|
| USB host (data lines) | 500 mA |
| Charging port (D+/D− shorted) | 3 A |
| Divider 1 or 2 (Apple-style) | 2 A |
| Divider 3 | 1 A |
| Floating (most USB-C chargers) | 500 mA |
| Effective limit is always the lower of REG00 and the ILIM pin (R15 150 Ω → 2.6–3.2 A). |  |

### 9a. No-cell check

For running from USB with no cell fitted. §8.3.1.2.1: with no battery the BATFET should be turned off to disable charging and supplement mode. The detection thresholds need a bench check.

Source: `main.cpp · nobatt_service()`, `bq24295.cpp · bq_set_no_battery_mode()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a{"USB power good?"} -- no --> X(["return"])
  a -- yes --> b{"In no-cell mode?"}
  b -- no --> c{"VBAT under 2.0 V?"}
  c -- no --> c1["Reset low-reading count"]
  c -- yes --> c2{"Second low reading in a row?"}
  c2 -- no --> X
  c2 -- yes --> c3["No-cell mode: charge off, VSYSMIN 3.7 V, BATFET off"]
  b -- yes --> d{"VBAT above 2.5 V (cell fitted), OR 64 s in this mode (re-probe)?"}
  d -- yes --> d1["Normal mode: charge on, VSYSMIN 3.5 V, BATFET allowed"]
  d -- no --> X
```

The re-probe exists because a cell whose protection circuit has opened also reads near 0 V and needs charge current to recover. A tick is 1 s awake and 16 s in SLEEP.

## 10. Charger init

Puts the BQ24295 into host mode with this design's settings. Also re-run whenever the charger's watchdog expires, and after a ship-mode attempt that did not cut power.

Source: `bq24295.cpp · bq_init(), bq_set_charge_current()`, `SLUSBC1B 8.4, Tables 8, 9, 12`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["REG05 watchdog → off first (TI: restarts the timer cleanly)"] --> b["REG05 = termination on, watchdog 160 s, safety timer on, 20 h"]
  b --> c["REG01 = OTG off, charge on, VSYSMIN 3.5 V"] --> d["REG02 = (mA − 512) ÷ 64 « 2  → 2048 mA = 0x60"]
  d --> e{"All writes acknowledged?"}
  e -- yes --> T(["return true"])
  e -- no --> F(["return false"])
```

## 11. State entry

Source: `main.cpp · wake_to_indicate(), enter_indicate(), show_status(), efuse_fault(), enter_sleep()`

### `wake_to_indicate()` (from reset and from SLEEP)

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Take current button levels as debounced; a BTN1 already down counts as pressed from now"] --> b["Restart housekeeping and watchdog timers"]
  b --> c["State = INDICATE"] --> d[["show_status"]] --> e["Timeout = now + shown duration; LED blank flag and brightness mode cleared; LED budget (5)"]
```

### `show_status()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a[["Measure (5)"]] --> b{"Pending fault?"}
  b -- yes --> c["Fault blink code 5 s; clear pending"]
  b -- no --> d{"USB power good?"}
  d -- no --> e["Battery gauge 3 s"]
  d -- yes --> f{"Charge done?"}
  f -- yes --> g["Charged overlay 3 s"]
  f -- no --> h["Charging overlay 3 s"]
```

### `efuse_fault()`

The TPS259530 latches off; cycling EN in `rails_down()` clears it. The LEDs are on SYS, so the code is visible straight away.

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a[["Rails down (13)"]] --> b["State = INDICATE; timeout = 5 s"] --> c["Fault blink code 1 for 5 s"]
```

### `enter_sleep()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a[["Rails down (13)"]] --> b["Write settings to EEPROM if changed"] --> c["Ring: all-off frame, overlay cleared, LED_DATA low"] --> d["State = SLEEP"]
```

## 12. Off / ship mode

"Off" means battery disconnected when on battery, and SLEEP when USB is present (BATFET-off would only stop charging).

Source: `main.cpp · power_off()`, `bq24295.cpp · bq_enter_ship_mode()`, `SLUSBC1B 8.3.1.2.2, 8.5.1.5.2`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a[["enter_sleep (11)"]] --> b[["Charger update (8)"]] --> c{"USB power good?"}
  c -- yes --> s(["stay in SLEEP"])
  c -- no --> d{"BTN1 still held?"}
  d -- yes --> d1["Wait for release (max 10 s): QON wake needs a fresh low→high edge"] --> d2
  d -- no --> d2["Wait 50 ms"] --> e{"Ship-mode write OK?"}
  e -- no --> s2(["stay in SLEEP; the next PIT wake tries again (7)"])
  e -- yes --> w["Wait 500 ms for SYS to collapse"] --> g{"Still running?"}
  g -- no --> x(["MCU unpowered. Next QON press ≥ 2 ms or USB plug-in → Reset"])
  g -- "yes: USB arrived" --> h[["Charger init (10)"]] --> s2
```

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Read REG05, REG06, REG07"] --> b{"All reads OK?"}
  b -- no --> F(["return false"])
  b -- yes --> c["REG05: watchdog = 00 (off)"] --> d["REG07: BATFET_DISABLE = 1"]
  d --> e["One I2C write from REG05: REG05, REG06 (unchanged), REG07"] --> f(["return ACK result"])
```

## 13. Rail sequencing

Socket rails only. Order matters: the buck needs its input before EN, and the clock driver needs +3.3 V before it wakes. The ring is not part of this.

Source: `power.cpp · rails_up(), rails_down()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a{"Rails already up?"} -- yes --> T(["return true"])
  a -- no --> c["EFUSE_EN high; wait 2 ms (10 nF dVdt ≈ 1 ms ramp)"] --> d{"/FLT low?"}
  d -- yes --> e[["rails_down"]] --> F(["return false"])
  d -- no --> h["BUCK_EN high; wait 2 ms (0.8 ms soft-start)"] --> i["PB4 high = CLK_SOCKETS idle low"]
  i --> j["CLK_EN high; wait 100 µs (DRV8212P tWAKE)"] --> k["Rails up"] --> T
```

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["CLK_SOCKETS to idle"] --> b["CLK_EN low: bridge outputs Hi-Z"] --> c["PB4 low"]
  c --> d["BUCK_EN low: +3.3 V off"] --> h["EFUSE_EN low: SYS_FUSED off, clears eFuse latch"] --> i(["rails down"])
```

## 14. Button decoder

Both buttons are debounced every pass and the result is a set of event bits. BTN1's hold is not an event: the state tick reads the hold time and applies its own threshold (2 s on, 3 s off). A press is "consumed" once it has produced its action or been cancelled, and a consumed press produces nothing more.

Source: `buttons.cpp · buttons_decode(), debounce(), buttons_reset(), buttons_ignore_until_release()`, `config.h · BTN*_, COMBO_HOLD_MS`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Debounce BTN1 (30 ms, active high) and BTN2 (30 ms, active low)"] --> b["Debounced press → BTN1 press / BTN2 press event; press no longer consumed"]
  b --> c{"Both down?"}
  c -- "yes, just now" --> c1["Combo start event; both presses consumed; start combo timer"] --> r
  c -- "yes, for 3 s, not yet fired" --> c2["Combo event (once)"] --> r
  c -- no --> c3["Combo cleared"] --> r
  r{"BTN1 released and not consumed?"}
  r -- yes --> r1["BTN1 short event"] --> s
  r -- no --> s{"BTN2 released and not consumed?"}
  s -- yes --> s1["BTN2 short event"] --> l
  s -- no --> l{"BTN2 down ≥ 1 s and not consumed?"}
  l -- yes --> l1["BTN2 long event; consumed"] --> X(["return event bits"])
  l -- no --> X
```

BTN1 hold time reads 0 while BTN1 is up or its press is consumed, which is how both-buttons-down and the turn-on hold stop a shutdown.

## 15. LED ring

Overlay requests compete by priority. The tick draws pattern, then overlay, then converts to LED bytes with gamma, dithering and the current budget.

Source: `ring.cpp · ring_show_overlay(), ring_tick()`

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a["Overlay request (type, param, duration)"] --> b{"Same overlay already showing?"}
  b -- yes --> c["Update param and deadline; animation keeps its start time"]
  b -- no --> d{"New priority higher, OR current expired, OR none showing?"}
  d -- yes --> e["Replace: store param, deadline (0 = no timeout) and start time"]
  d -- no --> f(["ignored"])
```

```mermaid
%%{init: {'theme':'neutral'}}%%
flowchart TD
  a{"10 ms since the last frame slot?"} -- no --> X(["return false"])
  a -- yes --> b["Advance the slot by 10 ms; resync if more than 40 ms behind"] --> c{"Overlay deadline passed?"}
  c -- yes --> c1["Clear overlay"] --> d
  c -- no --> d{"Brightness level Off?"}
  d -- yes --> d1["Buffer cleared"] --> o
  d -- no --> d2["Draw pattern from elapsed time (16-bit buffer)"] --> d3["Scale by brightness level; in brightness mode also by the 1 Hz pulse"] --> o
  o{"Overlay showing?"}
  o -- yes --> o1["Draw overlay at the fixed status level (replaces the ring, or sits on top)"] --> g
  o -- no --> g["Per channel: gamma 2.5 with interpolation + error carried from last frame → byte; keep new error"]
  g --> h{"Sum of bytes above the budget?"}
  h -- yes --> h1["Scale every byte down to fit"] --> s
  h -- no --> s["Send frame (0.87 ms, interrupts off)"] --> T(["return true"])
```

| Priority | Overlay | Covers ring | Set by | Duration |
|---|---|---|---|---|
| 1 (lowest) | Low battery: LED 0 red pulse every 2 s | no | Housekeeping, OCV under 3.50 V | until cleared |
| 2 | Brightness mode: white corners | no | ACTIVE, every pass in the mode | until cleared |
| 3 | Pattern number: white dots on top edge | no | BTN2 short | 600 ms |
| 4 | Combo acknowledge: cyan flashes | yes | Both buttons held 3 s | 640 ms |
| 5 | Battery gauge: fill, green / amber / red | yes | BTN1 press or release, show_status | 3 s |
| 6 | Charging: green fill, leading LED breathes | yes | show_status, plug-in during ACTIVE | 3 s |
| 7 | Charged: dim green | yes | show_status, charge done during ACTIVE | 3 s |
| 8 | Power-on fill: white grows from top centre | yes | BTN1 hold in INDICATE | 200 ms, refreshed while held |
| 9 | Shutdown drain: white shrinks to top centre | yes | BTN1 hold in ACTIVE | 200 ms, refreshed while held |
| 10 (highest) | Fault blink code, red | yes | report_fault, efuse_fault, turn_on, show_status | 5 s |

| Pattern | Behaviour |
|---|---|
| Solid | Warm white |
| Gradient | Quarter of the hue wheel around the ring; base hue drifts through the wheel in ~130 s |
| Rainbow | Full wheel around the ring, one turn per ~16 s |
| Comet | Anti-aliased head, one lap per ~5.9 s, tail of eight points each half as bright |
| Twinkle | Dim base; each LED swells and fades in about a third of its 2 s slots |
| Breathe | Whole ring, ~4.1 s period, never fully dark |
| Fire | Heat strongest on the bottom edge, tapering up the sides; flicker every 128 ms; never dark |

## 16. Interrupt sources

Interrupt handlers only set flags; all decisions happen in the main loop.

Source: `power.cpp · isr_*(), ISR(RTC_PIT_vect)`

| Source | Pin | Trigger | Flag | Handled in |
|---|---|---|---|---|
| Power button (QON) | PB3 | both edges (PB3 is not async) | g_evtButton | SLEEP (7); ACTIVE and INDICATE poll instead |
| Charger INT | PB2 async | falling (256 µs pulse) | g_evtCharger | Main loop (1) when awake, SLEEP (7) |
| eFuse /FLT | PC2 async | falling | g_evtEfuseFlt | Main loop (1); also polled in housekeeping (4) |
| RTC periodic timer | — | every 16 s, runs in power-down | g_evtPit | SLEEP (7) |

## 17. Gaps and unverified behaviour

Closed since the first pass: charging indication in ACTIVE, no-cell mode never cleared, I2C faults deferred, eFuse trip silent, BTN2 ignored during a BTN1 hold, input limit overwritten by D+/D− detection, watchdog expiry missed after a kick, ship mode hanging if USB arrives.

Still open:

- **No-cell detection is a guess.** With no cell and the charger enabled, BAT may not read under 2.0 V at all. Needs the bench measurement in the README before it can be relied on.
- **Charge gauge reads low in the CV phase.** The offset is fixed at 2.048 A × 80 mΩ, so the gauge sits near 84 % and jumps to 100 % at termination. Fix with the capacity test.
- **USB present in SLEEP shows nothing.** Charge progress is visible only on plug-in or a BTN1 press.
- **DPM is polled once a second.** The LED budget can lag a weak-source event by up to 1 s. Worst case uncapped is 5.3 A against the 5.5 A minimum trip.
- **If I2C is dead on battery, the firmware stays in SLEEP** and retries ship mode every 16 s. The LEDs' idle current drains the cell meanwhile.
- **A plug-in during the ship-mode wait** lands in SLEEP without the charging indication.
- **A fault overlay can hide brightness mode.** The mode still works and still times out; only the corners are covered while the code blinks.
- **Combo hold is a stub.** `on_combo_hold()` is empty.
