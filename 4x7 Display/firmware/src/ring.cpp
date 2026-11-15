// =============================================================================
//  ring.cpp — LED ring renderer, patterns and status overlays
//
//  LEDs: 29 x Worldsemi WS2812B-2020-V6 on SYS (3.4–4.35 V in use).
//    Datasheet: VDD 3.3–5.3 V, DIN VIH = 0.55 x VDD, 12 mA per channel
//    (~36 mA per LED at full white), 800 kbit/s, GRB order.
//  Driver: megaTinyCore tinyNeoPixel_Static (cycle-counted, supports 10 MHz).
//    show() disables interrupts for ~29 x 30 us = 0.87 ms per frame, which has
//    to stay under the millis() tick. Above ~33 LEDs this needs another approach.
//
//  Frame pipeline (every LED_FRAME_MS):
//    1. pattern draws into a 16-bit buffer (8.8 fixed point, perceptual)
//    2. buffer x user brightness level (x pulse while in brightness mode)
//    3. overlay draws on top at STATUS_LEVEL, or replaces the ring
//    4. gamma 2.5 with interpolation, then temporal dithering: each channel's
//       rounding error is carried into the next frame
//    5. current budget: scale the whole frame down if it would exceed it
//    6. show()
//  Animations are functions of elapsed time, never of a frame count.
// =============================================================================
#include <Arduino.h>
#include <tinyNeoPixel_Static.h>
#include "ring.h"
#include "pins.h"
#include "config.h"

#define N_CH   (LED_COUNT * 3)
#define RING_Q8 ((uint16_t)LED_COUNT * 256)   // ring circumference in 1/256 LED

struct RGB { uint8_t r, g, b; };

// Wire order (G, R, B) in both buffers so the output stage is one flat loop.
static uint16_t s_buf[N_CH];    // 8.8 perceptual
static uint8_t  s_err[N_CH];    // dither carry
static uint8_t  s_out[N_CH];    // what the LEDs get
static tinyNeoPixel s_strip(LED_COUNT, PIN_LED_DATA, NEO_GRB, s_out);

static Pattern  s_pattern      = PAT_SOLID;
static uint8_t  s_brightLevel  = BRIGHT_DEFAULT;
static uint16_t s_budgetSum    = 0xFFFF;   // budget as a sum of output bytes
static Overlay  s_overlay      = OVL_NONE;
static uint8_t  s_overlayParam = 0;
static uint32_t s_overlayUntil = 0;        // 0 = no timeout
static uint32_t s_overlayStart = 0;
static uint32_t s_lastFrame    = 0;

// Gamma 2.5: out = 255 * (in / 255)^2.5. One extra entry so the interpolation
// can read [i + 1] without a bounds check.
static const uint8_t GAMMA[257] PROGMEM = {
    0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,   0,
    0,   0,   0,   0,   0,   0,   1,   1,   1,   1,   1,   1,   1,   1,   1,   1,
    1,   2,   2,   2,   2,   2,   2,   2,   2,   3,   3,   3,   3,   3,   4,   4,
    4,   4,   4,   5,   5,   5,   5,   6,   6,   6,   6,   7,   7,   7,   7,   8,
    8,   8,   9,   9,   9,  10,  10,  10,  11,  11,  12,  12,  12,  13,  13,  14,
   14,  15,  15,  15,  16,  16,  17,  17,  18,  18,  19,  19,  20,  20,  21,  22,
   22,  23,  23,  24,  25,  25,  26,  26,  27,  28,  28,  29,  30,  30,  31,  32,
   33,  33,  34,  35,  36,  36,  37,  38,  39,  40,  40,  41,  42,  43,  44,  45,
   46,  46,  47,  48,  49,  50,  51,  52,  53,  54,  55,  56,  57,  58,  59,  60,
   61,  62,  63,  64,  65,  67,  68,  69,  70,  71,  72,  73,  75,  76,  77,  78,
   80,  81,  82,  83,  85,  86,  87,  89,  90,  91,  93,  94,  95,  97,  98,  99,
  101, 102, 104, 105, 107, 108, 110, 111, 113, 114, 116, 117, 119, 121, 122, 124,
  125, 127, 129, 130, 132, 134, 135, 137, 139, 141, 142, 144, 146, 148, 150, 151,
  153, 155, 157, 159, 161, 163, 165, 166, 168, 170, 172, 174, 176, 178, 180, 182,
  184, 186, 189, 191, 193, 195, 197, 199, 201, 204, 206, 208, 210, 212, 215, 217,
  219, 221, 224, 226, 228, 231, 233, 235, 238, 240, 243, 245, 248, 250, 253, 255,
  255
};

// ---- Drawing primitives ------------------------------------------------------------
// Weights are 0..256, where 256 = the colour as given. The AVR has a hardware
// multiplier but no divider, so everything scales by multiply and shift.
static const RGB WHITE = { 255, 255, 255 };
static const RGB RED   = { 255,   0,   0 };
static const RGB GREEN = {   0, 255,   0 };

static void px_clear(void) { memset(s_buf, 0, sizeof s_buf); }

static void px_set(uint8_t i, RGB c, uint16_t w) {
  uint16_t *p = &s_buf[i * 3];
  p[0] = c.g * w; p[1] = c.r * w; p[2] = c.b * w;
}

static void add_sat(uint16_t *p, uint16_t v) {
  uint16_t s = *p + v;
  *p = s < v ? 0xFFFF : s;
}

static void px_add(uint8_t i, RGB c, uint16_t w) {
  uint16_t *p = &s_buf[i * 3];
  add_sat(&p[0], c.g * w); add_sat(&p[1], c.r * w); add_sat(&p[2], c.b * w);
}

static void fill(RGB c, uint16_t w) {
  for (uint8_t i = 0; i < LED_COUNT; i++) px_set(i, c, w);
}

// Light a point at a position between LEDs: pos is in 1/256 LED around the
// ring (0..RING_Q8-1), split between the two nearest LEDs by distance.
static void draw_aa_point(uint16_t pos_q8, RGB c, uint16_t w) {
  uint8_t i = pos_q8 >> 8, f = pos_q8 & 0xFF;
  px_add(i, c, (uint16_t)(((uint32_t)w * (256 - f)) >> 8));
  px_add(i + 1 == LED_COUNT ? 0 : i + 1, c, (uint16_t)(((uint32_t)w * f) >> 8));
}

// Triangle wave: 0 -> 254 -> 0 over phase 0..255.
static uint8_t tri8(uint8_t ph) { return ph < 128 ? ph << 1 : (uint8_t)((255 - ph) << 1); }
// Triangle wave scaled to 0..amp. (int is 16 bits here: keep the product unsigned.)
static uint8_t tri_amp(uint8_t ph, uint8_t amp) { return ((uint16_t)tri8(ph) * amp) >> 8; }

// Fully saturated colour wheel, 0..255 = one turn.
static RGB hue(uint8_t h) {
  uint16_t x = (uint16_t)h * 6;
  uint8_t f = x & 0xFF, q = 255 - f;
  switch (x >> 8) {
    case 0:  return { 255, f, 0 };
    case 1:  return { q, 255, 0 };
    case 2:  return { 0, 255, f };
    case 3:  return { 0, q, 255 };
    case 4:  return { f, 0, 255 };
    default: return { 255, 0, q };
  }
}

// Cheap repeatable noise for twinkle and fire.
static uint8_t hash8(uint8_t a, uint8_t b) {
  uint8_t x = a * 73u + b * 151u + 17u;
  x ^= x >> 3; x *= 197; x ^= x >> 4;
  return x;
}

// ---- Patterns ------------------------------------------------------------------------
// Each draws the whole ring at full scale from the current time in ms.

static void pat_solid(uint32_t) { fill({ 255, 140, 40 }, 256); }

// Hue varies by a quarter of the wheel around the ring; the base hue drifts
// through the whole wheel in ~130 s.
static void pat_gradient(uint32_t t) {
  uint8_t base = t >> 9;
  uint16_t acc = 0;
  for (uint8_t i = 0; i < LED_COUNT; i++, acc += 65536UL / LED_COUNT)
    px_set(i, hue(base + (tri8(acc >> 8) >> 2)), 256);
}

// One full wheel around the ring, one turn every ~16 s.
static void pat_rainbow(uint32_t t) {
  uint8_t base = t >> 6;
  uint16_t acc = 0;
  for (uint8_t i = 0; i < LED_COUNT; i++, acc += 65536UL / LED_COUNT)
    px_set(i, hue(base + (acc >> 8)), 256);
}

// Head moves 1.25/256 LED per ms: one lap in ~5.9 s. The tail is eight
// points behind it, each half as bright as the one before.
static void pat_comet(uint32_t t) {
  px_clear();
  uint16_t pos = (uint16_t)(((t * 5) >> 2) % RING_Q8);
  for (uint8_t k = 0; k < 8; k++) {
    draw_aa_point(pos, { 120, 180, 255 }, 256 >> k);
    pos = pos >= 160 ? pos - 160 : pos + RING_Q8 - 160;
  }
}

// Each LED has its own 2 s slots; in about a third of them it swells and fades.
static void pat_twinkle(uint32_t t) {
  for (uint8_t i = 0; i < LED_COUNT; i++) {
    uint16_t tt = (uint16_t)(t >> 3) + (uint16_t)hash8(i, 7) * 16;
    uint16_t w = 24;
    if (hash8(i, tt >> 8) < 80) w += tri_amp(tt & 0xFF, 220);
    px_set(i, { 255, 220, 160 }, w);
  }
}

// ~4.1 s period, never fully dark.
static void pat_breathe(uint32_t t) {
  fill({ 0, 80, 255 }, 40 + tri_amp(t >> 4, 216));
}

// Heat is highest along the bottom edge, tapers up both sides and leaves the
// top edge as embers. Each LED's heat wanders between random values every
// 128 ms. It never goes dark, so it can't be mistaken for the fault blink.
// Assumes the chain runs top, down the left side, bottom, up the right side
// (bring-up check in README).
static void pat_fire(uint32_t t) {
  uint8_t epoch = t >> 7, frac = t & 127;          // frac: 0..127 through the slot
  for (uint8_t i = 0; i < LED_COUNT; i++) {
    uint8_t h;
    if      (i < LED_LEFT_FIRST)   h = 28;
    else if (i < LED_BOTTOM_FIRST) h = (i - LED_LEFT_FIRST + 1) * 42;
    else if (i < LED_RIGHT_FIRST)  h = 255;
    else                           h = (LED_COUNT - i) * 51;
    int16_t n0 = hash8(i, epoch), n1 = hash8(i, epoch + 1);
    uint8_t n = n0 + (((n1 - n0) * frac) >> 7);     // 255 * 127 fits in int16
    uint8_t heat = ((uint16_t)h * (128 + (n >> 1))) >> 8;
    px_set(i, { heat, (uint8_t)(((uint16_t)heat * heat) >> 9), 0 }, 256);
  }
}

typedef void (*PatternFn)(uint32_t);
static const PatternFn PATTERNS[PAT_COUNT] = {
  pat_solid, pat_gradient, pat_rainbow, pat_comet, pat_twinkle, pat_breathe, pat_fire
};

// ---- Overlays ------------------------------------------------------------------------
// Drawn after the pattern has been scaled, so they use their own fixed level.
static uint16_t sw(uint16_t w) { return (w * (STATUS_LEVEL + 1)) >> 8; }

// Battery / charging gauge: LEDs 0..n-1 in chain order, sweeping in over 0.5 s.
static uint8_t gauge(uint8_t pct, RGB c, uint16_t elapsed) {
  uint8_t n = ((uint16_t)pct * LED_COUNT + 50) / 100;
  if (n == 0) n = 1;
  if (elapsed < 512) {
    uint8_t shown = ((elapsed * LED_COUNT) >> 9) + 1;
    if (shown < n) n = shown;
  }
  px_clear();
  for (uint8_t i = 0; i < n; i++) px_set(i, c, sw(256));
  return n;
}

// Hold progress: n = 0..30 LEDs lit, growing symmetrically from the middle
// of the top edge (between LED 4 and LED 5) around both sides.
static void hold_fill(uint8_t n) {
  px_clear();
  for (uint8_t i = 0; i < LED_COUNT; i++) {
    uint8_t d = i > 4 ? 2 * i - 9 : 9 - 2 * i;      // odd distances 1, 3, 5...
    if (d > LED_COUNT) d = 2 * LED_COUNT - d;
    if (d <= n) px_set(i, WHITE, sw(256));
  }
}

static void draw_overlay(uint32_t now) {
  uint16_t e = (uint16_t)(now - s_overlayStart);
  uint8_t  p = s_overlayParam;
  switch (s_overlay) {
    case OVL_LOW_BATTERY: {
      uint16_t ph = (uint16_t)now & 2047;
      if (ph < 256) px_set(0, RED, sw(tri8(ph) + 1));
      break;
    }
    case OVL_BRIGHTNESS:
      px_set(LED_TOP_FIRST,    WHITE, sw(256));
      px_set(LED_LEFT_FIRST,   WHITE, sw(256));
      px_set(LED_BOTTOM_FIRST, WHITE, sw(256));
      px_set(LED_RIGHT_FIRST,  WHITE, sw(256));
      break;
    case OVL_PATTERN_SEL:
      for (uint8_t i = 0; i <= p; i++) px_set(i, WHITE, sw(256));
      break;
    case OVL_COMBO_ACK:
      px_clear();
      if (!((e >> 7) & 1)) fill({ 0, 255, 255 }, sw(256));
      break;
    case OVL_BATTERY:
      gauge(p, p > 50 ? GREEN : p > 20 ? RGB{ 255, 120, 0 } : RED, e);
      break;
    case OVL_CHARGING: {
      uint8_t n = gauge(p, GREEN, e);
      px_set(n - 1, GREEN, sw(64 + tri_amp(now >> 3, 192)));   // ~2 s breathe
      break;
    }
    case OVL_CHARGED:
      fill(GREEN, sw(96));
      break;
    case OVL_POWER_ON:
      hold_fill(((uint16_t)p * 30) / 100);
      break;
    case OVL_SHUTDOWN:
      hold_fill(((uint16_t)(100 - p) * 30) / 100);
      break;
    case OVL_FAULT: {
      // p blinks (256 ms on, 256 ms off), 1 s pause, repeat.
      // Codes: 1 eFuse trip, 2 charger input fault, 3 charger thermal,
      //        4 safety timer, 5 battery OVP, 6 NTC hot/cold, 7 I2C failure.
      uint16_t ph = e % ((uint16_t)p * 512 + 1024);
      px_clear();
      if (ph < (uint16_t)p * 512 && !(ph & 256)) fill(RED, sw(256));
      break;
    }
    default: break;
  }
}

// ---- Public API ------------------------------------------------------------------------
void ring_init(void) {
  // tinyNeoPixel_Static has no begin(): the pin must be an output, held low
  // (idle level for WS2812 data). power_pins_init() already did this.
  pinMode(PIN_LED_DATA, OUTPUT);
  digitalWrite(PIN_LED_DATA, LOW);
  ring_blank_now();
}

void ring_blank_now(void) {
  memset(s_out, 0, sizeof s_out);
  memset(s_err, 0, sizeof s_err);
  s_overlay = OVL_NONE; s_overlayUntil = 0;   // nothing is showing any more
  s_strip.show();                  // leaves LED_DATA low
}

void ring_set_pattern(Pattern p)          { s_pattern = (p < PAT_COUNT) ? p : PAT_SOLID; }
Pattern ring_get_pattern(void)            { return s_pattern; }
void ring_set_brightness_level(uint8_t l) { s_brightLevel = l < BRIGHTNESS_LEVELS ? l : BRIGHT_DEFAULT; }
uint8_t ring_get_brightness_level(void)   { return s_brightLevel; }

// Each channel sinks LED_MA_PER_CHANNEL at 255, so current in mA is
// sum(bytes) * 12 / 255, and the budget as a byte sum is mA * 255 / 12 = mA * 21.25.
// Full white on all 29 LEDs is a sum of 22185 (1044 mA): anything above is "no cap".
void ring_set_budget_mA(uint16_t mA) {
  s_budgetSum = mA >= 1100 ? 0xFFFF : mA * (255 / LED_MA_PER_CHANNEL);
}

void ring_show_overlay(Overlay o, uint8_t param, uint16_t durationMs) {
  uint32_t now = millis();
  bool expired = s_overlayUntil && (int32_t)(now - s_overlayUntil) >= 0;
  if (o != s_overlay) {
    if (o < s_overlay && !expired) return;
    s_overlay      = o;
    s_overlayStart = now;
  }
  s_overlayParam = param;
  s_overlayUntil = durationMs ? (now + durationMs) | 1 : 0;   // |1: never 0
}

void ring_clear_overlay(Overlay o) {
  if (s_overlay == o) { s_overlay = OVL_NONE; s_overlayUntil = 0; }
}

bool ring_tick(uint32_t now) {
  if (now - s_lastFrame < LED_FRAME_MS) return false;
  // Fixed pacing: frames stay on a 10 ms grid even when a pass runs late.
  s_lastFrame += LED_FRAME_MS;
  if (now - s_lastFrame > 4 * LED_FRAME_MS) s_lastFrame = now;   // far behind (sleep, blocking I2C)

  if (s_overlayUntil && (int32_t)(now - s_overlayUntil) >= 0) {
    s_overlay = OVL_NONE; s_overlayUntil = 0;
  }

  // 1 + 2: pattern at the user's level. In brightness mode the pattern dips
  // to ~63 % and back about once a second (1.024 s) to mark the mode.
  uint8_t level = BRIGHTNESS_TABLE[s_brightLevel];
  if (level) {
    PATTERNS[s_pattern](now);
    uint16_t k = level + 1;
    if (s_overlay == OVL_BRIGHTNESS) k = (k * (160 + tri_amp(now >> 2, 96))) >> 8;
    if (k < 256)
      for (uint8_t i = 0; i < N_CH; i++) s_buf[i] = ((uint32_t)s_buf[i] * k) >> 8;
  } else {
    px_clear();
  }

  // 3: status on top.
  if (s_overlay != OVL_NONE) draw_overlay(now);

  // 4: gamma with linear interpolation between table entries, plus the error
  // carried from the last frame. The carry gives fractional brightness at the
  // dim end, where 8-bit output alone would step visibly.
  uint16_t sum = 0;
  for (uint8_t i = 0; i < N_CH; i++) {
    uint16_t v  = s_buf[i];
    uint8_t  hi = v >> 8, lo = v & 0xFF;
    uint8_t  g0 = pgm_read_byte(&GAMMA[hi]), g1 = pgm_read_byte(&GAMMA[hi + 1]);
    uint16_t lin = ((uint16_t)g0 << 8) + (uint8_t)(g1 - g0) * lo + s_err[i];
    s_err[i] = lin & 0xFF;
    s_out[i] = lin >> 8;
    sum += lin >> 8;
  }

  // 5: current budget.
  if (sum > s_budgetSum) {
    uint8_t f = ((uint32_t)s_budgetSum << 8) / sum;
    for (uint8_t i = 0; i < N_CH; i++) s_out[i] = ((uint16_t)s_out[i] * f) >> 8;
  }

  s_strip.show();
  return true;
}
