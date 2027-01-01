// PC test: runs the ESPHome component against a simulated CTS600 controller.
#include <cassert>
#include <cmath>
#include <cstdlib>
#include <deque>
#include <string>
#include <vector>

#include "../../components/nilan_cts600/nilan_cts600.h"

int g_verbose = 0;
static uint32_t g_now = 0;
// Own generator, so the dropped frames are the same on every platform (rand() differs).
static uint32_t g_seed = 1;
static int sim_rand() { g_seed = g_seed * 1103515245u + 12345u; return (g_seed >> 16) & 0x7FFF; }
namespace esphome { uint32_t millis() { return g_now; } }

using namespace esphome::nilan_cts600;
using namespace esphome::nilan_cts600::proto;

struct SimController : esphome::uart::Bus {
  // configuration
  bool echo = false;
  int drop_pct = 0;
  bool coil = true;   // without a heating coil the top display shows the room temperature
  int room = 24;
  int lang_pos() const { return coil ? 9 : 8; }
  // controller state
  std::string lang = "DANISH";
  std::vector<std::string> langs{"SUOMI", "NORWEG.", "DANISH", "SWEDISH", "FRENCH", "GERMAN", "ENGLISH"};
  int therm = 21, flow = 2, mode = 0;  // AUTO
  bool power = true;
  enum Screen { TOP, EDIT_T, EDIT_M, EDIT_F, MENU, EDIT_LANG, SHOWDATA_TITLE, SHOWDATA } screen = TOP;
  int edit_val = 0, menu_idx = 0, sd_idx = 0, lang_idx = 2;
  uint8_t prev_key = 0;
  std::deque<uint8_t> out;
  std::deque<uint8_t> *tap = nullptr;  // everything on the wire, for a listening device
  int presses = 0;

  const char *modes[3] = {"AUTO", "COOL", "HEAT"};

  bool available() override { return !out.empty(); }
  bool read_byte(uint8_t *b) override {
    if (out.empty()) return false;
    *b = out.front(); out.pop_front(); return true;
  }

  std::string pad(std::string s) { s.resize(8, ' '); return s; }

  // returns row text and blink range [b0,b1)
  void render(std::string &r0, std::string &r1, int &brow, int &b0, int &b1) {
    brow = -1; b0 = b1 = 0;
    bool en = lang == "ENGLISH";
    auto top = [&](int t, int f, const char *m) {
      r0 = pad(m);
      char buf[16]; snprintf(buf, sizeof buf, ">%d< %2d", f, t);
      r1 = std::string(buf) + "\xDF" "C";
      r1 = pad(r1);
    };
    const int shown = coil ? therm : room;
    switch (screen) {
      case TOP: top(shown, flow, power ? modes[mode] : "OFF"); break;
      case EDIT_T: top(edit_val, flow, modes[mode]); brow = 1; b0 = 4; b1 = 6; break;
      case EDIT_M: top(shown, flow, modes[edit_val]); brow = 0; b0 = 0; b1 = 4; break;
      case EDIT_F: top(shown, edit_val, modes[mode]); brow = 1; b0 = 0; b1 = 3; break;
      case MENU: {
        // Order from the Comfort 250-600 manual; HEATING only with a coil.
        static const char *items[][2] = {{"BRUGERVALG", "USER"}, {"06-05-30", "06-05-30"}, {"UGEPROGRAM", "WEEK"},
                                         {"VARME", "HEATING"}, {"K\x09LING", "COOLING"}, {"LUFTSKIFTE", "AIR"},
                                         {"LUFTFILTER", "FILTER"}, {"TEMP.", "TEMP."}, {"SPROG", "LANGUAGE"}};
        int i = menu_idx - 1;
        if (!coil && i >= 3) i++;
        r0 = pad(items[i][en ? 1 : 0]);
        r1 = pad(i == 8 ? lang : "");
        break;
      }
      case EDIT_LANG: r0 = pad(en ? "LANGUAGE" : "SPROG"); r1 = pad(langs[edit_val]); brow = 1; b0 = 0; b1 = langs[edit_val].size(); break;
      case SHOWDATA_TITLE: r0 = pad(en ? "SHOW" : "VIS"); r1 = pad("DATA"); break;
      case SHOWDATA: {
        static const char *sd[][2] = {{"STATUS", "HEATING"}, {"OUTDOOR", "T1   4\xDF" "C"}, {"SUPPLY", "T2  19\xDF" "C"},
                                      {"EXTRACT", "T5  -3\xDF" "C"}, {"EXHAUST", "T4  21\xDF" "C"}, {"INLET", "FLOW   2"}, {"SOFTWARE", "1.31"}};
        r0 = pad(sd[sd_idx][0]); r1 = pad(sd[sd_idx][1]);
        if (!en && sd_idx == 6) r0 = pad("PROGRAM");  // one Danish-only name, to test pruning
        break;
      }
    }
  }

  void press(uint8_t k) {
    presses++;
    switch (screen) {
      case TOP:
        if (k == 0x08) { screen = EDIT_T; edit_val = therm; }
        else if (k == 0x02) screen = SHOWDATA_TITLE;
        else if (k == 0x04) { screen = MENU; menu_idx = 1; }
        else if (k == 0x10) power = false;
        else if (k == 0x20) power = true;
        break;
      case EDIT_T:
        if (k == 0x02 && edit_val < 30) edit_val++;
        else if (k == 0x04 && edit_val > 5) edit_val--;
        else if (k == 0x08) { therm = edit_val; screen = EDIT_M; edit_val = mode; }
        else if (k == 0x01) screen = TOP;
        break;
      case EDIT_M:
        if (k == 0x02 && edit_val > 0) edit_val--;
        else if (k == 0x04 && edit_val < 2) edit_val++;
        else if (k == 0x08) { mode = edit_val; screen = EDIT_F; edit_val = flow; }
        else if (k == 0x01) screen = TOP;
        break;
      case EDIT_F:
        if (k == 0x02 && edit_val < 4) edit_val++;
        else if (k == 0x04 && edit_val > 1) edit_val--;
        else if (k == 0x08) { flow = edit_val; screen = TOP; }
        else if (k == 0x01) screen = TOP;
        break;
      case MENU:
        if (k == 0x04 && menu_idx < lang_pos()) menu_idx++;
        else if (k == 0x02 && menu_idx > 1) menu_idx--;
        else if (k == 0x01) screen = TOP;
        else if (k == 0x08 && menu_idx == lang_pos()) { screen = EDIT_LANG; edit_val = lang_idx; }
        break;
      case EDIT_LANG:
        if (k == 0x02 && edit_val > 0) edit_val--;
        else if (k == 0x04 && edit_val < 6) edit_val++;
        else if (k == 0x08) { lang_idx = edit_val; lang = langs[edit_val]; screen = MENU; }
        else if (k == 0x01) screen = MENU;
        break;
      case SHOWDATA_TITLE:
        if (k == 0x08) { screen = SHOWDATA; sd_idx = 0; }
        else if (k == 0x01) screen = TOP;
        break;
      case SHOWDATA:
        if (k == 0x04 && sd_idx < 6) sd_idx++;
        else if (k == 0x02 && sd_idx > 0) sd_idx--;
        else if (k == 0x01) screen = SHOWDATA_TITLE;
        break;
    }
  }

  void reply(std::vector<uint8_t> f) {
    append_crc(f);
    if (sim_rand() % 100 < drop_pct) return;
    for (auto b : f) out.push_back(b);
    if (tap) for (auto b : f) tap->push_back(b);
  }

  void write(const uint8_t *d, size_t n) override {
    std::vector<uint8_t> req(d, d + n);
    if (tap) for (auto b : req) tap->push_back(b);
    if (echo) for (auto b : req) out.push_back(b);
    assert(crc_ok(req.data(), req.size()));
    assert(req[0] == 3);
    uint8_t fc = req[1];
    if (fc == FC_REPORT_SLAVE_ID) {
      std::vector<uint8_t> data(43, 0);
      data[0] = 16; data[4] = 100; data[6] = 131;
      memcpy(&data[11], "6551720001", 10);
      data[38] = 2; data[40] = 8; data[41] = 1; data[42] = 1;
      std::vector<uint8_t> f{3, 17, (uint8_t) data.size()};
      f.insert(f.end(), data.begin(), data.end());
      reply(f);
    } else if (fc == FC_READ_HOLDING) {
      reply({3, 3, 2, 0, 0});
    } else if (fc == FC_READ_INPUT) {
      // Sensor registers T1..T16 in hundredths, low byte only (as the real controller).
      std::vector<uint8_t> f{3, FC_READ_INPUT, 32};
      for (int i = 0; i < 16; i++) {
        f.push_back(0);
        f.push_back((uint8_t) (precise[i] & 0xFF));
      }
      reply(f);
    } else if (fc == FC_PRESET_SINGLE) {
      reply(std::vector<uint8_t>(req.begin(), req.end() - 2));
    } else if (fc == FC_WI_RO_REGS) {
      uint16_t addr = (req[2] << 8) | req[3];
      uint16_t val = (req[8] << 8) | req[9];
      if (addr == 0x100) {
        if (val != 0 && val != prev_key) press(val);
        prev_key = val;
      } else if (addr == 0x2A) {
        t15_ad = val;
      }
      int r = sim_rand() % 10;
      if (r < 2) {  // LED bits
        reply({3, FC_WI_RO_BITS, 0x01, 0x00, 0x00, 0x01, 0x00, 0x01, (uint8_t) (power ? 1 : 0)});
      } else {
        std::string r0, r1; int brow, b0, b1;
        render(r0, r1, brow, b0, b1);
        int row = r < 6 ? 0 : 1;
        std::string &txt = row ? r1 : r0;
        uint8_t data[10];
        for (int i = 0; i < 8; i++) data[i] = (uint8_t) txt[i];
        data[8] = data[9] = 0;
        if (brow == row)
          for (int i = b0; i < b1; i++) data[8 + (i * 2) / 8] |= 2 << ((i * 2) & 7);
        uint16_t a = 0x200 + row * 10;
        std::vector<uint8_t> f{3, FC_WI_RO_REGS, (uint8_t) (a >> 8), (uint8_t) a, 0, 10, 0, 10};
        f.insert(f.end(), data, data + 10);
        reply(f);
      }
    }
  }
  uint16_t t15_ad = 0;
  // Matches the SHOW DATA values T1 4, T2 19, T5 -3.
  // Register 7 holds 21.37 for the EXHAUST T4 item, whose own register is empty.
  int32_t precise[16] = {412, 1937, 0, 0, -287, 0, 2137};
};

static void run(NilanCTS600 &n, int ms) {
  for (int i = 0; i < ms; i++) { g_now++; n.loop(); }
}

static int check(bool cond, const char *what) {
  printf("  %-48s %s\n", what, cond ? "ok" : "FAIL");
  return cond ? 0 : 1;
}

static int scenario(bool echo, int drop, bool coil) {
  printf("Scenario echo=%d drop=%d%% coil=%d\n", echo, drop, coil);
  SimController sim;
  sim.echo = echo;
  sim.drop_pct = drop;
  sim.coil = coil;
  NilanCTS600 n;
  n.bus_ = &sim;
  n.setup();
  int fails = 0;
  n.set_t15(21.5f);
  n.want_precise("T1");
  n.want_precise("T2");
  n.want_precise("T5");
  n.want_precise("T4");  // in SHOW DATA, but its register is empty (0x0000)
  run(n, 60000);
  fails += check(n.is_online(), "online");
  fails += check(n.product() == "6551720001", "product from slave id");
  fails += check(sim.lang == "ENGLISH", "menu language switched to English");
  fails += check(sim.screen == SimController::TOP, "back at top display");
  fails += check(n.flow() == 2 && n.thermostat() == 21 && n.mode() == "AUTO", "top display parsed");
  fails += check(n.status() == "HEATING", "SHOW DATA status");
  fails += check(n.temperature("T1") == 4 && n.temperature("T2") == 19 && n.temperature("T5") == -3, "SHOW DATA temperatures");
  fails += check(n.flow_value("INLET") == 2, "SHOW DATA flow");
  fails += check(sim.t15_ad == celsius_to_ad(21.5f), "T15 sent");
  fails += check(n.led() == "on", "LED");
  fails += check(n.display_temperature() == (coil ? 21 : 24), "display temperature kept apart from setpoint");
  fails += check(std::fabs(n.precise_temperature("T1") - 4.12f) < 0.001f &&
                     std::fabs(n.precise_temperature("T2") - 19.37f) < 0.001f &&
                     std::fabs(n.precise_temperature("T5") + 2.87f) < 0.001f,
                 "precise temperatures anchored (low byte only)");
  fails += check(std::isnan(n.precise_temperature("T3")), "precise T3 not wanted, not published");
  fails += check(n.temperature("T4") == 21 && std::isnan(n.precise_temperature("T4")),
                 "precise T4 with an empty register, not published");
  n.set_precise_register("T4", 7);
  run(n, 30000);
  fails += check(std::fabs(n.precise_temperature("T4") - 21.37f) < 0.001f, "precise T4 read from register 7");
  for (int step = 0; step < 6; step++) {  // T1 4.12 -> 5.32, across the 5.12 wrap
    sim.precise[0] += 20;
    run(n, 11000);
  }
  run(n, 30000);  // with dropped frames a SHOW DATA scan can delay the last register read
  fails += check(std::fabs(n.precise_temperature("T1") - 5.32f) < 0.001f, "precise value followed across a wrap");
  for (float bad : {0.0f, -127.0f, 85.0f, NAN}) {
    n.set_t15(bad);
    run(n, 2000);
  }
  fails += check(sim.t15_ad == celsius_to_ad(21.5f), "implausible T15 values ignored");
  n.set_t15(8.0f);
  run(n, 5000);
  fails += check(sim.t15_ad == celsius_to_ad(8.0f), "cold but plausible T15 passed on");
  n.set_t15(21.5f);

  n.set_flow(4);
  run(n, 20000);
  fails += check(sim.flow == 4 && n.flow() == 4 && n.flow_target() == -1, "set flow 2 -> 4");
  n.set_thermostat(18);
  run(n, 20000);
  fails += check(sim.therm == 18 && n.thermostat() == 18, "set thermostat 21 -> 18");
  n.set_thermostat(sim.room);  // equals the room temperature: must not be skipped
  run(n, 20000);
  fails += check(sim.therm == 24 && n.thermostat() == 24, "set thermostat to the room temperature");
  fails += check(sim.screen == SimController::TOP, "setpoint field closed afterwards");
  n.set_mode("HEAT");
  run(n, 20000);
  fails += check(sim.mode == 2 && n.mode() == "HEAT", "set mode HEAT");
  n.set_flow(1);
  n.set_flow(3);  // latest wins
  run(n, 20000);
  fails += check(sim.flow == 3, "latest flow request wins");
  n.power_off();
  run(n, 10000);
  fails += check(!sim.power && n.led() == "off", "power off");
  n.power_on();
  run(n, 10000);
  fails += check(sim.power, "power on");

  n.press(KEY_DOWN);
  run(n, 2000);
  fails += check(sim.screen == SimController::MENU && n.is_manual(), "manual key press opens menu");
  n.end_manual();
  run(n, 5000);
  fails += check(sim.screen == SimController::TOP && !n.is_manual(), "end manual returns to top");
  n.press(KEY_ENTER);
  n.press(KEY_DOWN);
  n.press(KEY_ENTER);
  run(n, 3000);
  n.end_manual();
  run(n, 10000);
  fails += check(sim.therm == 23 && n.thermostat() == 23, "setpoint changed by hand is read back");
  n.press(KEY_UP);
  run(n, 40000);
  fails += check(sim.screen == SimController::TOP, "manual mode times out to top");
  printf("  display now: '%s', key presses total %d\n", n.display_text().c_str(), sim.presses);
  return fails;
}

// A device on the same wire that only listens.
struct Wire : esphome::uart::Bus {
  std::deque<uint8_t> in;
  bool transmitted = false;
  bool available() override { return !in.empty(); }
  bool read_byte(uint8_t *b) override {
    if (in.empty()) return false;
    *b = in.front(); in.pop_front(); return true;
  }
  void write(const uint8_t *, size_t) override { transmitted = true; }
};

static void run2(NilanCTS600 &a, NilanCTS600 &b, int ms) {
  for (int i = 0; i < ms; i++) { g_now++; a.loop(); b.loop(); }
}

static int listen_scenario(int drop) {
  printf("Scenario listen only, drop=%d%%\n", drop);
  SimController sim;
  sim.coil = false;
  sim.drop_pct = drop;
  Wire wire;
  sim.tap = &wire.in;
  NilanCTS600 panel;  // stands in for the original panel
  panel.bus_ = &sim;
  panel.set_force_english(false);
  panel.setup();
  panel.set_t15(21.5f);
  NilanCTS600 l;
  l.bus_ = &wire;
  l.set_listen_only(true);
  l.set_force_english(true);  // must have no effect while listening
  l.setup();
  l.set_t15(30.0f);           // must not be sent
  int fails = 0;
  run2(panel, l, 60000);
  fails += check(!wire.transmitted, "listener never transmits");
  fails += check(l.is_online(), "listener sees the controller");
  fails += check(l.frames_seen() > 200, "frames decoded");
  if (drop == 0) fails += check(l.crc_errors() == 0 && l.unparsed_bytes() == 0, "no CRC errors or lost bytes");
  fails += check(l.product() == "6551720001", "product from the panel's handshake");
  fails += check(l.flow() == 2 && l.display_temperature() == 24, "top display decoded");
  fails += check(std::fabs(l.panel_t15() - 21.5f) < 0.2f, "panel's T15 decoded");
  fails += check(l.display_text() == panel.display_text(), "same display as the panel");
  panel.set_flow(4);
  run2(panel, l, 20000);
  fails += check(l.flow() == 4 && l.panel_key_presses() > 0, "flow change by the panel is seen");
  l.set_flow(1);
  l.press(KEY_DOWN);
  run2(panel, l, 20000);
  fails += check(!wire.transmitted && sim.flow == 4, "listener ignores control requests");
  fails += check(sim.lang == "DANISH", "language untouched");
  printf("  listener display: '%s', frames %u, crc errors %u\n", l.display_text().c_str(), l.frames_seen(), l.crc_errors());
  return fails;
}

static int read_only_scenario() {
  printf("Scenario read only (panel mode)\n");
  SimController sim;
  sim.coil = false;
  NilanCTS600 n;
  n.bus_ = &sim;
  n.set_read_only(true);  // force_english stays at its default (true)
  n.setup();
  n.set_t15(21.5f);
  int fails = 0;
  run(n, 60000);
  fails += check(n.is_online() && n.flow() == 2, "online, top display read");
  // The scan also finds the Danish VIS DATA list, without changing anything.
  fails += check(n.status() == "HEATING" && n.temperature("T5") == -3, "VIS DATA scanned in Danish, read only");
  fails += check(n.show_data_summary().find("PROGRAM=1.31") != std::string::npos, "summary lists other items");
  fails += check(sim.screen == SimController::TOP, "back at top display after the scan");
  fails += check(sim.lang == "DANISH", "language not changed");
  n.set_flow(4);
  n.set_thermostat(18);
  n.power_off();
  n.press(KEY_DOWN);
  run(n, 30000);
  fails += check(sim.flow == 2 && sim.therm == 21 && sim.power, "changes refused");
  fails += check(sim.t15_ad == celsius_to_ad(21.5f), "T15 still sent");
  n.request_english();  // the HA button: allowed in read only
  run(n, 30000);
  fails += check(sim.lang == "ENGLISH" && sim.flow == 2 && sim.therm == 21 && sim.power, "English by button in read only, nothing else changed");
  fails += check(sim.screen == SimController::TOP, "back at top display after the language change");
  run(n, 70000);  // next scan, now in English
  fails += check(n.show_data_summary().find("PROGRAM") == std::string::npos &&
                     n.show_data_summary().find("SOFTWARE=1.31") != std::string::npos,
                 "items gone from the list are dropped after a full scan");
  fails += check(n.temperature("T2") == 19 && n.flow_value("INLET") == 2, "values kept across scans");
  n.set_read_only(false);
  n.set_flow(3);
  run(n, 20000);
  fails += check(sim.flow == 3, "change works once read only is off");
  return fails;
}

int main(int argc, char **argv) {
  g_verbose = argc > 1;
  const char *seed = getenv("SIM_SEED");
  g_seed = seed ? (uint32_t) atoi(seed) : 1;
  int fails = 0;
  for (bool coil : {true, false}) {
    fails += scenario(false, 0, coil);
    fails += scenario(true, 0, coil);
    fails += scenario(false, 5, coil);
  }
  fails += listen_scenario(0);
  fails += listen_scenario(5);
  fails += read_only_scenario();
  printf(fails ? "\n%d FAILURES\n" : "\nALL PASSED\n", fails);
  return fails != 0;
}
