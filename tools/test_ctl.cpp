// test_ctl.cpp - runs the controller (esphome/fancoil_ctl.h) on a PC, against a SIMULATED board.
// Called by test_ctl.py. The "board" here is NOT the real one: it does what was seen in the captures and on the unit.
//   - "+"/"-" while the display shows room temperature: in the 4th frame it shows the setpoint and does NOT change it for
//     the whole of that press.
//   - "+"/"-" while the display shows the setpoint: one step every STEP frames for as long as it is held (STEP = 5: a press
//     of 16 frames gives 3 steps).
//   - auto/night: change in the 4th frame. low/high: change when the key is released, if it was held for 4 frames or more.
//   - on/off: in the 49th consecutive frame the state changes. mode: in the 49th it flips heat <-> cool.
//   - every accepted key: the display shows the setpoint for 630 frames (20 s).
//   - "released" is seen ONLY with an idle tail, or after 25 frames with no tail at all (on the unit, three "+" with gaps
//     of 8 frames and no tail counted as one continuous press). With noidle=1 the controller gets no idle tail: it must fail.
//   - blind=1 (default): with the unit off and ANY tail on the line (key or idle) the controller sees NO frames, as on the
//     unit before the transmitter was fixed. blind=0: it sees them (as it should after the fix).
//   - the controller sees frame N AFTER the tail of N has already gone, with LAG extra frames of delay; "on/off" reaches it
//     3 frames later (the Tracker's confirmation).
// Arguments: step=<frames per step> lag=<extra frames> min=<lower setpoint limit> max=<upper> noidle=<0|1> blind=<0|1>
#include "fancoil_ctl.h"
#include <vector>
#include <deque>
#include <string>
#include <cstring>
#include <cstdlib>

static const uint8_t SEG[10] = {0x7E, 0x30, 0x6D, 0x79, 0x33, 0x5B, 0x5F, 0x70, 0x7F, 0x7B};
static void put_digit(uint64_t &bits, int base, int d) {      // 0 = lit
  for (int i = 0; i < 7; i++) { if (SEG[d] & (1 << i)) bits &= ~(1ULL << (base + i)); else bits |= (1ULL << (base + i)); }
}

struct Board : fancoil_ctl::Driver {
  // state of the "board"
  bool on{true}; int sp{23}, room10{234}; int speed{fancoil::SPEED_AUTO}; bool cool{false};
  int show{0};                 // frames left with the setpoint on the display
  int STEP{5}, SPMIN{16}, SPMAX{30};
  // the key being held
  uint8_t key{0}; int left{0}; int run{0}; uint8_t run_key{0}; bool wake_press{false};
  bool idle_tail{false}, no_idle{false}; int quiet{0};
  void idle(bool on) override { idle_tail = on && !no_idle; }
  long total_key_frames{0}; int presses{0}, mode_changes{0}, power_changes{0};
  void press(uint8_t k, int max_frames) override { key = k; left = max_frames; presses++; }
  void release() override { left = 0; }
  bool pressing() override { return left > 0; }

  uint64_t image() const {
    uint64_t b = (1ULL << 56) - 1;
    int v = show > 0 ? sp * 10 : room10;
    put_digit(b, 0, v % 10); put_digit(b, 8, (v / 10) % 10); put_digit(b, 16, (v / 100) % 10);
    if (!cool) b &= ~(1ULL << 7); else b &= ~(1ULL << 28);
    int sb = speed == fancoil::SPEED_AUTO ? 24 : speed == fancoil::SPEED_NIGHT ? 25 : speed == fancoil::SPEED_LOW ? 26 : 27;
    b &= ~(1ULL << sb);
    b &= ~(1ULL << 31); for (int k = 32; k <= 35; k++) b &= ~(1ULL << k); b &= ~(1ULL << 37);
    if (show > 0) { b |= (1ULL << 36); b &= ~(1ULL << 38); } else { b &= ~(1ULL << 36); b |= (1ULL << 38); }
    return b;
  }
  // the tail of this frame: which key it carries (0 = none)
  void tail() {
    uint8_t k = left > 0 ? key : 0;
    if (left > 0) { left--; total_key_frames++; }
    if (!k) {
      // no key in this frame: "released" only counts with an idle tail, or after 25 frames of silence
      quiet++;
      if (run_key && (idle_tail || quiet >= 25)) {
        if (run_key == fancoil_tx::K_LOW || run_key == fancoil_tx::K_HIGH) { if (run >= 4 && on) { speed = run_key == fancoil_tx::K_LOW ? fancoil::SPEED_LOW : fancoil::SPEED_HIGH; show = 630; } }
        run_key = 0; run = 0; wake_press = false;
      }
    } else {
      quiet = 0;
      if (k == run_key) run++;
      else { run_key = k; run = 1; wake_press = false; }
    }
    if (show > 0) show--;
    if (!k) return;
    using namespace fancoil_tx;
    if (k == K_ONOFF) { if (run == 49) { on = !on; power_changes++; show = 0; } return; }
    if (!on) return;
    if (k == K_AUTO || k == K_NIGHT) { if (run == 4) { speed = k == K_AUTO ? fancoil::SPEED_AUTO : fancoil::SPEED_NIGHT; show = 630; } }
    else if (k == K_MODE) { if (run == 4) show = 630; if (run == 49) { cool = !cool; mode_changes++; show = 630; } }
    else if (k == K_PLUS || k == K_MINUS) {
      if (run == 1) wake_press = (show <= 0);
      if (wake_press) { if (run == 4) show = 630; }
      else if (run % STEP == 0) { int t = sp + (k == K_PLUS ? 1 : -1); if (t >= SPMIN && t <= SPMAX) sp = t; show = 630; }
      else show = 630;
    }
  }
};

int main(int argc, char **argv) {
  int lag = 0; bool blind_off = true; Board proto;
  for (int i = 1; i < argc; i++) {
    if (!strncmp(argv[i], "step=", 5)) proto.STEP = atoi(argv[i] + 5);
    else if (!strncmp(argv[i], "noidle=", 7)) proto.no_idle = atoi(argv[i] + 7) != 0;
    else if (!strncmp(argv[i], "blind=", 6)) blind_off = atoi(argv[i] + 6) != 0;
    else if (!strncmp(argv[i], "lag=", 4)) lag = atoi(argv[i] + 4);
    else if (!strncmp(argv[i], "min=", 4)) proto.SPMIN = atoi(argv[i] + 4);
    else if (!strncmp(argv[i], "max=", 4)) proto.SPMAX = atoi(argv[i] + 4);
  }
  struct Case { const char *name; bool on; int sp; int speed; int show; int cmd_power; int cmd_sp; int cmd_fan; int cmd_step; int cmd_mode; int later_power{-1}; };
  const Case cases[] = {
      {"setpoint 23 -> 24, display shows room", true, 23, fancoil::SPEED_AUTO, 0, -1, 24, -1, 0, 0},
      {"setpoint 23 -> 26", true, 23, fancoil::SPEED_AUTO, 0, -1, 26, -1, 0, 0},
      {"setpoint 26 -> 20", true, 26, fancoil::SPEED_AUTO, 0, -1, 20, -1, 0, 0},
      {"setpoint 24 -> 24 (no change)", true, 24, fancoil::SPEED_AUTO, 0, -1, 24, -1, 0, 0},
      {"setpoint 23 -> 25, display already shows setpoint", true, 23, fancoil::SPEED_AUTO, 300, -1, 25, -1, 0, 0},
      {"one step up from 23", true, 23, fancoil::SPEED_AUTO, 0, -1, -1, -1, +1, 0},
      {"one step down from 23", true, 23, fancoil::SPEED_AUTO, 0, -1, -1, -1, -1, 0},
      {"setpoint 29 -> 35 (above the board's limit)", true, 29, fancoil::SPEED_AUTO, 0, -1, 35, -1, 0, 0},
      {"fan auto -> night", true, 23, fancoil::SPEED_AUTO, 0, -1, -1, fancoil::SPEED_NIGHT, 0, 0},
      {"fan auto -> high", true, 23, fancoil::SPEED_AUTO, 0, -1, -1, fancoil::SPEED_HIGH, 0, 0},
      {"fan high -> low", true, 23, fancoil::SPEED_HIGH, 0, -1, -1, fancoil::SPEED_LOW, 0, 0},
      {"switch off", true, 23, fancoil::SPEED_AUTO, 0, 0, -1, -1, 0, 0},
      {"switch on", false, 23, fancoil::SPEED_AUTO, 0, 1, -1, -1, 0, 0},
      {"switch on and setpoint 25 together", false, 23, fancoil::SPEED_AUTO, 0, 1, 25, -1, 0, 0},
      {"switch on, when it is already on", true, 23, fancoil::SPEED_AUTO, 0, 1, -1, -1, 0, 0},
      {"setpoint 25 with the unit off (must be forgotten)", false, 23, fancoil::SPEED_AUTO, 0, -1, 25, -1, 0, 0},
      {"mode change", true, 23, fancoil::SPEED_AUTO, 0, -1, -1, -1, 0, 1},
      {"night and setpoint 21 together", true, 23, fancoil::SPEED_AUTO, 0, -1, 21, fancoil::SPEED_NIGHT, 0, 0},
      {"switch off, and 10 s later on", true, 23, fancoil::SPEED_AUTO, 0, 0, -1, -1, 0, 0, 1},
      {"switch on, and 10 s later off", false, 23, fancoil::SPEED_AUTO, 0, 1, -1, -1, 0, 0, 0},
  };
  int bad = 0;
  for (const Case &cs : cases) {
    Board b = proto; b.on = cs.on; b.sp = cs.sp; b.speed = cs.speed; b.show = cs.show;
    fancoil_ctl::Controller c;
    std::deque<fancoil_ctl::View> pipe;      // frames on their way to the controller
    std::deque<bool> onq{b.on, b.on, b.on};  // the on/off confirmation is 3 frames late
    uint32_t now = 1000;
    int minsp = b.sp, maxsp = b.sp; int frames = 0; bool cmd = false;
    for (int f = 0; f < 3000; f++) {         // 3000 frames = about 95 s
      now += 32;
      if (f == 10 && !cmd) {
        cmd = true;
        if (cs.cmd_power >= 0) c.set_power(cs.cmd_power, now);
        if (cs.cmd_sp >= 0) c.set_setpoint(cs.cmd_sp, now);
        if (cs.cmd_fan >= 0) c.set_fan(cs.cmd_fan, now);
        if (cs.cmd_step) c.step(cs.cmd_step, now);
        if (cs.cmd_mode) c.change_mode(now);
      }
      if (f == 320 && cs.later_power >= 0) c.set_power(cs.later_power, now);
      // 1) the board sends the 56 bits of frame f; 2) the tail of f goes out with whatever the controller HAD decided
      fancoil_ctl::View v; v.normal = b.on; v.bits = b.image(); v.power_valid = true;
      onq.push_back(b.on); v.unit_off = !onq.front(); onq.pop_front();
      b.tail();
      // 3) the controller sees the frame (with lag) and decides about the NEXT tail
      // with the unit off and a tail on the line the controller gets no frame
      const bool blind = blind_off && !v.normal && (b.pressing() || b.idle_tail);
      if (!blind) pipe.push_back(v);
      if ((int) pipe.size() > lag) { c.on_frame(pipe.front(), b, now); pipe.pop_front(); }
      c.tick(b, now);
      if (b.sp < minsp) minsp = b.sp;
      if (b.sp > maxsp) maxsp = b.sp;
      if (cmd && !c.busy() && !b.pressing() && frames == 0) frames = f - 10;
    }
    // what we expect
    int exp_sp = cs.sp; bool exp_on = cs.on; int exp_speed = cs.speed; int exp_mode = 0;
    if (cs.cmd_power >= 0) exp_on = cs.cmd_power;
    const bool mid_on = exp_on;
    if (cs.later_power >= 0) exp_on = cs.later_power;
    if (exp_on && cs.cmd_sp >= 0) exp_sp = cs.cmd_sp > b.SPMAX ? b.SPMAX : cs.cmd_sp < b.SPMIN ? b.SPMIN : cs.cmd_sp;
    if (exp_on && cs.cmd_step) exp_sp = cs.sp + cs.cmd_step;
    if (exp_on && cs.cmd_fan >= 0) exp_speed = cs.cmd_fan;
    if (exp_on && cs.cmd_mode) exp_mode = 1;
    int lo = exp_sp < cs.sp ? exp_sp : cs.sp, hi = exp_sp > cs.sp ? exp_sp : cs.sp;
    bool ok = b.sp == exp_sp && b.on == exp_on && b.speed == exp_speed && b.mode_changes == exp_mode && minsp >= lo && maxsp <= hi &&
              !c.busy() && !b.pressing() && !b.idle_tail && b.power_changes == (cs.on != mid_on ? 1 : 0) + (mid_on != exp_on ? 1 : 0);
    if (!ok) bad++;
    printf("%s %-52s setpoint %d (range %d-%d), %s, %s, mode changes %d, %d presses, %ld key frames, finished in %d frames: \"%s\"\n",
           ok ? "OK  " : "WRONG", cs.name, b.sp, minsp, maxsp, b.on ? "on" : "off", fancoil::speed_name((fancoil::Speed) b.speed),
           b.mode_changes, b.presses, b.total_key_frames, frames, c.status);
  }
  return bad ? 1 : 0;
}
