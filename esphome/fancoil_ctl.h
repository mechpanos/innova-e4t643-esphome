// -----------------------------------------------------------------------------
// fancoil_ctl.h - CONTROLLER: turns "I want setpoint 24 / fan night / the unit on" into key presses.
//
// WHY IT IS NEEDED (1 Dec 2026, keys sent by the transmitter, 16 frames each):
//   - a "+" or "-" of 16 frames changed the setpoint by 3 (once by 2): the board repeats for as long as the key is held.
//   - the first "+" while the display shows room temperature only shows the setpoint; it does not change it (in all 16 frames).
//   - on/off needs holding for about 1.55 s (49 frames): it only switched the unit off when the button was pressed many
//     times in quick succession.
//   - WITHOUT AN IDLE TAIL between two presses the board does not see that the key was released: three "+" of 20 frames
//     with gaps of 8 frames and no tail changed nothing. With an idle tail in the gaps, every press made exactly one step
//     (16 of 16). So the controller switches the idle tail on for as long as it is working.
//
// HOW IT WORKS: closed loop. The controller looks at EVERY frame of the board and releases the key the moment the board
//   reacts - the setpoint changed, the unit went on or off. It does not count "how many frames make one step".
//   After every press it leaves a gap, reads again what the board shows, and decides the next press.
//
// WHAT HAS BEEN SEEN ON THE UNIT (one unit, one evening): setpoint steps, on, off, off-then-on at once, the four fan
//   speeds. NOT tried: the mode change (heat <-> cool), which is sent as one hold of 55 frames WITHOUT checking the
//   result and without a second attempt, so that it cannot flip back by mistake.
//
// Plain C++ with no ESPHome dependency; tools/test_ctl.py runs it against a simulated board.
// -----------------------------------------------------------------------------
#pragma once
#include <cstdint>
#include <cstdio>
#include <cstdarg>
#include "fancoil_decode.h"
#include "fancoil_tx.h"

namespace fancoil_ctl {

// What the controller sees in each frame.
struct View {
  bool normal{false};       // an ordinary frame with 56 bits (not the "display off" pair)
  uint64_t bits{0};         // the 56 bits of THIS frame, unconfirmed
  bool power_valid{false};  // we know whether the unit is on
  bool unit_off{false};     // off at its on/off key (confirmed by 3 frames)
};

// The thing that presses the keys. On the ESP32 it is the transmitter; in the test, the simulation.
struct Driver {
  virtual void press(uint8_t key, int max_frames) = 0;   // start sending the key, for at most this many frames
  virtual void release() = 0;                            // stop now
  virtual bool pressing() = 0;                           // still sending?
  virtual void idle(bool on) = 0;                        // idle tail on every frame without a key: that is how the board sees "released"
  virtual ~Driver() {}
};

// What the digits show in this frame: whole degrees, and whether it is the setpoint or the room temperature.
inline bool shown(const View &v, bool &is_setpoint, int &value) {
  if (!v.normal) return false;
  int te = fancoil::digit_at(v.bits, 16), un = fancoil::digit_at(v.bits, 8), dc = fancoil::digit_at(v.bits, 0);
  if (te < 0 || un < 0 || un > 9 || dc < 0 || dc > 9) return false;
  is_setpoint = fancoil::bit_at(v.bits, 36);
  value = (te == 10 ? 0 : te) * 10 + un;
  return true;
}
inline fancoil::Speed speed_of(uint64_t bits) {
  unsigned s4 = ((unsigned) fancoil::bit_at(bits, 24) << 3) | ((unsigned) fancoil::bit_at(bits, 25) << 2) |
                ((unsigned) fancoil::bit_at(bits, 26) << 1) | (unsigned) fancoil::bit_at(bits, 27);
  return s4 == 0x7 ? fancoil::SPEED_AUTO : s4 == 0xB ? fancoil::SPEED_NIGHT : s4 == 0xD ? fancoil::SPEED_LOW : s4 == 0xE ? fancoil::SPEED_HIGH : fancoil::SPEED_UNKNOWN;
}
inline uint8_t key_for_speed(int s) {
  return s == fancoil::SPEED_AUTO ? fancoil_tx::K_AUTO : s == fancoil::SPEED_NIGHT ? fancoil_tx::K_NIGHT : s == fancoil::SPEED_LOW ? fancoil_tx::K_LOW : fancoil_tx::K_HIGH;
}

struct Controller {
  // limits, in frames (1 frame = about 32 ms)
  static const int PRESS_FAN = 12;    // a fan-speed press; high and low change AFTER the key is released
  static const int WAIT_FAN = 24;     // how long we wait for the change after that
  static const int POWER_MAX = 90;    // on/off is held until the state changes, at most 2.9 s (it acts at about 49 frames)
  static const int MODE_HOLD = 55;    // mode change: 1.75 s (it acts at 1.56 s; at 10 s it would toggle automatic changeover)
  static const int WAKE_MAX = 12;     // "+" to make the display show the setpoint
  static const int STEP_MAX = 20;     // "+"/"-" for ONE step: released as soon as the digit changes
  static const int GAP = 8;           // gap WITH AN IDLE TAIL between two presses
  static const int IDLE_AFTER = 30;   // the idle tail stays on for this many frames after the work is done
  static const int WAIT_POWER = 12;   // after the on/off hold: how long we wait for the state to be confirmed
  static const int MAX_TRIES = 3;
  static const int MAX_STEPS = 40;    // no request needs more steps than this
  static const int SP_MIN = 5, SP_MAX = 40;

  // what was asked for (-1 = nothing)
  int want_power{-1};   // 0 = off, 1 = on
  int want_fan{-1};     // fancoil::Speed
  int want_mode{-1};    // 1 = send ONE mode change
  int want_sp{-1};      // degrees
  int nudge{0};         // +1 / -1: one step from wherever it is
  uint32_t want_ms{0};

  // the machine
  enum Phase : uint8_t { P_IDLE, P_PRESS, P_WAIT, P_GAP };
  enum Job : uint8_t { J_NONE, J_POWER, J_FAN, J_MODE, J_WAKE, J_STEP };
  Phase phase{P_IDLE};
  Job job{J_NONE};
  int n{0}, tries{0}, steps{0}, ref{0};
  int cur_sp{-1};                       // the last setpoint seen in a frame (-1 = never seen)
  uint32_t frame_no{0}, cur_sp_frame{0}, last_frame_ms{0};
  uint32_t presses{0}, key_frames{0};   // counters for the log
  bool idle_req{false}; int idle_cnt{0};
  uint32_t last_busy_ms{0};

  char status[200]{"idle"};
  bool status_changed{true};
  void say(const char *fmt, ...) {
    va_list ap; va_start(ap, fmt); int w = vsnprintf(status, sizeof(status), fmt, ap); va_end(ap);
    if (w >= (int) sizeof(status)) {               // truncated: do not leave half a UTF-8 character at the end
      size_t L = sizeof(status) - 1;
      while (L > 0 && ((unsigned char) status[L - 1] & 0xC0) == 0x80) L--;
      if (L > 0 && ((unsigned char) status[L - 1] & 0x80)) L--;
      status[L] = 0;
    }
    status_changed = true;
  }
  bool busy() const { return phase != P_IDLE || want_power != -1 || want_fan != -1 || want_mode != -1 || want_sp != -1 || nudge != 0; }

  // -- commands --
  void set_power(bool on, uint32_t now) { want_power = on ? 1 : 0; want_ms = now; }
  void set_fan(int speed, uint32_t now) { want_fan = speed; want_ms = now; }
  void set_setpoint(int deg, uint32_t now) { if (deg < SP_MIN) deg = SP_MIN; if (deg > SP_MAX) deg = SP_MAX; want_sp = deg; nudge = 0; steps = 0; tries = 0; want_ms = now; }
  void step(int d, uint32_t now) { nudge = d > 0 ? 1 : -1; want_sp = -1; steps = 0; tries = 0; want_ms = now; }
  void change_mode(uint32_t now) { want_mode = 1; want_ms = now; }
  void abort(Driver &d, const char *why) {
    d.release();
    if (idle_req) { d.idle(false); idle_req = false; }
    want_power = want_fan = want_mode = want_sp = -1; nudge = 0;
    phase = P_IDLE; job = J_NONE; n = tries = steps = 0;
    say("stopped: %s", why);
  }

  // -- every 100 ms, even when no frames arrive --
  void tick(Driver &d, uint32_t now) {
    if (busy()) last_busy_ms = now;
    // the idle tail never stays on because the frames stopped: it also goes off by the clock
    if (idle_req && !busy() && now - last_busy_ms > 1500) { d.idle(false); idle_req = false; }
    // If the frames stop WHILE A KEY IS BEING PRESSED, everything is cancelled. During the on/off hold the limit is 5 s
    // (the receiver may see no frames while the unit is off), elsewhere 1.5 s. In a gap between presses the command is
    // not lost: it simply starts again when the frames return, or is forgotten after 30 s.
    if ((phase == P_PRESS || phase == P_WAIT) && now - last_frame_ms > (job == J_POWER ? 5000u : 1500u)) { abort(d, "no frames are arriving"); return; }
    if (phase == P_GAP && now - last_frame_ms > 1500) { phase = P_IDLE; job = J_NONE; n = 0; }
    // a command that could not start within 30 s (for example a setpoint while the unit is off) is forgotten; it does not wait
    if (phase == P_IDLE && busy() && now - want_ms > 30000) {
      want_power = want_fan = want_mode = want_sp = -1; nudge = 0;
      say("the command was forgotten: it could not be carried out within 30 s");
    }
  }

  // -- every frame of the board --
  void on_frame(const View &v, Driver &d, uint32_t now) {
    frame_no++; last_frame_ms = now; n++;
    bool is_sp = false; int val = 0;
    const bool have = shown(v, is_sp, val);
    if (have && is_sp) { cur_sp = val; cur_sp_frame = frame_no; }
    if (d.pressing()) key_frames++;
    // idle tail for as long as there is work, and a little after
    if (busy()) { if (!idle_req) { d.idle(true); idle_req = true; } idle_cnt = 0; last_busy_ms = now; }
    else if (idle_req && ++idle_cnt >= IDLE_AFTER) { d.idle(false); idle_req = false; }

    switch (phase) {
      case P_PRESS:
        switch (job) {
          case J_POWER:
            if (v.power_valid && (int) !v.unit_off == ref) { d.release(); want_power = -1; tries = 0; say("the unit went %s (held for %d frames)", ref ? "on" : "off", n); gap(); }
            else if (!d.pressing()) { phase = P_WAIT; n = 0; }     // the hold is over; the state is confirmed within a few frames
            break;
          case J_FAN:
            if (n >= PRESS_FAN || !d.pressing()) { d.release(); phase = P_WAIT; n = 0; }
            break;
          case J_MODE:
            if (n >= MODE_HOLD || !d.pressing()) { d.release(); want_mode = -1; say("mode change sent (held for %d frames, result not checked)", n); gap(); }
            break;
          case J_WAKE:
            if (have && is_sp) { d.release(); tries = 0; gap(); }
            else if (n >= WAKE_MAX || !d.pressing()) { d.release(); if (++tries >= MAX_TRIES) fail_sp("the display did not show the setpoint"); gap(); }
            break;
          case J_STEP:
            if (have && is_sp && val != ref) { d.release(); steps++; tries = 0; say("setpoint %d -> %d%s", ref, val, want_sp >= 0 && val != want_sp ? " ..." : ""); gap(); }
            else if (n >= STEP_MAX || !d.pressing()) { d.release(); if (++tries >= MAX_TRIES) fail_sp("the setpoint did not move (the unit's limit?)"); gap(); }
            break;
          default: d.release(); gap(); break;
        }
        break;
      case P_WAIT:   // on/off: waiting for confirmation; fan speed: waiting for the change
        if (job == J_POWER) {
          if (v.power_valid && (int) !v.unit_off == ref) { want_power = -1; tries = 0; say("the unit went %s", ref ? "on" : "off"); gap(); }
          else if (n >= WAIT_POWER) { if (++tries >= 2) { want_power = -1; tries = 0; say("FAILED: on/off did not change the unit"); } gap(); }
        }
        else if (v.normal && speed_of(v.bits) == want_fan) { say("fan: %s", fancoil::speed_name((fancoil::Speed) want_fan)); want_fan = -1; tries = 0; gap(); }
        else if (n >= WAIT_FAN) { if (++tries >= 2) { want_fan = -1; tries = 0; say("FAILED: the fan speed did not change"); } gap(); }
        break;
      case P_GAP:
        if (n >= GAP) { phase = P_IDLE; job = J_NONE; n = 0; }
        break;
      case P_IDLE:
        choose(v, d);
        break;
    }
  }

 protected:
  void gap() { phase = P_GAP; n = 0; }
  void start(Job j, uint8_t key, int max_frames, Driver &d) { job = j; phase = P_PRESS; n = 0; presses++; d.press(key, max_frames); }
  void fail_sp(const char *why) { want_sp = -1; nudge = 0; tries = 0; steps = 0; say("FAILED: %s", why); }

  void choose(const View &v, Driver &d) {
    // 1) on / off
    if (want_power != -1) {
      if (!v.power_valid) return;
      if ((int) !v.unit_off == want_power) { want_power = -1; }
      else { ref = want_power; say("on/off: holding until the unit goes %s", want_power ? "on" : "off"); start(J_POWER, fancoil_tx::K_ONOFF, POWER_MAX, d); return; }
    }
    if (!v.power_valid || v.unit_off || !v.normal) return;      // nothing else happens while the unit is off
    // 2) fan speed
    if (want_fan != -1) {
      if (speed_of(v.bits) == want_fan) { want_fan = -1; }
      else { say("fan -> %s", fancoil::speed_name((fancoil::Speed) want_fan)); start(J_FAN, key_for_speed(want_fan), PRESS_FAN + 2, d); return; }
    }
    // 3) mode
    if (want_mode != -1) { say("mode change: holding for %d frames", MODE_HOLD); start(J_MODE, fancoil_tx::K_MODE, MODE_HOLD + 2, d); return; }
    // 4) setpoint
    if (nudge != 0 || want_sp != -1) {
      const bool fresh = cur_sp >= 0 && frame_no - cur_sp_frame <= 2;     // the display shows the setpoint NOW
      if (!fresh) { say("setpoint: asking the display to show it"); start(J_WAKE, fancoil_tx::K_PLUS, WAKE_MAX + 2, d); return; }
      if (nudge) { set_target_from_nudge(); }
      if (cur_sp == want_sp) { say("setpoint %d", cur_sp); want_sp = -1; tries = 0; steps = 0; return; }
      if (steps >= MAX_STEPS) { fail_sp("too many steps"); return; }
      ref = cur_sp;
      start(J_STEP, want_sp > cur_sp ? fancoil_tx::K_PLUS : fancoil_tx::K_MINUS, STEP_MAX + 2, d);
    }
  }
  void set_target_from_nudge() {
    int t = cur_sp + nudge;
    if (t < SP_MIN) t = SP_MIN;
    if (t > SP_MAX) t = SP_MAX;
    want_sp = t; nudge = 0;
  }
};

inline Controller &ctl() { static Controller c; return c; }

}  // namespace fancoil_ctl

// -- ESP32 ONLY ----------------------------------------------------------------
#ifdef USE_ESP32
namespace fancoil_ctl {
struct TxDriver : Driver {
  void press(uint8_t key, int max_frames) override { fancoil_tx::send_key(key, max_frames); }
  void release() override { fancoil_tx::st.key_frames = 0; }
  bool pressing() override { return fancoil_tx::st.key_frames > 0; }
  void idle(bool on) override { fancoil_tx::set_idle_ctl(on); }
};
inline TxDriver &driver() { static TxDriver d; return d; }

// Called from the main loop as often as possible. Runs the controller once for every new frame.
inline void run(uint32_t now) {
  static uint32_t seen = 0;
  auto &t = fancoil::tracker();
  auto &c = ctl();
  if (t.frames != seen) {
    seen = t.frames;
    View v;
    v.normal = t.last_normal;
    v.bits = t.last_bits;
    v.power_valid = t.power_valid;
    v.unit_off = t.display_off;
    c.on_frame(v, driver(), now);
  }
  static uint32_t last_tick = 0;
  if (now - last_tick >= 100) { last_tick = now; c.tick(driver(), now); }
}
}  // namespace fancoil_ctl
#endif
