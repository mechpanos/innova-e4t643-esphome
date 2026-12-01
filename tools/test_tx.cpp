// test_tx.cpp - tries the transmitter's edge table (esphome/fancoil_tx.h) on a PC, on frames that have NO tail.
// Called by test_tx.py. Input (stdin), one burst per line: <v1> <v2> ...   (microseconds; positive = high)
// Arguments: name=value pairs for the settings (start_us, low_us, tick_c100, rel_adv_us, pull_adv_us, hold_us)
//            and delay_rel_us=N: the transistor lets the line go N us later than it is told to (a simulation).
//
// For every frame without a tail and for every key: it lays the intervals during which the transmitter pulls low over
// the board's burst (line = board AND NOT transmitter), cuts the burst where the line stays constant for 300 us (as the
// receiver does), and hands it to the SAME decoder that reads the tails of the real display.
// Output, one line per key:  K <index> <frames> <parsed> <idle> <right key> <same 56 bits>
#include "fancoil_decode.h"
#include "fancoil_tx.h"
#include <vector>
#include <string>
#include <iostream>
#include <sstream>
#include <algorithm>
#include <cstring>
#include <cstdlib>

static fancoil::Key expected(uint8_t k) {
  using namespace fancoil;
  static const Key M[fancoil_tx::K_COUNT] = {KEY_NONE, KEY_AUTO, KEY_NIGHT, KEY_LOW, KEY_HIGH, KEY_MODE, KEY_PLUS, KEY_MINUS, KEY_ONOFF};
  return M[k];
}

int main(int argc, char **argv) {
  fancoil_tx::Config c;
  double delay_rel = 0;
  for (int i = 1; i < argc; i++) {
    char *eq = strchr(argv[i], '=');
    if (!eq) continue;
    std::string name(argv[i], eq - argv[i]);
    int v = atoi(eq + 1);
    if (name == "start_us") c.start_us = v; else if (name == "low_us") c.low_us = v; else if (name == "tick_c100") c.tick_c100 = v;
    else if (name == "rel_adv_us") c.rel_adv_us = v; else if (name == "pull_adv_us") c.pull_adv_us = v; else if (name == "hold_us") c.hold_us = v;
    else if (name == "delay_rel_us") delay_rel = v;
    else { fprintf(stderr, "unknown setting %s\n", name.c_str()); return 2; }
  }
  std::vector<std::vector<int32_t>> frames;
  std::string line;
  while (std::getline(std::cin, line)) {
    std::istringstream is(line);
    std::vector<int32_t> b; long v;
    while (is >> v) b.push_back((int32_t) v);
    if (b.empty()) continue;
    fancoil::Frame f = fancoil::parse(b.data(), b.size());
    if (f.ok && f.no_tail) frames.push_back(b);
  }
  const double T = fancoil::TICK;
  for (uint8_t k = 0; k < fancoil_tx::K_COUNT; k++) {
    fancoil_tx::Edge ed[fancoil_tx::MAX_EDGES];
    size_t ne = fancoil_tx::build_edges(k, c, ed);
    unsigned parsed = 0, idle = 0, keyok = 0, same = 0;
    for (auto &b : frames) {
      fancoil::Frame f0 = fancoil::parse(b.data(), b.size());
      // D as the interrupt finds it: one tick after the rising edge that follows the 4th low of the sync
      size_t start = f0.pre ? 2 : 0;
      double t = 0; std::vector<double> edges{0};
      for (int32_t v : b) { t += std::abs((double) v); edges.push_back(t); }
      double D = edges[start + 7] + T;
      // events: (time, source 0 = board / 1 = transmitter, new level)
      struct Ev { double t; int src; bool lvl; };
      std::vector<Ev> ev;
      for (size_t i = 0; i < b.size(); i++) ev.push_back({edges[i], 0, b[i] > 0});
      ev.push_back({edges[b.size()], 0, true});                       // after the burst the board leaves the line high
      for (size_t i = 0; i < ne; i++) ev.push_back({D + ed[i].t_c100 / 100.0 + (ed[i].pull ? 0 : delay_rel), 1, ed[i].pull});
      std::stable_sort(ev.begin(), ev.end(), [](const Ev &a, const Ev &b2) { return a.t < b2.t; });
      bool board = false, pull = false, cur = false; double last = 0;
      std::vector<int32_t> out;
      for (auto &e : ev) {
        if (e.src == 0) board = e.lvl; else pull = e.lvl;
        bool lvl = board && !pull;
        if (lvl == cur) continue;
        double d = e.t - last;
        if (d >= 300) break;                                          // the receiver closes the burst after 300 us of no change
        if (e.t > 0) out.push_back((int32_t) lround(cur ? d : -d));
        cur = lvl; last = e.t;
      }
      fancoil::Frame f = fancoil::parse(out.data(), out.size());
      if (!f.ok) continue;
      parsed++;
      if ((f.bits & ((1ULL << 55) - 1)) == (f0.bits & ((1ULL << 55) - 1))) same++;
      if (f.tail_idle) idle++;
      else if (f.tail_ok && fancoil::key_of(f.tail) == expected(k) && k != fancoil_tx::K_IDLE) keyok++;
    }
    printf("K %u %zu %u %u %u %u\n", (unsigned) k, frames.size(), parsed, idle, keyok, same);
  }
  return 0;
}
