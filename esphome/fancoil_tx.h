// -----------------------------------------------------------------------------
// fancoil_tx.h - TAIL TRANSMITTER on the white COMM wire (milestone 3). EXPERIMENTAL.
//
// TESTED ON ONE UNIT, 1 Dec 2026 (docs/PROTOCOL.md section 14): the board accepted "fan night" and "fan auto" sent from
// here, 10 times out of 10, when the tail falls at D + 910 us. With the tail at D + 915 us it accepted none (0 of 5),
// although our own receiver read it back correctly. That is why the defaults are 905 / 112 / 1 and not 910 / 110 / 0.
// Later the same evening it also accepted fan low, fan high, +, - and on/off (off AND on). Only "mode" has never been sent.
// A press is normally not sent from here directly but through the controller (fancoil_ctl.h), which holds each key until
// the board reacts.
//
// WHAT IT DOES
//   Without the display, the board sends pre-pulse + sync + 56 bits and then the line stays high (PROTOCOL section 13).
//   The tail - where the keys travel - was made by the display. Here the ESP32 makes it: after every frame it pulls the
//   line low during the "0" ticks of the tail and lets it go during the "1" ticks.
//
// HARDWARE (docs/HARDWARE.md)
//   GPIO25 -> 10 k -> base of a BC547 ; 10 k base -> ground ; emitter -> ground ; collector -> 1.1 k -> white wire.
//   GPIO25 HIGH = the transistor conducts = the line is LOW. The ESP32 never drives the line high.
//
// TIMING
//   Interrupt on the first falling edge of GPIO34. Inside the interrupt, busy-waiting on the CPU cycle counter:
//   the pre-pulse is measured, the sync is checked edge by edge, and the start of the data (D) is taken from its
//   last rising edge. Every edge of the tail is a time from D.
//   The interrupt lasts the whole frame (about 1.7 ms, about 2.1 ms with a key), 31 times a second.
//
// WHERE THE TIMES CAME FROM (69,036 idle frames with the display connected, captures of 25 Nov 2026)
//   the tail falls at D + 910 us (97% of the frames); its start pulse rises at D + 1,020 us (76%) or + 1,031 us (20%);
//   after that, one tick per character of the pattern. Tick = 15.89 us.
//   The patterns per key are those of PROTOCOL section 5 (tools/key_tails.json). After a key tail the display held the
//   line low, usually for more than 300 us (the receiver cut there); how long exactly is NOT known - hold_us sets it.
//
// WHAT WE DO NOT KNOW: why 5 us make the difference; how long the display held the line low after a key (400 us worked);
//   whether the keys that need holding (mode, on/off) work. The decoder reads back what we send, but that is NOT a
//   sufficient check: at 915 us it read correctly and the board ignored it.
//
// The upper part is plain C++ (the edge table), so it can be tested on a PC: tools/test_tx.py.
// -----------------------------------------------------------------------------
#pragma once
#include <cstdint>
#include <cstddef>
#include <cstdio>

namespace fancoil_tx {

enum : uint8_t { K_IDLE = 0, K_AUTO, K_NIGHT, K_LOW, K_HIGH, K_MODE, K_PLUS, K_MINUS, K_ONOFF, K_COUNT };

// The tail as one character per tick, from the start pulse on: '1' = line high (we let go), '0' = low (we pull).
//   [start pulse][16 ticks = the code of the key]["continuation", different for each key]
// Idle: after the last character the line is released. Key: it is held low for hold_us and then released.
inline const char *pattern(uint8_t k) {
  static const char *const P[K_COUNT] = {
      "1" "0010000000000000" "11111100000",   // idle
      "1" "0011000000000000" "11001",         // fan auto
      "1" "0010100000000000" "1100001",       // fan night
      "1" "0010010000000000" "11000111",      // fan low
      "1" "0010001000000000" "110001011",     // fan high
      "1" "0010000010000000" "11000100011",   // mode (heat/cool)
      "1" "0010000001010000" "11000100001",   // +
      "1" "0010000000111000" "110001",        // -
      "1" "0010000100000000" "1100010011",    // on/off
  };
  return k < K_COUNT ? P[k] : P[0];
}
inline const char *key_name(uint8_t k) {
  static const char *const N[K_COUNT] = {"idle", "fan auto", "fan night", "fan low", "fan high", "mode (heat/cool)", "+", "-", "on/off"};
  return k < K_COUNT ? N[k] : "?";
}

// Settings, in microseconds except the tick (hundredths of a microsecond). They can be changed from Home Assistant
// without reflashing.
struct Config {
  int32_t start_us{905};      // from D to the command for the falling edge of the tail; on the line it shows at D + 910 us
  int32_t low_us{112};        // from that edge to the rising edge of the start pulse; on the line at D + 1,019 us
  int32_t tick_c100{1589};    // tick in hundredths of a microsecond
  int32_t rel_adv_us{1};      // how much EARLIER we release the line (the transistor takes about 1 us to switch off)
  int32_t pull_adv_us{0};     // how much EARLIER we pull it
  int32_t hold_us{400};       // after a key tail: how long we hold the line low before releasing it
};

struct Edge {
  int32_t t_c100;   // time from D, in hundredths of a microsecond
  bool pull;        // true = pull low (GPIO25 high), false = release
};
static const size_t MAX_EDGES = 28;

// Fills the edge table for key k. Returns the number of edges (always even: it ends with "release").
inline size_t build_edges(uint8_t k, const Config &c, Edge *out) {
  const char *p = pattern(k);
  const int32_t pul = c.pull_adv_us * 100, rel = c.rel_adv_us * 100;
  const int32_t R = (c.start_us + c.low_us) * 100;      // rising edge of the start pulse
  size_t n = 0;
  out[n++] = {c.start_us * 100 - pul, true};
  out[n++] = {R - rel, false};
  char prev = '1';
  int i = 1;
  for (; p[i]; i++) {
    if (p[i] == prev) continue;
    prev = p[i];
    if (n >= MAX_EDGES - 2) break;
    if (prev == '0') out[n++] = {R + i * c.tick_c100 - pul, true};
    else out[n++] = {R + i * c.tick_c100 - rel, false};
  }
  const int32_t end = R + i * c.tick_c100;
  if (k != K_IDLE) {
    if (prev == '1') out[n++] = {end - pul, true};
    out[n++] = {end + c.hold_us * 100 - rel, false};
  } else if (prev == '0') {
    out[n++] = {end - rel, false};
  }
  return n;
}

}  // namespace fancoil_tx

// -- ESP32 ONLY ----------------------------------------------------------------
#ifdef USE_ESP32
#include "driver/gpio.h"
#include "soc/gpio_reg.h"
#include "soc/soc.h"
#include "esp_attr.h"
#include "esp_rom_sys.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esphome/core/log.h"
#include "esphome/core/hal.h"

namespace fancoil_tx {

static const gpio_num_t PIN_RX = GPIO_NUM_34;   // the white wire, the same pin the remote_receiver reads
static const gpio_num_t PIN_TX = GPIO_NUM_25;   // to the base of the BC547
static const uint32_t RX_BIT = 1UL << (34 - 32);   // position of GPIO34 in the IN1 / STATUS1 registers
static const uint32_t TX_BIT = 1UL << 25;

struct State {
  // state
  volatile bool installed, enabled, idle_on, tables_ok;
  bool idle_user, idle_ctl;             // who is asking for the idle tail: the Home Assistant switch, the controller
  volatile uint8_t key;
  volatile int32_t key_frames;
  volatile uint32_t key_deadline_ms;
  uint32_t mhz, tick_cc;
  int core;
  // edge tables in CPU cycles from D, one per key
  uint32_t edge_cc[K_COUNT][MAX_EDGES];
  uint8_t edge_n[K_COUNT];
  // counters
  volatile uint32_t entries, mid, skipped, late, bad_pre, bad_sync, pre0, pre2, pre3, off_sync, sent_idle, sent_key;
  volatile uint32_t last_edge_cc, last_low_us10, last_isr_us;
  // unit off: the tail is sent from a SECOND entry of the interrupt, at the first falling edge of the long burst
  volatile bool off_wait;
  volatile uint32_t off_D, off_second, off_missed;
  volatile uint8_t off_key;
};
inline State st{};
inline Config cfg{};

static inline __attribute__((always_inline)) uint32_t cc() {
  uint32_t c;
  __asm__ __volatile__("rsr %0, ccount" : "=a"(c));
  return c;
}
static inline __attribute__((always_inline)) bool line_high() { return (REG_READ(GPIO_IN1_REG) & RX_BIT) != 0; }
static inline __attribute__((always_inline)) void pull(bool on) {
  if (on) REG_WRITE(GPIO_OUT_W1TS_REG, TX_BIT); else REG_WRITE(GPIO_OUT_W1TC_REG, TX_BIT);
}
// Waits until the line takes the level `want`. Returns false if the deadline passes.
static inline __attribute__((always_inline)) bool wait_level(bool want, uint32_t deadline, uint32_t &t) {
  for (;;) {
    t = cc();
    if (line_high() == want) return true;
    if ((int32_t) (t - deadline) > 0) return false;
  }
}
static inline __attribute__((always_inline)) void wait_until(uint32_t t) {
  while ((int32_t) (cc() - t) < 0) {}
}

// Sends the tail of key k for a frame whose data start at D, and finishes the interrupt.
static inline __attribute__((always_inline)) void send_tail_(State &s, uint32_t D, uint8_t k, uint32_t c0) {
  const uint32_t *e = s.edge_cc[k];
  const uint8_t n = s.edge_n[k];
  for (uint8_t i = 0; i < n; i++) {
    wait_until(D + e[i]);
    pull((i & 1) == 0);                // even positions = pull, odd = release
  }
  pull(false);
  if (k == K_IDLE) s.sent_idle++;
  else { s.sent_key++; s.key_frames = s.key_frames - 1; }
  REG_WRITE(GPIO_STATUS1_W1TC_REG, RX_BIT);   // the edges of this very frame have raised the flag again
  const uint32_t c1 = cc();
  s.last_edge_cc = c1;
  s.last_isr_us = (c1 - c0) / s.mhz;
}

// The interrupt. It runs from RAM and calls nothing. On every way out GPIO25 is low.
static void IRAM_ATTR isr(void *) {
  const uint32_t c0 = cc();
  State &s = st;
  s.entries++;
  const uint32_t mhz = s.mhz;

  // UNIT OFF, second entry. The frame comes as two bursts with 31 ticks high between them (bits 0-30). If the interrupt
  // held the core from the first burst to the tail, the receiver could not re-arm in time and lost the long burst
  // (1 Dec 2026: 47 times out of 47). So the first entry only notes D, and the tail goes out from here, at the first
  // falling edge of the long burst - the start of bit 31, which is always 0.
  if (s.off_wait) {
    const uint32_t dt = c0 - s.off_D, t31 = 31u * s.tick_cc;
    if (dt + 10u * mhz < t31) { s.mid++; return; }                       // too early: not that edge yet
    s.off_wait = false;
    if (dt <= t31 + 40u * mhz) {
      const uint8_t k2 = s.off_key;
      s.last_edge_cc = c0;
      if (k2 != K_IDLE && s.key_frames <= 0) { s.skipped++; return; }    // the key was released in the meantime
      s.off_second++;
      send_tail_(s, s.off_D, k2, c0);
      return;
    }
    s.off_missed++;                                                       // too late: carry on as an ordinary edge
  }

  const uint32_t gap = c0 - s.last_edge_cc;
  s.last_edge_cc = c0;
  if (gap < 2000u * mhz) { s.mid++; return; }                 // an edge in the middle of a frame, not its start
  uint8_t k;
  if (s.key_frames > 0) k = s.key;
  else if (s.idle_on) k = K_IDLE;
  else { s.skipped++; return; }
  if (!s.tables_ok) { s.skipped++; return; }
  if (line_high()) { s.late++; return; }                      // we got here late, or it was a glitch

  // 1) pre-pulse: 2 or 3 ticks low (or none: then this low is already the first one of the sync)
  uint32_t t1;
  if (!wait_level(true, c0 + 60u * mhz, t1)) { s.bad_pre++; return; }
  const uint32_t low = t1 - c0;
  s.last_low_us10 = low * 10u / mhz;
  int edges;
  if (low < 17u * mhz) { edges = 6; s.pre0++; }
  else if (low <= 52u * mhz) { edges = 8; if (low < 33u * mhz) s.pre2++; else s.pre3++; }
  else { s.bad_pre++; return; }

  // 2) sync: edges one tick apart, each within 7 us of the previous one.
  //    WITH THE UNIT OFF the 4th low lasts TWO ticks (L1 H1 L1 H1 L1 H1 L2 instead of ... L1 H1): the last rising edge
  //    comes one tick later and falls on the start of the data. Without this the transmitter never locked onto a unit
  //    that was off and could not switch it on (1 Dec 2026: 157 sync failures every 5 s).
  const uint32_t tick = s.tick_cc, tol = 7u * mhz;
  uint32_t prev = t1;
  bool lvl = true, off_form = false;
  for (int i = 0; i < edges; i++) {
    uint32_t t;
    lvl = !lvl;
    const bool last = i == edges - 1;
    if (!wait_level(lvl, prev + (last ? 2u * tick : tick) + tol, t) || (t - prev) + tol < tick) { s.bad_sync++; return; }
    if (last) off_form = (t - prev) > tick + tick / 2u;
    prev = t;
  }
  // prev = the rising edge after the 4th low of the sync. Normally the data start one tick later; with the unit off, there.
  const uint32_t D = off_form ? prev : prev + tick;
  if (off_form) {
    // unit off: leave now, so that the receiver catches the long burst; the tail is sent from the second entry
    s.off_sync++;
    s.off_D = D; s.off_key = k; s.off_wait = true;
    REG_WRITE(GPIO_STATUS1_W1TC_REG, RX_BIT);
    s.last_edge_cc = cc();
    return;
  }

  // 3) the tail
  send_tail_(s, D, k, c0);
}

// Rebuilds the tables from the settings. From the main loop, never from an interrupt.
inline void rebuild() {
  st.tables_ok = false;
  st.tick_cc = (uint32_t) ((int64_t) cfg.tick_c100 * st.mhz / 100);
  bool ok = true;
  for (uint8_t k = 0; k < K_COUNT; k++) {
    Edge ed[MAX_EDGES];
    size_t n = build_edges(k, cfg, ed);
    int32_t last = 0;
    if (n < 2 || (n & 1)) ok = false;
    for (size_t i = 0; i < n; i++) {
      if (ed[i].t_c100 <= last || ed[i].pull != ((i & 1) == 0)) ok = false;     // increasing times, pull/release alternating
      last = ed[i].t_c100;
      st.edge_cc[k][i] = (uint32_t) ((int64_t) ed[i].t_c100 * st.mhz / 100);
    }
    if (last > 400000) ok = false;                                               // no tail later than 4 ms after D
    st.edge_n[k] = (uint8_t) n;
  }
  st.tables_ok = ok;
  if (!ok) ESP_LOGE("tx", "the settings give an invalid edge table; the transmitter will not send");
}

inline void update_() {
  if (!st.installed) return;
  const bool need = st.idle_on || st.key_frames > 0;
  if (need && !st.enabled) {
    st.last_edge_cc = cc();
    REG_WRITE(GPIO_STATUS1_W1TC_REG, RX_BIT);
    gpio_intr_enable(PIN_RX);
    st.enabled = true;
  } else if (!need && st.enabled) {
    gpio_intr_disable(PIN_RX);
    st.enabled = false;
    gpio_set_level(PIN_TX, 0);
  }
}

inline bool setup() {
  st.mhz = esp_rom_get_cpu_ticks_per_us();
  st.core = xPortGetCoreID();
  gpio_config_t io = {};
  io.pin_bit_mask = 1ULL << PIN_TX;
  io.mode = GPIO_MODE_OUTPUT;
  io.pull_up_en = GPIO_PULLUP_DISABLE;
  io.pull_down_en = GPIO_PULLDOWN_DISABLE;
  io.intr_type = GPIO_INTR_DISABLE;
  gpio_config(&io);
  gpio_set_level(PIN_TX, 0);
  rebuild();
  esp_err_t e = gpio_install_isr_service(ESP_INTR_FLAG_LEVEL3);
  if (e != ESP_OK && e != ESP_ERR_INVALID_STATE) { ESP_LOGE("tx", "gpio_install_isr_service: %d", (int) e); return false; }
  const bool own_service = e == ESP_OK;
  gpio_set_intr_type(PIN_RX, GPIO_INTR_NEGEDGE);
  e = gpio_isr_handler_add(PIN_RX, isr, nullptr);       // this also enables the pin's interrupt
  gpio_intr_disable(PIN_RX);                            // ...which stays off until a tail is asked for
  if (e != ESP_OK) { ESP_LOGE("tx", "gpio_isr_handler_add: %d", (int) e); return false; }
  st.installed = true;
  ESP_LOGI("tx", "transmitter ready: GPIO%d -> BC547, interrupt on GPIO%d, core %d, %u MHz, tick %u cycles, interrupt service %s",
           (int) PIN_TX, (int) PIN_RX, st.core, (unsigned) st.mhz, (unsigned) st.tick_cc, own_service ? "ours (level 3)" : "already installed");
  update_();
  return true;
}

inline void set_idle(bool on) { st.idle_user = on; st.idle_on = st.idle_user || st.idle_ctl; update_(); }        // the Home Assistant switch
inline void set_idle_ctl(bool on) { st.idle_ctl = on; st.idle_on = st.idle_user || st.idle_ctl; update_(); }     // the controller
inline void send_key(uint8_t k, int frames) {
  if (k == K_IDLE || k >= K_COUNT) return;
  if (frames < 1) frames = 1;
  if (frames > 400) frames = 400;       // 400 frames = about 12.7 s; the longest known hold is 10 s
  st.key = k;
  st.key_deadline_ms = esphome::millis() + (uint32_t) frames * 32u + 1500u;
  st.key_frames = frames;
  ESP_LOGI("tx", "sending \"%s\" for %d frames", key_name(k), frames);
  update_();
}
inline void stop() {
  st.key_frames = 0;
  st.idle_user = st.idle_ctl = false;
  st.idle_on = false;
  update_();
  ESP_LOGI("tx", "STOP");
}
// Every 100 ms: turns the interrupt off once the key is done and idle is off.
// A key that could not be sent in time is CANCELLED: on 1 Dec 2026 the line was dead, the owner pressed a button, and
// the transmitter held it until the frames came back, a minute later. A key must not wait.
inline void poll() {
  if (st.key_frames > 0 && (int32_t) (esphome::millis() - st.key_deadline_ms) > 0) {
    const int left = st.key_frames;
    st.key_frames = 0;
    ESP_LOGW("tx", "key cancelled: %d frames were not sent in time (no frames from the board?)", left);
  }
  update_();
}

// One status line (also logged). Returns true if anything changed since the previous call.
inline bool status(char *out, size_t cap) {
  static uint32_t e0 = 0, i0 = 0, k0 = 0, f0 = 0;
  const uint32_t fails = st.late + st.bad_pre + st.bad_sync;
  const bool changed = st.entries != e0 || st.sent_idle != i0 || st.sent_key != k0 || fails != f0;
  if (!st.installed) snprintf(out, cap, "not installed");
  else if (!st.enabled) snprintf(out, cap, "off");
  else snprintf(out, cap, "%s, idle +%u, key +%u, failures +%u", st.key_frames > 0 ? key_name(st.key) : "idle",
                (unsigned) (st.sent_idle - i0), (unsigned) (st.sent_key - k0), (unsigned) (fails - f0));
  if (changed)
    ESP_LOGI("tx", "sent idle %u, key %u; entries %u (inside a frame %u, nothing to do %u); late %u, pre-pulse %u, sync %u; "
             "pre-pulse 0/2/3: %u/%u/%u; on a unit that is off %u (tails %u, missed %u); last low %u.%u us; interrupt %u us",
             (unsigned) st.sent_idle, (unsigned) st.sent_key, (unsigned) st.entries, (unsigned) st.mid, (unsigned) st.skipped,
             (unsigned) st.late, (unsigned) st.bad_pre, (unsigned) st.bad_sync, (unsigned) st.pre0, (unsigned) st.pre2, (unsigned) st.pre3, (unsigned) st.off_sync, (unsigned) st.off_second, (unsigned) st.off_missed,
             (unsigned) (st.last_low_us10 / 10), (unsigned) (st.last_low_us10 % 10), (unsigned) st.last_isr_us);
  e0 = st.entries; i0 = st.sent_idle; k0 = st.sent_key; f0 = fails;
  return changed;
}

}  // namespace fancoil_tx
#endif
