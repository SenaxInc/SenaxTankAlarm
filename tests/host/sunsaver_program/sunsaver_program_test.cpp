// Host tests for programming a SunSaver MPPT from the TankAlarm client:
// TankAlarm-112025-Common/src/TankAlarm_SunSaverProgram.h (what may be written, in which order,
// and the run that writes it and restarts the controller). They run against the simulated
// SunSaver MPPT of the OptaView tests (../optaview/sim_sunsaver.h), through OptaView's Modbus
// master, one register per request, as the client does it with ArduinoModbus.
//
//   make test ARDUINOJSON_DIR=<ArduinoJson v7.4.3>/src
//
// Three sweeps carry most of the weight. They take the run that goes well and disturb it at
// every single request in turn: one frame lost or damaged, two frames lost in a row, and the
// controller's power gone for good. Whatever the outcome, the controller must be left with
// settings that are in order, with no register changed that the plan does not name, and not
// waiting for a restart that nobody will send.
//
// The code under test is compiled as C++14, the dialect of the Opta's compiler.

#include "test_support.h"  // ../optaview: the test macros, the simulator and the OptaView headers

#include <algorithm>
#include <functional>
#include <limits>

#include "TankAlarm_SunSaverProgram.h"
#include "TankAlarm_SunSaverReport.h"

namespace ss = sunsaver;

// CHECK_EQ compares numbers. This one compares two texts, and shows the one it got.
#define CHECK_TEXT(actual, expected)                                                              \
  do {                                                                                            \
    ++gChecks;                                                                                    \
    const std::string checkActual = (actual);                                                     \
    const std::string checkExpected = (expected);                                                 \
    if (checkActual != checkExpected)                                                             \
      reportFailure(__FILE__, __LINE__, #actual " is " #expected, "it is: \"" + checkActual + "\""); \
  } while (0)

// ============================================================================
// What the tests share
// ============================================================================

static const uint16_t A_ARRAY_FAULT = 0x0012;
static const uint16_t A_LOAD_STATE = 0x001A;
static const uint16_t A_LOAD_FAULT = 0x001B;
static const uint16_t A_V_LVD = 0x001C;
static const uint16_t A_COIL_RESTART = 0x00FF;
static const uint16_t EDIT_ARRAY = 1u << 5;
static const uint16_t EDIT_LOAD = 1u << 6;

// The registers a run may write, by address, in the order a factory-default controller gets
// them. Written out here a second time, from the specification's table.
static const uint16_t A_EV_REG = 0xE000, A_EV_FLOAT = 0xE001, A_ET_FLOAT = 0xE002, A_ET_FLOATLB = 0xE003;
static const uint16_t A_EV_EQ = 0xE007;
static const uint16_t A_EV_REG2 = 0xE00D, A_EV_FLOAT2 = 0xE00E, A_ET_FLOAT2 = 0xE00F, A_ET_FLOATLB2 = 0xE010;
static const uint16_t A_EV_EQ2 = 0xE014;
static const uint16_t A_EV_TEMPCOMP = 0xE01A, A_EV_HVD = 0xE01B, A_EV_HVR = 0xE01C, A_EVB_REF_LIM = 0xE01D;
static const uint16_t A_EV_LVD = 0xE022, A_EV_LVR = 0xE023, A_ER_ICOMP = 0xE026;

// Bank 1's absorption voltage goes up (14.00 V to 14.20 V), so it waits until temperature
// compensation is off; everything else of the charge comes down.
static const uint16_t kPlanAddrs[ss::PLAN_ENTRIES] = {
    A_EV_EQ,      A_EV_EQ2,    A_EV_HVD,      A_EV_HVR,      A_EVB_REF_LIM, A_EV_FLOAT,
    A_ET_FLOAT,   A_ET_FLOATLB, A_EV_REG2,    A_EV_FLOAT2,   A_ET_FLOAT2,   A_ET_FLOATLB2,
    A_EV_TEMPCOMP, A_EV_REG,   A_ER_ICOMP,    A_EV_LVR,      A_EV_LVD};

// One request a test's bus sent.
struct Asked {
  char kind;  // 'r' a register read, 'w' a register written, 'c' a coil switched on
  uint16_t addr;
  uint16_t value;
  ss::IoStatus status;
  uint64_t at;   // the simulator's clock when it went out
  uint64_t end;  // and when its answer was in, or the master gave up on it
};

static bool wordAt(const SimSunSaver &sim, uint16_t addr, uint16_t *word) {
  const std::map<uint16_t, uint16_t>::const_iterator it = sim.regs.find(addr);
  if (it == sim.regs.end()) {
    return false;
  }
  *word = it->second;
  return true;
}

static uint16_t reg(const SimSunSaver &sim, uint16_t addr) {
  uint16_t word = 0;
  CHECK_MSG(wordAt(sim, addr, &word), "the simulator has no register 0x%04X", addr);
  return word;
}

// True while the lower register of a pair is below the upper one. A pair with a register the
// simulator does not have is not judged.
static bool pairInOrder(const SimSunSaver &sim, uint16_t lower, uint16_t upper) {
  uint16_t low = 0;
  uint16_t high = 0;
  return !wordAt(sim, lower, &low) || !wordAt(sim, upper, &high) || low < high;
}

static bool settingsInOrder(const SimSunSaver &sim) {
  return pairInOrder(sim, A_EV_HVR, A_EV_HVD) && pairInOrder(sim, A_EV_FLOAT, A_EV_REG) &&
         pairInOrder(sim, A_EV_FLOAT2, A_EV_REG2) && pairInOrder(sim, A_EV_LVD, A_EV_LVR);
}

static bool editPending(const SimSunSaver &sim) {
  return (reg(sim, A_ARRAY_FAULT) & EDIT_ARRAY) != 0 || (reg(sim, A_LOAD_FAULT) & EDIT_LOAD) != 0;
}

// While a controller waits for a restart its stored LVD may not be the one in effect, so the
// scale of its live readings is not proven (sunsaver::storedLvdInEffect()) and a run counts the
// lower of the two battery readings. 13.80 V with x100 is 13.34 V with x96.667: above the
// recommended profile's LVR of 13.25 V either way. The default 13.68 V is not (13.23 V).
static void chargeForPending(SimSunSaver &sim) { sim.regs[0x0008] = sim.volts(13.80); }

// What a battery gets from the settings a controller holds, where the order of a run's writes
// could make it worse: the highest voltage each bank charges to in each stage, held under the
// regulation ceiling (which is not temperature-compensated) and the HVD, at battery temperatures
// from -40 C to 80 C (the controller compensates between ETb_min and ETb_max, -30 C and 80 C as
// it comes; the compensation adds to a setting on a cold battery and takes from it on a warm one);
// and the LVD in effect, which the load current compensation pulls down, at a few load currents.
// The specification gives the HVD "at 25 C", so compensated; it is judged both ways, in case it is
// not. 0 is off in EV_eq, EV_float, EV_hvd and Evb_ref_lim, and a stage that is off charges to
// nothing.
static const double kHarmCelsius[] = {-40.0, -30.0, -20.0, -10.0, 0.0,  10.0, 20.0, 25.0,
                                      30.0,  35.0,  40.0,  50.0,  60.0, 70.0, 80.0};
static const int kHarmTemps = (int)(sizeof(kHarmCelsius) / sizeof(kHarmCelsius[0]));

struct Harm {
  double charge[2][3][kHarmTemps][2];  // bank, stage (absorption, float, equalization), battery
                                       // temperature, the HVD compensated (0) or not (1)
  double lvd[3];                       // with no load current, 5 A and 15 A
};

static uint16_t wordIn(const std::map<uint16_t, uint16_t> &regs, uint16_t addr) {
  const std::map<uint16_t, uint16_t>::const_iterator it = regs.find(addr);
  return it == regs.end() ? 0 : it->second;
}

static Harm harmOf(const std::map<uint16_t, uint16_t> &regs) {
  static const uint16_t kStages[2][3] = {{A_EV_REG, A_EV_FLOAT, A_EV_EQ}, {A_EV_REG2, A_EV_FLOAT2, A_EV_EQ2}};
  static const double kAmps[3] = {0.0, 5.0, 15.0};
  // Only the low byte counts, as a compensation to take away above 25 C.
  const double voltsPerC = (wordIn(regs, A_EV_TEMPCOMP) & 0xFF) * 100.0 / 65536.0;
  const uint16_t hvd = wordIn(regs, A_EV_HVD);
  const uint16_t ceiling = wordIn(regs, A_EVB_REF_LIM);
  Harm harm;
  for (int b = 0; b < 2; ++b) {
    for (int s = 0; s < 3; ++s) {
      const uint16_t word = wordIn(regs, kStages[b][s]);
      for (int t = 0; t < kHarmTemps; ++t) {
        const double compensation = voltsPerC * (25.0 - kHarmCelsius[t]);
        for (int h = 0; h < 2; ++h) {
          double volts = (s != 0 && word == 0) ? 0.0 : ss::voltsFromRaw(word, ss::SCALE_100) + compensation;
          if (hvd != 0) {
            volts = std::min(volts, ss::voltsFromRaw(hvd, ss::SCALE_100) + (h == 0 ? compensation : 0.0));
          }
          if (ceiling != 0) {
            volts = std::min(volts, ss::voltsFromRaw(ceiling, ss::SCALE_100));
          }
          harm.charge[b][s][t][h] = volts;
        }
      }
    }
  }
  const double ohms = ss::ohmsFromRaw(wordIn(regs, A_ER_ICOMP));
  for (int a = 0; a < 3; ++a) {
    harm.lvd[a] = ss::voltsFromRaw(wordIn(regs, A_EV_LVD), ss::SCALE_100) - ohms * kAmps[a];
  }
  return harm;
}

// Empty while `now` is no worse for the battery than the worse of `before` and `after`: no
// charge voltage above the higher of the two, no LVD below the lower. Otherwise what is worse.
static std::string harmBeyond(const Harm &now, const Harm &before, const Harm &after) {
  static const char *const kStage[3] = {"absorption", "float", "equalization"};
  char text[240];
  for (int b = 0; b < 2; ++b) {
    for (int s = 0; s < 3; ++s) {
      for (int t = 0; t < kHarmTemps; ++t) {
        for (int h = 0; h < 2; ++h) {
          const double most = std::max(before.charge[b][s][t][h], after.charge[b][s][t][h]);
          if (now.charge[b][s][t][h] > most + 1e-9) {
            snprintf(text, sizeof(text),
                     "bank %d charges to %.3f V in %s at %.0f C (the HVD %s), above %.3f V before and %.3f V after",
                     b + 1, now.charge[b][s][t][h], kStage[s], kHarmCelsius[t], h == 0 ? "compensated" : "not compensated",
                     before.charge[b][s][t][h], after.charge[b][s][t][h]);
            return text;
          }
        }
      }
    }
  }
  static const int kAmps[3] = {0, 5, 15};
  for (int a = 0; a < 3; ++a) {
    const double least = std::min(before.lvd[a], after.lvd[a]);
    if (now.lvd[a] < least - 1e-9) {
      snprintf(text, sizeof(text), "the LVD in effect at %d A is %.3f V, below %.3f V before and %.3f V after", kAmps[a],
               now.lvd[a], before.lvd[a], after.lvd[a]);
      return text;
    }
  }
  return std::string();
}

// The temperature index of `celsius` in a Harm.
static int harmTemp(double celsius) {
  for (int t = 0; t < kHarmTemps; ++t) {
    if (kHarmCelsius[t] == celsius) {
      return t;
    }
  }
  return 0;
}

// How often a bus of these tests told a run or a look that its line had yet to settle
// (TestBus::settleMs()): that one began with a pause.
static long gStartsHeld = 0;

// The Bus of these tests. It keeps a list of what was asked, lets a test act just before a
// request goes out, and looks at the controller's memory before every request: the settings
// must be in order at every moment of a run, not only at its end.
struct TestBus : ss::Bus {
  SimSunSaver &sim;
  ModbusMaster &master;
  uint8_t function;
  std::vector<Asked> log;
  std::function<void(size_t index, char kind, uint16_t addr)> before;
  // Where it says so, the line has not gone quiet for the request at `index` (in the log, which
  // lists such a request too): the client's port does not send it, and it comes back
  // SSIO_NOT_SENT once the port's wait for a quiet line is up. Nothing reaches the controller.
  std::function<bool(size_t index, char kind, uint16_t addr)> busy;
  long disorder;
  uint8_t slave;       // the Modbus id the requests go to
  size_t stretchFrom;  // from this request on, each one gets a reply that does not answer it, and
                       // takes as long as ArduinoModbus may then take (ss::modbusRequestLimitMs())
  uint32_t overrunMs;  // and this much longer: more than the bus says a request may take
  // With watchHarm set, the settings are also judged before every request: never worse for the
  // battery than the worse of harmBefore and harmAfter (harmBeyond()).
  bool watchHarm;
  Harm harmBefore;
  Harm harmAfter;
  long harmful;
  std::string firstHarm;
  // Replies that come late, as the client's port would hand them to a run. Where lateBy gives a
  // time for a request, the controller carries the request out as always, and its reply reaches
  // the client that long after the request went out: after the request was given up, when that
  // is more than the Modbus timeout. Replies come in the order of their requests, so a reply
  // that is held back holds back those behind it, and they follow it promptMs apart. What comes
  // while no request waits is dropped: the port drops it before it sends. A request that waits
  // takes the first reply that comes within its timeout for its own, as ArduinoModbus does when
  // it is a reply of its kind: to a read any register's word, to a write any acknowledgement.
  // A reply of another kind answers nothing: ArduinoModbus then sleeps for a timeout, drops what
  // has come by then, and the request ends without a reply.
  std::function<uint32_t(size_t index, char kind, uint16_t addr)> lateBy;
  uint32_t promptMs;
  struct Owed {
    char kind;
    uint16_t addr;
    uint16_t word;
    ss::IoStatus status;
    uint64_t due;  // the simulator's clock when it reaches the client
    size_t index;  // of its request, in the log
  };
  std::deque<Owed> owed;        // the replies on their way, in the order of their requests
  std::vector<size_t> strayed;  // the requests that took a reply to another request for their own,
  std::vector<size_t> misread;  // and of those, the reads that took the word of another register
  // What the client's port tells a run at its first step (settleMs()): how much is left of
  // SETTLE_MS since the last request on the line ended, whoever made it. Here that is the last
  // request of this bus that went out, a run's or a look's, or one that a test says another
  // talker made, the poll's say (otherTalked, and otherEndedAt on the simulator's clock).
  // Requests before settleFrom do not count: the client has restarted since, and its port knows
  // of none. settleSays, when not 0, is what the bus tells whatever the clock reads. settleTold
  // keeps its last answer, and settleAsked counts them.
  bool otherTalked;
  uint64_t otherEndedAt;
  size_t settleFrom;
  uint16_t settleSays;
  uint16_t settleTold;
  long settleAsked;

  TestBus(SimSunSaver &s, ModbusMaster &m)
      : sim(s),
        master(m),
        function(MB_FC_READ_INPUT),
        disorder(0),
        slave(1),
        stretchFrom((size_t)-1),
        overrunMs(0),
        watchHarm(false),
        harmful(0),
        promptMs(10),
        otherTalked(false),
        otherEndedAt(0),
        settleFrom(0),
        settleSays(0),
        settleTold(0),
        settleAsked(0) {}

  ss::IoStatus readRegister(uint16_t addr, uint16_t *raw) override {
    if (notSent('r', addr, 0)) {
      return ss::SSIO_NOT_SENT;
    }
    const uint64_t at = announce('r', addr);
    uint16_t word = 0;
    const MbResult result = master.readRegisters(slave, function, addr, 1, &word);
    return noted('r', addr, 0, at, result, word, raw);
  }

  ss::IoStatus writeRegister(uint16_t addr, uint16_t raw) override {
    if (notSent('w', addr, raw)) {
      return ss::SSIO_NOT_SENT;
    }
    const uint64_t at = announce('w', addr);
    return noted('w', addr, raw, at, master.writeRegister(slave, addr, raw));
  }

  ss::IoStatus writeCoil(uint16_t addr) override {
    if (notSent('c', addr, 0xFF00)) {
      return ss::SSIO_NOT_SENT;
    }
    const uint64_t at = announce('c', addr);
    return noted('c', addr, 0xFF00, at, master.writeCoil(slave, addr, true));
  }

  // The simulator's clock is the client's here: a Station waits on it, and only on it.
  uint32_t millisNow() override { return (uint32_t)sim.elapsedMs(); }
  uint16_t timeoutMs() const override { return (uint16_t)master.responseTimeoutMs; }
  // The client's port is ArduinoModbus: the tests hold a run to what that may take.
  uint32_t requestLimitMs() const override { return ss::modbusRequestLimitMs(timeoutMs()); }
  // And it tells a run how long the line is to be left alone before its first request.
  uint16_t settleMs() override {
    ++settleAsked;
    settleTold = settleSays;
    uint64_t ended = 0;
    if (settleSays == 0 && lastEnded(log.size(), &ended)) {
      const uint64_t now = sim.elapsedMs();
      if (now < ended + ss::SETTLE_MS) {
        settleTold = (uint16_t)(ended + ss::SETTLE_MS - now);
      }
    }
    gStartsHeld += settleTold != 0 ? 1 : 0;
    return settleTold;
  }
  // When the last request on the line ended before the request at `index` of the log, as the
  // client's port knows it. False when it knows of none.
  bool lastEnded(size_t index, uint64_t *ended) const {
    bool talked = otherTalked;
    *ended = otherEndedAt;
    for (size_t i = index; i-- > settleFrom;) {
      if (log[i].status != ss::SSIO_NOT_SENT) {  // one that did not go out is no request on the line
        if (!talked || log[i].end > *ended) {
          *ended = log[i].end;
        }
        talked = true;
        break;
      }
    }
    return talked;
  }
  // The first request of a run or a look, at `index` of the log, went out on a line that had
  // settled: SETTLE_MS at least after the request before it ended.
  void checkSettledAt(size_t index) const {
    uint64_t ended = 0;
    if (index < log.size() && lastEnded(index, &ended)) {
      CHECK_MSG(log[index].at >= ended + ss::SETTLE_MS,
                "request %u began a run %lld ms after the request before it on the line ended", (unsigned)index,
                (long long)log[index].at - (long long)ended);
    }
  }

  size_t count(char kind) const {
    size_t n = 0;
    for (size_t i = 0; i < log.size(); ++i) {
      n += log[i].kind == kind ? 1 : 0;
    }
    return n;
  }

  size_t count(char kind, uint16_t addr) const {
    size_t n = 0;
    for (size_t i = 0; i < log.size(); ++i) {
      n += (log[i].kind == kind && log[i].addr == addr) ? 1 : 0;
    }
    return n;
  }

  // The index of the n-th request of a kind (n from 0), or the log's size when there is none.
  size_t nth(char kind, size_t n) const {
    for (size_t i = 0; i < log.size(); ++i) {
      if (log[i].kind == kind && n-- == 0) {
        return i;
      }
    }
    return log.size();
  }

  // The requests of a kind that went out (not SSIO_NOT_SENT).
  size_t sent(char kind) const {
    size_t n = 0;
    for (size_t i = 0; i < log.size(); ++i) {
      n += (log[i].kind == kind && log[i].status != ss::SSIO_NOT_SENT) ? 1 : 0;
    }
    return n;
  }

 private:
  bool notSent(char kind, uint16_t addr, uint16_t value) {
    if (!busy || !busy(log.size(), kind, addr)) {
      return false;
    }
    const uint64_t at = sim.elapsedMs();
    sim.advance(ss::MODBUS_QUIET_WAIT_MS);
    const Asked asked = {kind, addr, value, ss::SSIO_NOT_SENT, at, sim.elapsedMs()};
    log.push_back(asked);
    return true;
  }

  uint64_t announce(char kind, uint16_t addr) {
    if (before) {
      before(log.size(), kind, addr);
    }
    if (log.size() >= stretchFrom) {
      sim.failNext(SimSunSaver::FAULT_WRONG_SLAVE);  // it is carried out, and its reply is another slave's
    }
    if (!settingsInOrder(sim)) {
      ++disorder;
    }
    if (watchHarm) {
      const std::string why = harmBeyond(harmOf(sim.regs), harmBefore, harmAfter);
      if (!why.empty() && harmful++ == 0) {
        firstHarm = why;
      }
    }
    return sim.elapsedMs();
  }

  void waitUntil(uint64_t when) {
    if (sim.elapsedMs() < when) {
      sim.advance((uint32_t)(when - sim.elapsedMs()));
    }
  }

  // What the request at the end of the log gets back with the replies of lateBy on the line.
  // `status` and `*word` are the controller's own answer to it, and become what the client's
  // port hands the run.
  ss::IoStatus received(char kind, uint16_t addr, uint64_t at, ss::IoStatus status, uint16_t *word) {
    const size_t index = log.size();
    while (!owed.empty() && owed.front().due <= at) {
      owed.pop_front();  // it came while nothing waited
    }
    const uint32_t late = lateBy(index, kind, addr);
    if (owed.empty() && late == 0) {
      return status;  // nothing is on its way, and its own answer comes as always
    }
    if (status == ss::SSIO_OK || status == ss::SSIO_REFUSED) {
      Owed own = {kind, addr, *word, status, late != 0 ? at + late : sim.elapsedMs(), index};
      if (!owed.empty() && own.due < owed.back().due + promptMs) {
        own.due = owed.back().due + promptMs;  // behind the replies before it
      }
      owed.push_back(own);
    }
    const uint64_t deadline = at + timeoutMs();
    if (owed.empty() || owed.front().due > deadline) {
      waitUntil(deadline);
      return ss::SSIO_NO_REPLY;
    }
    const Owed first = owed.front();
    waitUntil(first.due);
    if (first.kind != kind) {
      waitUntil(first.due + timeoutMs());
      while (!owed.empty() && owed.front().due <= sim.elapsedMs()) {
        owed.pop_front();
      }
      return ss::SSIO_NO_REPLY;
    }
    owed.pop_front();
    if (first.index != index) {
      strayed.push_back(index);
      if (kind == 'r' && first.addr != addr) {
        misread.push_back(index);
      }
    }
    *word = first.word;
    return first.status;
  }

  ss::IoStatus noted(char kind, uint16_t addr, uint16_t value, uint64_t at, const MbResult &result, uint16_t word = 0,
                     uint16_t *raw = nullptr) {
    ss::IoStatus status = ss::SSIO_NO_REPLY;
    if (result.status == MB_OK) {
      status = ss::SSIO_OK;
    } else if (result.status == MB_EXCEPTION) {
      status = ss::SSIO_REFUSED;
    }
    if (lateBy) {
      status = received(kind, addr, at, status, &word);
    }
    if (status == ss::SSIO_OK && raw != nullptr) {
      *raw = word;
    }
    if (log.size() >= stretchFrom) {
      // libmodbus sleeps for a response timeout after such a reply: the request takes the most
      // that one may take.
      const uint64_t until = at + requestLimitMs() + overrunMs;
      if (sim.elapsedMs() < until) {
        sim.advance((uint32_t)(until - sim.elapsedMs()));
      }
    }
    const Asked asked = {kind, addr, value, status, at, sim.elapsedMs()};
    log.push_back(asked);
    return status;
  }
};

// A controller, the line to it, and a programmer, driven the way the client drives it: a few
// requests per step, a pause between the steps, a longer one after a request without a reply,
// and go() wherever the run waits for it.
struct Station {
  SimSunSaver sim;
  ModbusMaster master;
  TestBus bus;
  ss::Programmer programmer;

  uint8_t budget;
  uint32_t gapMs;
  uint8_t refuseAt;              // refuse(REFUSE_JOURNAL) at this Commit point, where go() would be called
  std::vector<uint8_t> commits;  // the Commit points the run waited at
  unsigned steps;
  bool finished;
  long settles;                  // steps that ended on the first answer after a request without a reply
  long askedAgain;               // and of those, the ones whose register was then asked again: no value was taken
  long startsHeld;               // runs and looks whose first step made no request: the line had yet to settle

  explicit Station(double voltsNumerator = 100.0, double settingsNumerator = 0.0)
      : sim(voltsNumerator, settingsNumerator),
        master(sim),
        bus(sim, master),
        budget(4),
        gapMs(250),
        refuseAt(ss::COMMIT_NONE),
        steps(0),
        finished(false),
        settles(0),
        askedAgain(0),
        startsHeld(0) {
    sim.configure(9600, MB_8N2);
  }

  // What the requests from `from` up to `index` leave owed at the request at `index`, which was
  // answered. `*owed`: one of them went out and got no reply, and none has been answered since.
  // `*other`: the answer, to a read, may be the reply to one of those that tells nothing of its
  // register now: a read of another register, or a read from before a write or a restart
  // command that got no reply either. A request that did not go out changes nothing.
  void owedAt(size_t from, size_t index, bool *owed, bool *other) const {
    *owed = false;
    *other = false;
    size_t first = index;
    while (first > from &&
           (bus.log[first - 1].status == ss::SSIO_NO_REPLY || bus.log[first - 1].status == ss::SSIO_NOT_SENT)) {
      --first;
    }
    const bool read = bus.log[index].kind == 'r';
    bool readOwed = false;
    for (size_t i = first; i < index; ++i) {
      if (bus.log[i].status == ss::SSIO_NOT_SENT) {
        continue;
      }
      *owed = true;
      if (bus.log[i].kind != 'r') {
        *other = *other || (read && readOwed);
      } else {
        readOwed = true;
        *other = *other || (read && bus.log[i].addr != bus.log[index].addr);
      }
    }
  }

  // Steps the programmer until no run is under way.
  //
  // The first answer since a request went without a reply may be the reply to that request, come
  // late, and the reply to the request it answered then comes next. So that answer ends its step,
  // and the run asks for a pause of SETTLE_MS at least before its next request. And when a read
  // of another register is among the requests that went unanswered, the answer may be that
  // register's word: the run asks the same register once more, after the pause, and takes its
  // value from that. Past its cut (NOTE_TIME_LIMIT) a run does neither: it takes the shortest
  // way to its end. A pause that falls on a commit point comes with the step after go().
  //
  // And a run, a recovery or a look that takes a run up again begins on a line that has settled.
  // Its first step asks the bus how much longer the line is to be left alone, and it asks once.
  // Where the bus tells a time, that step makes no request, and the run asks for a pause of that
  // long, SETTLE_MS at most. `fromStart` is false for a run that a test has stepped already.
  void drive(bool fromStart = true) {
    finished = false;
    const long toldBefore = bus.settleAsked;
    const size_t from = bus.log.size();  // what went before is another run's, or a look's
    bool settleKept = false;             // the pause is still to come: the run waited at a commit point
    bool sameAgain = false;              // the next request has to ask sameAddr again
    uint16_t sameAddr = 0;
    for (unsigned guard = 0; guard < 4000 && !finished; ++guard) {
      const size_t had = bus.log.size();
      const bool ended = programmer.step(bus, budget);
      ++steps;
      const size_t made = bus.log.size() - had;
      CHECK_MSG(made <= budget, "a step made %u requests with a budget of %u", (unsigned)made, (unsigned)budget);
      if (guard == 0 && fromStart) {
        CHECK_MSG(bus.settleAsked - toldBefore == 1, "the first step asked the bus %ld times how long the line is to settle",
                  bus.settleAsked - toldBefore);
        if (bus.settleTold != 0) {
          const uint16_t want = bus.settleTold < ss::SETTLE_MS ? bus.settleTold : ss::SETTLE_MS;
          CHECK_MSG(made == 0 && !ended && !programmer.missed() && programmer.awaiting() == ss::COMMIT_NONE &&
                        programmer.pauseMs() == want,
                    "the line was to settle for %u ms more: the first step made %u requests and asked for a pause of "
                    "%u ms",
                    (unsigned)bus.settleTold, (unsigned)made, (unsigned)programmer.pauseMs());
          ++startsHeld;
        }
      }
      const bool pastCut = (programmer.result().notes & ss::NOTE_TIME_LIMIT) != 0;
      if (settleKept) {
        settleKept = false;
        if (!pastCut && !ended) {
          CHECK_MSG(made == 0 && programmer.pauseMs() >= ss::SETTLE_MS,
                    "the step after a commit point made %u requests and asked for a pause of %u ms: the answer before "
                    "it was the first since a request without a reply",
                    (unsigned)made, (unsigned)programmer.pauseMs());
        }
      }
      if (sameAgain && made > 0) {
        sameAgain = false;
        if (!pastCut) {
          CHECK_MSG(bus.log[had].kind == 'r' && bus.log[had].addr == sameAddr,
                    "request %u is %c 0x%04X: 0x%04X was to be asked again, its first answer may have been another "
                    "register's",
                    (unsigned)had, bus.log[had].kind, bus.log[had].addr, sameAddr);
          ++askedAgain;
        }
      }
      for (size_t i = had; i < bus.log.size(); ++i) {
        if (bus.log[i].status != ss::SSIO_OK && bus.log[i].status != ss::SSIO_REFUSED) {
          continue;
        }
        bool owed = false;
        bool other = false;
        owedAt(from, i, &owed, &other);
        if (!owed || pastCut) {
          continue;
        }
        ++settles;
        CHECK_MSG(i + 1 == bus.log.size(),
                  "request %u is the first answered since one without a reply, and the step went on", (unsigned)i);
        if (ended) {
          continue;
        }
        if (programmer.awaiting() != ss::COMMIT_NONE) {
          settleKept = true;
        } else {
          CHECK_MSG(programmer.pauseMs() >= ss::SETTLE_MS,
                    "request %u is the first answered since one without a reply, and the run asks for a pause of %u ms",
                    (unsigned)i, (unsigned)programmer.pauseMs());
        }
        if (other) {
          sameAgain = true;
          sameAddr = bus.log[i].addr;
        }
      }
      // A request that got no reply ends its step, and the programmer says so. So does one that
      // did not go out.
      for (size_t i = had; i + 1 < bus.log.size(); ++i) {
        CHECK_MSG(bus.log[i].status != ss::SSIO_NO_REPLY, "request %u got no reply and the step went on", (unsigned)i);
        CHECK_MSG(bus.log[i].status != ss::SSIO_NOT_SENT, "request %u was not sent and the step went on", (unsigned)i);
      }
      CHECK_EQ(programmer.missed(), made > 0 && (bus.log.back().status == ss::SSIO_NO_REPLY ||
                                                 bus.log.back().status == ss::SSIO_NOT_SENT));
      if (programmer.awaiting() != ss::COMMIT_NONE) {
        CHECK(!ended);
        CHECK(programmer.active());
        commits.push_back(programmer.awaiting());
        // A run that waits makes no request, however often it is stepped.
        const size_t waitingAt = bus.log.size();
        CHECK(!programmer.step(bus, budget));
        CHECK_EQ(bus.log.size(), waitingAt);
        if (refuseAt == programmer.awaiting()) {
          programmer.refuse(ss::REFUSE_JOURNAL);
          settleKept = false;  // the run has ended
        } else {
          programmer.go();
        }
        continue;
      }
      if (ended) {
        finished = true;
        if (programmer.missed()) {
          sim.advance(master.responseTimeoutMs);  // the client's line rest, before anything else is sent
        }
        break;
      }
      uint32_t wait = programmer.missed() ? master.responseTimeoutMs : gapMs;
      if (programmer.pauseMs() > wait) {
        wait = programmer.pauseMs();
      }
      sim.advance(wait);
    }
    CHECK_MSG(finished, "the run did not end within %u steps", steps);
    CHECK(!programmer.active());
    CHECK_MSG(bus.settleAsked - toldBefore == (fromStart ? 1 : 0),
              "the run asked the bus %ld times how long the line is to settle", bus.settleAsked - toldBefore);
    if (fromStart) {
      bus.checkSettledAt(from);
    }
  }

  const ss::ProgramResult &run(const ss::Profile &profile = ss::lifepo4Profile(), bool loadCurrentAllowed = true) {
    programmer.start(profile, loadCurrentAllowed);
    drive();
    return programmer.result();
  }
};

// Every reply-less request is followed by silence for a Modbus timeout, and every restart
// command that was not refused by the wait the controller needs to come back. Both are counted
// from the end of the request: a request to a controller that is off ends after a whole timeout
// by itself, and one whose reply was garbage ends at once. A request that did not go out, on a
// line that was not quiet, is followed by the same rest as one without a reply.
static void checkPausesIn(const std::vector<Asked> &log, uint32_t timeoutMs) {
  for (size_t i = 0; i + 1 < log.size(); ++i) {
    const uint64_t gap = log[i + 1].at - log[i].end;  // from the moment the master was done with it
    if (log[i].status == ss::SSIO_NO_REPLY || log[i].status == ss::SSIO_NOT_SENT) {
      CHECK_MSG(gap >= timeoutMs, "request %u got no reply, and the next one went out %llu ms later",
                (unsigned)i, (unsigned long long)gap);
    }
    if (log[i].kind == 'c' && log[i].status != ss::SSIO_REFUSED && log[i].status != ss::SSIO_NOT_SENT) {
      CHECK_MSG(gap >= ss::RESTART_WAIT_MS, "restart command at request %u, and the next request went out %llu ms later",
                (unsigned)i, (unsigned long long)gap);
    }
  }
}

static void checkPauses(const Station &station) { checkPausesIn(station.bus.log, station.master.responseTimeoutMs); }

// What a fresh controller of the same kind holds: for "nothing else was changed".
static bool onlyPlanChanged(const SimSunSaver &sim, const SimSunSaver &fresh) {
  bool same = true;
  for (std::map<uint16_t, uint16_t>::const_iterator it = fresh.regs.begin(); it != fresh.regs.end(); ++it) {
    const uint16_t addr = it->first;
    bool planned = false;
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      planned = planned || kPlanAddrs[i] == addr;
    }
    // The fault words and the LVD in effect are the controller's own doing.
    if (planned || addr == A_ARRAY_FAULT || addr == A_LOAD_FAULT || addr == A_V_LVD) {
      continue;
    }
    uint16_t now = 0;
    if (!wordAt(sim, addr, &now) || now != it->second) {
      fprintf(stderr, "  register 0x%04X changed from 0x%04X to 0x%04X\n", addr, it->second, now);
      same = false;
    }
  }
  return same;
}

// The words a controller has to hold for a profile, from the simulator's own encoding.
static uint16_t wantedWord(const SimSunSaver &sim, uint16_t addr, const ss::Profile &profile) {
  switch (addr) {
    case A_EV_REG:
    case A_EV_REG2:
      return sim.setVolts(profile.absorbCv / 100.0);
    case A_EV_FLOAT:
    case A_EV_FLOAT2:
      return sim.setVolts(profile.floatCv / 100.0);
    case A_ET_FLOAT:
    case A_ET_FLOATLB:
    case A_ET_FLOAT2:
    case A_ET_FLOATLB2:
      return profile.absorbSeconds;
    case A_EV_HVD:
    case A_EVB_REF_LIM:
      return sim.setVolts(profile.hvdCv / 100.0);
    case A_EV_HVR:
      return sim.setVolts(profile.hvrCv / 100.0);
    case A_EV_LVD:
      return sim.setVolts(profile.lvdCv / 100.0);
    case A_EV_LVR:
      return sim.setVolts(profile.lvrCv / 100.0);
    default:
      return 0;
  }
}

static bool holdsProfile(const SimSunSaver &sim, const ss::Profile &profile) {
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    if (reg(sim, kPlanAddrs[i]) != wantedWord(sim, kPlanAddrs[i], profile)) {
      return false;
    }
  }
  return true;
}

static void holdProfile(SimSunSaver &sim, const ss::Profile &profile) {
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    sim.regs[kPlanAddrs[i]] = wantedWord(sim, kPlanAddrs[i], profile);
  }
  sim.regs[A_V_LVD] = sim.volts(profile.lvdCv / 100.0);  // the LVD in effect follows at a restart
}

// Every register of the plan holds what it held before the run or what the run wants: never a
// third word.
static bool beforeOrTarget(const SimSunSaver &sim, const SimSunSaver &fresh, const ss::Profile &profile) {
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    const uint16_t now = reg(sim, kPlanAddrs[i]);
    if (now != reg(fresh, kPlanAddrs[i]) && now != wantedWord(sim, kPlanAddrs[i], profile)) {
      return false;
    }
  }
  return true;
}

static const ss::PlanEntry *entryFor(const ss::ProgramResult &result, uint16_t addr) {
  for (uint8_t i = 0; i < result.planned; ++i) {
    if (ss::item(result.entries[i].item).addr == addr) {
      return &result.entries[i];
    }
  }
  return nullptr;
}

static uint8_t statusOf(const ss::ProgramResult &result, uint16_t addr) {
  const ss::PlanEntry *entry = entryFor(result, addr);
  CHECK_MSG(entry != nullptr, "the result has no entry for 0x%04X", addr);
  return entry != nullptr ? entry->status : (uint8_t)0xFF;
}

static ss::Snapshot snapshotOf(const std::map<uint16_t, uint16_t> &regs) {
  ss::Snapshot snapshot;
  ss::clearSnapshot(&snapshot);
  for (uint8_t i = 0; i < ss::ITEM_COUNT; ++i) {
    const std::map<uint16_t, uint16_t>::const_iterator it = regs.find(ss::item(i).addr);
    if (it != regs.end()) {
      snapshot.raw[i] = it->second;
      snapshot.status[i] = ss::SSIO_OK;
    } else {
      snapshot.status[i] = ss::SSIO_REFUSED;
    }
  }
  return snapshot;
}

static ss::Snapshot snapshotOf(const SimSunSaver &sim) { return snapshotOf(sim.regs); }

template <typename Describe>
static std::string textFrom(Describe describe) {
  char buffer[400];
  ss::Text text(buffer, sizeof(buffer));
  describe(&text);
  CHECK(!text.truncated());
  return std::string(buffer);
}

static bool plainAscii(const char *text) {
  if (text == nullptr || text[0] == '\0') {
    return false;
  }
  for (const char *p = text; *p != '\0'; ++p) {
    if (*p < 0x20 || *p > 0x7E) {
      return false;
    }
  }
  return true;
}

// The requests of a run on a factory-default controller in which nothing goes wrong. After each
// restart command the controller misses one request while it restarts.
typedef std::vector<std::pair<char, uint16_t> > Sequence;

static Sequence quietRun() {
  Sequence s;
  for (uint8_t i = 0; i < ss::ITEM_COUNT; ++i) {
    s.push_back(std::make_pair('r', ss::item(i).addr));
  }
  s.push_back(std::make_pair('c', A_COIL_RESTART));
  s.push_back(std::make_pair('r', A_ARRAY_FAULT));  // no answer
  s.push_back(std::make_pair('r', A_ARRAY_FAULT));
  s.push_back(std::make_pair('r', A_LOAD_FAULT));
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    if (kPlanAddrs[i] == A_EV_EQ || kPlanAddrs[i] == A_ER_ICOMP) {
      continue;  // already 0 in a factory-default controller
    }
    s.push_back(std::make_pair('w', kPlanAddrs[i]));
    s.push_back(std::make_pair('r', kPlanAddrs[i]));
  }
  s.push_back(std::make_pair('r', A_LOAD_STATE));
  s.push_back(std::make_pair('r', A_ARRAY_FAULT));
  s.push_back(std::make_pair('r', A_LOAD_FAULT));
  s.push_back(std::make_pair('c', A_COIL_RESTART));
  s.push_back(std::make_pair('r', A_ARRAY_FAULT));  // no answer
  s.push_back(std::make_pair('r', A_ARRAY_FAULT));
  s.push_back(std::make_pair('r', A_LOAD_FAULT));
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    s.push_back(std::make_pair('r', kPlanAddrs[i]));
  }
  s.push_back(std::make_pair('r', A_LOAD_STATE));
  return s;
}

static void checkSequence(const TestBus &bus, const Sequence &want) {
  CHECK_EQ(bus.log.size(), want.size());
  for (size_t i = 0; i < bus.log.size() && i < want.size(); ++i) {
    CHECK_MSG(bus.log[i].kind == want[i].first && bus.log[i].addr == want[i].second,
              "request %u was %c 0x%04X, expected %c 0x%04X", (unsigned)i, bus.log[i].kind, bus.log[i].addr,
              want[i].first, want[i].second);
  }
}

// ============================================================================
// What can be asked for
// ============================================================================
static void testProfile() {
  const ss::Profile good = ss::lifepo4Profile();
  CHECK_EQ(good.absorbCv, 1420);
  CHECK_EQ(good.floatCv, 1350);
  CHECK_EQ(good.absorbSeconds, 900);
  CHECK_EQ(good.hvdCv, 1445);
  CHECK_EQ(good.hvrCv, 1360);
  CHECK_EQ(good.lvdCv, 1310);
  CHECK_EQ(good.lvrCv, 1325);
  CHECK_EQ(ss::validateProfile(good), 0);
  // The battery it is meant for switches itself off above 14.8 V: the charger must give up first.
  CHECK(good.hvdCv < 1480);

  // Each limit: the last value inside passes, the first one outside sets its own bit and no other.
  struct Case {
    uint16_t ss::Profile::*field;
    uint16_t value;
    uint16_t errors;
  };
  const Case cases[] = {
      {&ss::Profile::absorbCv, 1380, 0},  // with the float voltage lowered below, see the loop
      {&ss::Profile::absorbCv, 1375, ss::PROFILE_ABSORB},
      {&ss::Profile::absorbCv, 1435, 0},
      {&ss::Profile::absorbCv, 1440, ss::PROFILE_HVD},  // closer than 0.10 V to the HVD of 14.45
      {&ss::Profile::floatCv, 1320, 0},
      {&ss::Profile::floatCv, 1315, ss::PROFILE_FLOAT},
      {&ss::Profile::floatCv, 1390, 0},
      {&ss::Profile::floatCv, 1395, ss::PROFILE_FLOAT},
      {&ss::Profile::absorbSeconds, 60, 0},
      {&ss::Profile::absorbSeconds, 59, ss::PROFILE_TIME},
      {&ss::Profile::absorbSeconds, 14400, 0},
      {&ss::Profile::absorbSeconds, 14401, ss::PROFILE_TIME},
      {&ss::Profile::absorbSeconds, 0, ss::PROFILE_TIME},
      {&ss::Profile::hvdCv, 1430, 0},
      {&ss::Profile::hvdCv, 1425, ss::PROFILE_HVD},
      {&ss::Profile::hvdCv, 1500, 0},
      {&ss::Profile::hvdCv, 1505, ss::PROFILE_HVD},
      {&ss::Profile::hvrCv, 1320, 0},
      {&ss::Profile::hvrCv, 1315, ss::PROFILE_HVR},
      {&ss::Profile::hvrCv, 1425, 0},
      {&ss::Profile::hvrCv, 1430, ss::PROFILE_HVR},  // closer than 0.20 V to the HVD
      {&ss::Profile::lvdCv, 1000, 0},
      {&ss::Profile::lvdCv, 995, ss::PROFILE_LVD},
      {&ss::Profile::lvdCv, 1315, 0},
      {&ss::Profile::lvdCv, 1320, ss::PROFILE_LVR},  // closer than 0.10 V to the LVR of 13.25
      {&ss::Profile::lvrCv, 1320, 0},
      {&ss::Profile::lvrCv, 1315, ss::PROFILE_LVR},
      {&ss::Profile::lvrCv, 1360, 0},
      {&ss::Profile::lvrCv, 1365, ss::PROFILE_LVR},
      {&ss::Profile::lvdCv, 1312, ss::PROFILE_GRID},
      {&ss::Profile::absorbCv, 1421, ss::PROFILE_GRID},
      {&ss::Profile::hvrCv, 1361, ss::PROFILE_GRID},
      {&ss::Profile::floatCv, 1351, ss::PROFILE_GRID},
      {&ss::Profile::hvdCv, 1446, ss::PROFILE_GRID},
      {&ss::Profile::lvrCv, 1327, ss::PROFILE_GRID},  // each of the six voltages is looked at
  };
  for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
    ss::Profile profile = good;
    if (cases[i].field == &ss::Profile::absorbCv && cases[i].value < 1400) {
      profile.floatCv = 1330;  // keeps the float voltage below a low absorption voltage
    }
    profile.*(cases[i].field) = cases[i].value;
    CHECK_MSG(ss::validateProfile(profile) == cases[i].errors, "case %u: errors 0x%X, expected 0x%X", (unsigned)i,
              (unsigned)ss::validateProfile(profile), (unsigned)cases[i].errors);
  }
  {
    // The limits that do not depend on another value, at their far ends.
    ss::Profile profile = good;
    profile.absorbCv = 1460;
    profile.hvdCv = 1470;
    CHECK_EQ(ss::validateProfile(profile), 0);
    profile.absorbCv = 1465;
    profile.hvdCv = 1475;
    CHECK_EQ(ss::validateProfile(profile), ss::PROFILE_ABSORB);
    profile = good;
    profile.hvdCv = 1500;
    profile.hvrCv = 1440;
    CHECK_EQ(ss::validateProfile(profile), 0);
    profile.hvrCv = 1445;
    CHECK_EQ(ss::validateProfile(profile), ss::PROFILE_HVR);
    profile = good;
    profile.lvdCv = 1330;
    profile.lvrCv = 1340;
    CHECK_EQ(ss::validateProfile(profile), 0);
    profile.lvdCv = 1335;
    profile.lvrCv = 1345;
    CHECK_EQ(ss::validateProfile(profile), ss::PROFILE_LVD);
    // The float voltage has to stay below the absorption voltage, wherever that is.
    profile = good;
    profile.absorbCv = 1385;
    profile.floatCv = 1385;
    CHECK_EQ(ss::validateProfile(profile), ss::PROFILE_FLOAT);
    profile.floatCv = 1380;
    CHECK_EQ(ss::validateProfile(profile), 0);
  }
  {
    // Everything wrong at once, and values that would wrap a 16-bit sum.
    const ss::Profile bad = {0, 0, 0, 0, 0, 0, 0};
    CHECK_EQ(ss::validateProfile(bad), ss::PROFILE_ABSORB | ss::PROFILE_FLOAT | ss::PROFILE_TIME | ss::PROFILE_HVD |
                                           ss::PROFILE_HVR | ss::PROFILE_LVD | ss::PROFILE_LVR);
    const ss::Profile huge = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    CHECK_EQ(ss::validateProfile(huge), ss::PROFILE_ABSORB | ss::PROFILE_FLOAT | ss::PROFILE_TIME | ss::PROFILE_HVD |
                                            ss::PROFILE_HVR | ss::PROFILE_LVD | ss::PROFILE_LVR);
    ss::Profile wrap = good;
    wrap.lvdCv = 0xFFFA;  // + 10 wraps to 4 in 16 bits
    wrap.lvrCv = 1325;
    CHECK((ss::validateProfile(wrap) & ss::PROFILE_LVR) != 0);
    wrap = good;
    wrap.absorbCv = 0xFFFA;
    CHECK((ss::validateProfile(wrap) & ss::PROFILE_HVD) != 0);
    wrap = good;
    wrap.hvrCv = 0xFFF0;
    CHECK((ss::validateProfile(wrap) & ss::PROFILE_HVR) != 0);
  }
  // What the limits allow, the charger check accepts for a LiFePO4 battery: the two do not drift apart.
  {
    ss::VoltRange absorb = {0.0, 0.0};
    ss::VoltRange floating = {0.0, 0.0};
    ss::chargeRanges(ss::CHEMISTRY_LIFEPO4, &absorb, &floating);
    for (uint16_t cv = 1300; cv <= 1500; cv = (uint16_t)(cv + 5)) {
      ss::Profile profile = good;
      profile.absorbCv = cv;
      profile.floatCv = 1320;
      profile.hvdCv = 1500;
      const bool allowed = (ss::validateProfile(profile) & ss::PROFILE_ABSORB) == 0;
      CHECK_EQ(allowed, cv / 100.0 >= absorb.low - 0.001 && cv / 100.0 <= absorb.high + 0.001);
      profile = good;
      profile.absorbCv = 1460;
      profile.hvdCv = 1500;
      profile.floatCv = cv;
      const bool floatAllowed = (ss::validateProfile(profile) & ss::PROFILE_FLOAT) == 0;
      CHECK_EQ(floatAllowed, cv / 100.0 >= floating.low - 0.001 && cv / 100.0 <= floating.high + 0.001);
    }
  }

  CHECK_EQ(ss::centivoltsOf(13.8), 1380);
  CHECK_EQ(ss::centivoltsOf(14.6), 1460);
  CHECK_EQ(ss::centivoltsOf(13.2), 1320);
  CHECK_EQ(ss::centivoltsOf(13.9), 1390);

  // The words, worked out by hand: V * 32768 / 100, and V * 32768 / 96.667.
  CHECK_EQ(ss::rawFromCentivolts(1310, ss::SCALE_100), 4293);
  CHECK_EQ(ss::rawFromCentivolts(1325, ss::SCALE_100), 4342);
  CHECK_EQ(ss::rawFromCentivolts(1420, ss::SCALE_100), 4653);
  CHECK_EQ(ss::rawFromCentivolts(1350, ss::SCALE_100), 4424);
  CHECK_EQ(ss::rawFromCentivolts(1445, ss::SCALE_100), 4735);
  CHECK_EQ(ss::rawFromCentivolts(1360, ss::SCALE_100), 4456);
  CHECK_EQ(ss::rawFromCentivolts(1310, ss::SCALE_96667), 4441);
  CHECK_EQ(ss::rawFromCentivolts(1325, ss::SCALE_96667), 4491);
  CHECK_EQ(ss::rawFromCentivolts(1420, ss::SCALE_96667), 4813);
  CHECK_EQ(ss::rawFromCentivolts(1350, ss::SCALE_96667), 4576);
  CHECK_EQ(ss::rawFromCentivolts(1445, ss::SCALE_96667), 4898);
  CHECK_EQ(ss::rawFromCentivolts(1360, ss::SCALE_96667), 4610);
  CHECK_EQ(ss::rawFromCentivolts(1310, ss::SCALE_UNKNOWN), 0);
  CHECK_EQ(ss::rawFromCentivolts(0, ss::SCALE_100), 0);
  CHECK_EQ(ss::rawFromCentivolts(0xFFFF, ss::SCALE_100), 0xFFFF);  // 655.35 V has no word: the highest one, not a wrapped one
  // Every voltage that can be asked for reads back as itself, to the hundredth of a volt, with the
  // scale it was written with, and is on the 0.05 V grid that proves that scale.
  for (uint16_t cv = 1000; cv <= 1500; cv = (uint16_t)(cv + 5)) {
    const uint8_t scales[2] = {ss::SCALE_100, ss::SCALE_96667};
    for (int s = 0; s < 2; ++s) {
      const uint16_t raw = ss::rawFromCentivolts(cv, scales[s]);
      const double back = ss::voltsFromRaw(raw, scales[s]);
      CHECK_MSG(near(back, cv / 100.0, 0.0016), "%u cV reads back as %.4f V", (unsigned)cv, back);
      CHECK(ss::gridDistance(back, ss::SETPOINT_GRID_VOLTS) < 0.0016);
    }
  }

  for (uint8_t bit = 0; bit < 16; ++bit) {
    const char *text = ss::profileErrorText((uint16_t)(1u << bit));
    CHECK(plainAscii(text));
    CHECK_EQ(has(text, "no text for"), bit >= ss::PROFILE_ERROR_BITS);
    for (uint8_t other = 0; other < bit && bit < ss::PROFILE_ERROR_BITS; ++other) {
      CHECK(strcmp(text, ss::profileErrorText((uint16_t)(1u << other))) != 0);
    }
  }
  CHECK(has(ss::profileErrorText(ss::PROFILE_LVD), "10.00 to 13.30 V"));
  CHECK(has(ss::profileErrorText(ss::PROFILE_GRID), "0.05 V"));
  CHECK(has(ss::profileErrorText(0), "no text for"));
  CHECK(has(ss::profileErrorText(3), "no text for"));
}

// ============================================================================
// The plan
// ============================================================================
static void testPlan() {
  const ss::Profile profile = ss::lifepo4Profile();
  // The plan's registers are these 17 and no others, each in exactly one step.
  {
    unsigned planned = 0;
    for (uint8_t i = 0; i < ss::ITEM_COUNT; ++i) {
      bool listed = false;
      for (uint8_t p = 0; p < ss::PLAN_ENTRIES; ++p) {
        listed = listed || kPlanAddrs[p] == ss::item(i).addr;
      }
      CHECK_MSG(ss::inPlan(i) == listed, "item %u (%s)", (unsigned)i, ss::item(i).name);
      unsigned steps = 0;
      for (uint8_t s = 0; s < ss::PLAN_STEPS; ++s) {
        steps += ss::planStep(s).first == i ? 1 : 0;
        steps += ss::planStep(s).second == i ? 1 : 0;
      }
      CHECK_EQ(steps, listed ? 1 : 0);
      planned += listed ? 1 : 0;
    }
    CHECK_EQ(planned, ss::PLAN_ENTRIES);
    CHECK(!ss::inPlan(ss::PLAN_SINGLE));
    CHECK(!ss::inPlan(ss::ITEM_COUNT));
    CHECK_EQ(ss::planStep(200).first, ss::planStep(0).first);  // out of range: the first step, not a wild read
    // A pair names two different voltage settings, the lower one first.
    for (uint8_t s = 0; s < ss::PLAN_STEPS; ++s) {
      const ss::PlanStep &step = ss::planStep(s);
      if (step.second != ss::PLAN_SINGLE) {
        CHECK(step.first != step.second);
        CHECK(ss::targetWord(step.first, profile, ss::SCALE_100) < ss::targetWord(step.second, profile, ss::SCALE_100));
        CHECK(ss::targetWord(step.first, profile, ss::SCALE_96667) < ss::targetWord(step.second, profile, ss::SCALE_96667));
      }
    }
  }

  // A factory-default controller: 15 registers to write, in this order, with these words.
  {
    SimSunSaver sim;
    ss::PlanEntry entries[ss::PLAN_ENTRIES];
    memset(entries, 0xEE, sizeof(entries));
    CHECK_EQ(ss::buildPlan(snapshotOf(sim), profile, ss::SCALE_100, entries), 15);
    const uint16_t words[ss::PLAN_ENTRIES] = {0,    0,   4735, 4456, 4735, 4424, 900, 900, 4653,
                                              4424, 900, 900,  0,    4653, 0,    4342, 4293};
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      CHECK_MSG(ss::item(entries[i].item).addr == kPlanAddrs[i], "entry %u is %s", (unsigned)i,
                ss::item(entries[i].item).name);
      CHECK_EQ(entries[i].target, words[i]);
      CHECK_EQ(entries[i].before, reg(sim, kPlanAddrs[i]));
      CHECK_EQ(entries[i].found, entries[i].before);
      const bool unchanged = kPlanAddrs[i] == A_EV_EQ || kPlanAddrs[i] == A_ER_ICOMP;
      CHECK_EQ(entries[i].status, unchanged ? ss::ENTRY_UNCHANGED : ss::ENTRY_PENDING);
    }
    // The same controller with the other encoding gets other words for the same voltages.
    SimSunSaver other(96.667);
    CHECK_EQ(ss::buildPlan(snapshotOf(other), profile, ss::SCALE_96667, entries), 15);
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      CHECK_EQ(entries[i].target, wantedWord(other, kPlanAddrs[i], profile));
    }
    CHECK_EQ(entries[16].target, 4441);  // EV_lvd: 13.10 V
  }

  // A limit on the charge voltage that goes up is written last of the charge settings, after
  // temperature compensation and the charge voltages that go up; one that comes down, or stays,
  // before the charge voltages of both banks. A limit that is off (0) comes down to its value. A
  // charge voltage that stays goes with those that come down. The load current compensation
  // comes before the LVD and LVR.
  {
    const ss::Profile wanted = {1460, 1350, 900, 1500, 1360, 1310, 1325};
    const auto orderIs = [&](const SimSunSaver &sim, const uint16_t (&want)[ss::PLAN_ENTRIES], const char *what) {
      ss::PlanEntry entries[ss::PLAN_ENTRIES];
      ss::buildPlan(snapshotOf(sim), wanted, ss::SCALE_100, entries);
      for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
        CHECK_MSG(ss::item(entries[i].item).addr == want[i], "%s: entry %u is %s", what, (unsigned)i,
                  ss::item(entries[i].item).name);
      }
    };
    // The case of the review: a ceiling holds an absorption voltage of 15.50 V down to 13.80 V,
    // and the run is to lower the HVD from 16.00 V and raise the ceiling, both to 15.00 V.
    SimSunSaver sim;
    sim.regs[A_EV_REG] = sim.setVolts(15.50);
    sim.regs[A_EV_HVD] = sim.setVolts(16.00);
    sim.regs[A_EVB_REF_LIM] = sim.setVolts(13.80);
    // Bank 2's absorption voltage goes up (14.40 V to 14.60 V): after temperature compensation.
    const uint16_t ceilingLate[ss::PLAN_ENTRIES] = {
        A_EV_EQ,     A_EV_EQ2,      A_EV_HVD,      A_EV_HVR,      A_EV_REG,   A_EV_FLOAT,
        A_ET_FLOAT,  A_ET_FLOATLB,  A_EV_FLOAT2,   A_ET_FLOAT2,   A_ET_FLOATLB2, A_EV_TEMPCOMP,
        A_EV_REG2,   A_EVB_REF_LIM, A_ER_ICOMP,    A_EV_LVR,      A_EV_LVD};
    orderIs(sim, ceilingLate, "ceiling up, HVD down");
    // Both go up: the pair as one, its upper register first as ever.
    sim.regs[A_EV_HVD] = sim.setVolts(14.20);
    sim.regs[A_EV_HVR] = sim.setVolts(13.40);
    const uint16_t bothLate[ss::PLAN_ENTRIES] = {
        A_EV_EQ,     A_EV_EQ2,      A_EV_REG,      A_EV_FLOAT,    A_ET_FLOAT, A_ET_FLOATLB,
        A_EV_FLOAT2, A_ET_FLOAT2,   A_ET_FLOATLB2, A_EV_TEMPCOMP, A_EV_REG2,  A_EV_HVD,
        A_EV_HVR,    A_EVB_REF_LIM, A_ER_ICOMP,    A_EV_LVR,      A_EV_LVD};
    orderIs(sim, bothLate, "both up");
    // One count up is up.
    sim.regs[A_EV_HVD] = (uint16_t)(sim.setVolts(15.00) - 1);
    sim.regs[A_EVB_REF_LIM] = (uint16_t)(sim.setVolts(15.00) - 1);
    orderIs(sim, bothLate, "both one count up");
    // Off, or at the value already: in their place.
    const uint16_t inPlace[ss::PLAN_ENTRIES] = {
        A_EV_EQ,     A_EV_EQ2,      A_EV_HVD,      A_EV_HVR,      A_EVB_REF_LIM, A_EV_REG,
        A_EV_FLOAT,  A_ET_FLOAT,    A_ET_FLOATLB,  A_EV_FLOAT2,   A_ET_FLOAT2,   A_ET_FLOATLB2,
        A_EV_TEMPCOMP, A_EV_REG2,   A_ER_ICOMP,    A_EV_LVR,      A_EV_LVD};
    sim.regs[A_EV_HVD] = 0;
    sim.regs[A_EVB_REF_LIM] = 0;
    orderIs(sim, inPlace, "both off");
    sim.regs[A_EV_HVD] = sim.setVolts(15.00);
    sim.regs[A_EVB_REF_LIM] = sim.setVolts(15.00);
    orderIs(sim, inPlace, "both at the value asked for");
    // Each limit decides for itself: the HVD up, the ceiling off.
    sim.regs[A_EV_HVD] = sim.setVolts(14.20);
    sim.regs[A_EVB_REF_LIM] = 0;
    const uint16_t hvdLate[ss::PLAN_ENTRIES] = {
        A_EV_EQ,     A_EV_EQ2,      A_EVB_REF_LIM, A_EV_REG,      A_EV_FLOAT, A_ET_FLOAT,
        A_ET_FLOATLB, A_EV_FLOAT2,  A_ET_FLOAT2,   A_ET_FLOATLB2, A_EV_TEMPCOMP, A_EV_REG2,
        A_EV_HVD,    A_EV_HVR,      A_ER_ICOMP,    A_EV_LVR,      A_EV_LVD};
    orderIs(sim, hvdLate, "HVD up, ceiling off");
    // Bank 2's float holds the value asked for already: in its place, before compensation.
    sim.regs[A_EV_FLOAT2] = sim.setVolts(13.50);
    orderIs(sim, hvdLate, "bank 2's float as asked for");
  }

  // A controller that holds the profile: nothing to write.
  {
    SimSunSaver sim;
    holdProfile(sim, profile);
    ss::PlanEntry entries[ss::PLAN_ENTRIES];
    CHECK_EQ(ss::buildPlan(snapshotOf(sim), profile, ss::SCALE_100, entries), 0);
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      CHECK_EQ(entries[i].status, ss::ENTRY_UNCHANGED);
    }
    // One register off by one count is one register to write.
    sim.regs[A_ET_FLOATLB2] = 901;
    CHECK_EQ(ss::buildPlan(snapshotOf(sim), profile, ss::SCALE_100, entries), 1);
  }

  // The order within a pair. Coming down from high thresholds the lower register goes first,
  // coming up from low ones the upper register does.
  {
    SimSunSaver sim;
    sim.regs[A_EV_LVD] = sim.setVolts(13.50);
    sim.regs[A_EV_LVR] = sim.setVolts(13.80);
    ss::PlanEntry entries[ss::PLAN_ENTRIES];
    ss::buildPlan(snapshotOf(sim), profile, ss::SCALE_100, entries);
    CHECK_EQ(ss::item(entries[15].item).addr, A_EV_LVD);
    CHECK_EQ(ss::item(entries[16].item).addr, A_EV_LVR);
    // The new upper word equal to the old lower one: writing the upper register first would
    // leave the two equal for a moment, so the lower one goes first.
    sim.regs[A_EV_LVD] = sim.setVolts(13.25);
    ss::buildPlan(snapshotOf(sim), profile, ss::SCALE_100, entries);
    CHECK_EQ(ss::item(entries[15].item).addr, A_EV_LVD);
    sim.regs[A_EV_LVD] = (uint16_t)(sim.setVolts(13.25) - 1);
    ss::buildPlan(snapshotOf(sim), profile, ss::SCALE_100, entries);
    CHECK_EQ(ss::item(entries[15].item).addr, A_EV_LVR);
  }
  // Whatever an ordered pair holds, and whatever ordered pair it is to hold: the pair is in
  // order after the first of its two writes as well.
  {
    long checked = 0;
    for (uint16_t low = 1000; low <= 1500; low = (uint16_t)(low + 25)) {
      for (uint16_t high = (uint16_t)(low + 5); high <= 1560; high = (uint16_t)(high + 35)) {
        for (uint16_t lvd = 1000; lvd <= 1330; lvd = (uint16_t)(lvd + 55)) {
          for (uint16_t lvr = (uint16_t)(lvd + 10); lvr <= 1360; lvr = (uint16_t)(lvr + 45)) {
            SimSunSaver sim;
            sim.regs[A_EV_LVD] = sim.setVolts(low / 100.0);
            sim.regs[A_EV_LVR] = sim.setVolts(high / 100.0);
            ss::Profile wanted = profile;
            wanted.lvdCv = lvd;
            wanted.lvrCv = lvr;
            ss::PlanEntry entries[ss::PLAN_ENTRIES];
            ss::buildPlan(snapshotOf(sim), wanted, ss::SCALE_100, entries);
            for (uint8_t i = 15; i <= 16; ++i) {
              if (entries[i].status == ss::ENTRY_PENDING) {
                sim.regs[ss::item(entries[i].item).addr] = entries[i].target;
              }
              CHECK_MSG(reg(sim, A_EV_LVD) < reg(sim, A_EV_LVR), "from %u/%u to %u/%u: out of order after write %u",
                        (unsigned)low, (unsigned)high, (unsigned)lvd, (unsigned)lvr, (unsigned)(i - 14));
            }
            CHECK_EQ(reg(sim, A_EV_LVD), sim.setVolts(lvd / 100.0));
            CHECK_EQ(reg(sim, A_EV_LVR), sim.setVolts(lvr / 100.0));
            ++checked;
          }
        }
      }
    }
    CHECK(checked > 1000);
  }

  // Wherever a run stops, the battery gets nothing worse than the worse of what the controller
  // held and what the run is to leave (harmOf()), at any battery temperature. Every prefix of the
  // plan is judged, from controllers whose HVD and ceiling hold the charge voltages down or not
  // (either of them off, below the charge voltages, between, above), with equalization and
  // temperature compensation off and on, the load current compensation off and on, and with LVDs
  // above and below the ones asked for. A pair in order before stays in order after each write.
  {
    const ss::Profile profiles[3] = {profile,
                                     {1460, 1350, 900, 1500, 1360, 1310, 1325},
                                     {1380, 1320, 600, 1390, 1320, 1000, 1010}};
    const double banks[][2] = {{13.20, 13.80}, {13.50, 14.20}, {13.70, 14.40}, {13.90, 15.50}};  // float, absorption
    const double banks2[][2] = {{13.20, 13.80}, {13.70, 14.40}, {13.90, 15.50}};
    const double limits[][2] = {{0.0, 13.00}, {13.80, 13.00}, {14.45, 13.60}, {15.20, 14.00}, {16.00, 14.00}};  // HVD, HVR
    const double ceilings[] = {0.0, 13.80, 14.45, 15.00};
    const double loads[][2] = {{11.50, 12.60}, {12.00, 13.40}, {13.30, 13.60}, {13.50, 13.80}};  // LVD, LVR
    const uint16_t icomps[] = {0, 1037, 5189};  // off, 0.02 ohm and 0.1 ohm
    const uint16_t pairs[4][2] = {{A_EV_HVR, A_EV_HVD}, {A_EV_FLOAT, A_EV_REG}, {A_EV_FLOAT2, A_EV_REG2}, {A_EV_LVD, A_EV_LVR}};
    std::map<uint16_t, uint16_t> base;
    {
      const SimSunSaver fresh;
      for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
        base[kPlanAddrs[i]] = reg(fresh, kPlanAddrs[i]);
      }
    }
    const auto word = [](double volts) { return ss::rawFromCentivolts(ss::centivoltsOf(volts), ss::SCALE_100); };
    long plans = 0;
    long states = 0;
    long raisedLate = 0;
    long compBetween = 0;
    long harmful = 0;
    long disordered = 0;
    std::string first;
    for (const ss::Profile &wanted : profiles) {
      CHECK_EQ(ss::validateProfile(wanted), 0);
      for (const auto &bank : banks) {
        for (const auto &bank2 : banks2) {
          for (const auto &limit : limits) {
            for (const double ceiling : ceilings) {
              for (const auto &load : loads) {
                for (const uint16_t icomp : icomps) {
                  for (int extras = 0; extras < 4; ++extras) {
                    std::map<uint16_t, uint16_t> regs = base;
                    regs[A_EV_FLOAT] = word(bank[0]);
                    regs[A_EV_REG] = word(bank[1]);
                    regs[A_EV_FLOAT2] = word(bank2[0]);
                    regs[A_EV_REG2] = word(bank2[1]);
                    regs[A_EV_HVD] = word(limit[0]);
                    regs[A_EV_HVR] = word(limit[1]);
                    regs[A_EVB_REF_LIM] = word(ceiling);
                    regs[A_EV_LVD] = word(load[0]);
                    regs[A_EV_LVR] = word(load[1]);
                    regs[A_ER_ICOMP] = icomp;
                    regs[A_EV_EQ] = (extras & 1) != 0 ? word(14.60) : 0;
                    regs[A_EV_EQ2] = (extras & 1) != 0 ? word(14.90) : 0;
                    regs[A_EV_TEMPCOMP] = (extras & 2) != 0 ? 20 : 0;  // the factory's -0.0305 V/C
                    ss::PlanEntry entries[ss::PLAN_ENTRIES];
                    ss::buildPlan(snapshotOf(regs), wanted, ss::SCALE_100, entries);
                    std::map<uint16_t, uint16_t> after = regs;
                    for (const ss::PlanEntry &entry : entries) {
                      after[ss::item(entry.item).addr] = entry.target;
                    }
                    bool inOrder[4];
                    for (int p = 0; p < 4; ++p) {
                      inOrder[p] = wordIn(regs, pairs[p][0]) < wordIn(regs, pairs[p][1]);
                    }
                    const Harm harmBefore = harmOf(regs);
                    const Harm harmAfter = harmOf(after);
                    bool bank2Seen = false;
                    bool limitLate = false;
                    bool downWritten = false;  // a charge voltage that comes down
                    bool compOff = false;      // compensation switched off after it
                    bool upAfter = false;      // and a charge voltage that goes up after that
                    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
                      const uint16_t addr = ss::item(entries[i].item).addr;
                      bank2Seen = bank2Seen || addr == A_EV_REG2;
                      limitLate = limitLate || (bank2Seen && (addr == A_EV_HVD || addr == A_EVB_REF_LIM));
                      if (entries[i].status != ss::ENTRY_PENDING) {
                        continue;
                      }
                      const bool chargeVolts =
                          addr == A_EV_REG || addr == A_EV_FLOAT || addr == A_EV_REG2 || addr == A_EV_FLOAT2;
                      downWritten = downWritten || (chargeVolts && entries[i].target < wordIn(regs, addr));
                      compOff = compOff || (downWritten && addr == A_EV_TEMPCOMP);
                      upAfter = upAfter || (compOff && chargeVolts && entries[i].target > wordIn(regs, addr));
                      regs[addr] = entries[i].target;
                      ++states;
                      const std::string why = harmBeyond(harmOf(regs), harmBefore, harmAfter);
                      bool disorder = false;
                      for (int p = 0; p < 4; ++p) {
                        disorder = disorder || (inOrder[p] && !(wordIn(regs, pairs[p][0]) < wordIn(regs, pairs[p][1])));
                      }
                      if ((!why.empty() || disorder) && harmful + disordered == 0) {
                        char text[400];
                        snprintf(text, sizeof(text),
                                 "absorption %.2f/%.2f float %.2f/%.2f HVD %.2f HVR %.2f ceiling %.2f LVD %.2f LVR %.2f "
                                 "icomp %u extras %d, asked %u/%u/%u: after write %u (%s): %s",
                                 bank[1], bank2[1], bank[0], bank2[0], limit[0], limit[1], ceiling, load[0], load[1],
                                 (unsigned)icomp, extras, (unsigned)wanted.absorbCv, (unsigned)wanted.hvdCv,
                                 (unsigned)wanted.lvdCv, (unsigned)i, ss::item(entries[i].item).name,
                                 disorder ? "a pair out of order" : why.c_str());
                        first = text;
                      }
                      harmful += why.empty() ? 0 : 1;
                      disordered += disorder ? 1 : 0;
                    }
                    raisedLate += limitLate ? 1 : 0;
                    compBetween += upAfter ? 1 : 0;
                    CHECK(regs == after);
                    ++plans;
                  }
                }
              }
            }
          }
        }
      }
    }
    CHECK_MSG(harmful == 0 && disordered == 0, "%ld of %ld states worse for the battery, %ld out of order; the first: %s",
              harmful, states, disordered, first.c_str());
    CHECK_EQ(plans, 3L * 4 * 3 * 5 * 4 * 4 * 3 * 4);
    CHECK(raisedLate > 1000);  // plans in which a limit goes up, after the charge voltages
    CHECK(compBetween > 1000);  // and in which compensation goes off between a voltage that comes
                                // down and one that goes up
    CHECK(states > 200000);
  }
}

// ============================================================================
// A run in which nothing goes wrong
// ============================================================================
static void testQuietRun() {
  const ss::Profile profile = ss::lifepo4Profile();
  {
    Station station;
    const SimSunSaver fresh;
    const uint16_t batteryRaw = reg(station.sim, 0x0008);
    const ss::ProgramResult &result = station.run();

    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(ss::outcomeIsGood(result.outcome));
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.scale, ss::SCALE_100);
    CHECK_EQ(result.liveScale, ss::SCALE_100);
    CHECK_EQ(result.planned, ss::PLAN_ENTRIES);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNCHANGED), 2);
    CHECK(result.wroteAny);
    CHECK_EQ(result.refusals, 0);
    CHECK_EQ(result.profileErrors, 0);
    // The factory-default controller has switch 1 OFF, and that is all there is to say about it.
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF);
    CHECK_EQ(result.seen, ss::SEEN_BATTERY | ss::SEEN_LOAD_CURRENT | ss::SEEN_DIP | ss::SEEN_FAULTS);
    CHECK_EQ(result.batteryRaw, batteryRaw);
    CHECK_EQ(result.loadCurrentRaw, SimSunSaver::amps(0.14));
    CHECK_EQ(result.dip, 0x000A);
    CHECK_EQ(result.arrayFault, 0);
    CHECK_EQ(result.loadFault, 0);
    CHECK_EQ(result.loadStateBefore, 1);
    CHECK_EQ(result.loadStateEdit, 1);
    CHECK_EQ(result.loadStateAfter, 1);
    CHECK_EQ(result.probes, 1);  // the controller missed one request while it restarted
    CHECK_EQ(result.profile.lvdCv, 1310);
    CHECK(near(ss::batteryVolts(result), 13.68, 0.005));
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      CHECK_EQ(ss::item(result.entries[i].item).addr, kPlanAddrs[i]);
      CHECK_EQ(result.entries[i].before, reg(fresh, kPlanAddrs[i]));
      CHECK_EQ(result.entries[i].target, wantedWord(fresh, kPlanAddrs[i], profile));
      CHECK_EQ(result.entries[i].found, result.entries[i].target);
    }

    // What went over the line, request by request.
    checkSequence(station.bus, quietRun());
    CHECK_EQ(station.bus.log.size(), 108);
    CHECK_EQ(station.bus.count('w'), 15);
    CHECK_EQ(station.bus.count('c'), 2);
    for (size_t i = 0; i < station.bus.log.size(); ++i) {
      // The first request after each restart command finds the controller restarting.
      const bool restarting = i > 0 && station.bus.log[i - 1].kind == 'c';
      CHECK_EQ(station.bus.log[i].status, restarting ? ss::SSIO_NO_REPLY : ss::SSIO_OK);
      if (station.bus.log[i].kind == 'w') {
        CHECK_EQ(station.bus.log[i].value, wantedWord(fresh, station.bus.log[i].addr, profile));
      }
    }
    checkPauses(station);
    CHECK_EQ(station.bus.disorder, 0);
    // The run waited twice, and in this order.
    CHECK_EQ(station.commits.size(), 2);
    CHECK(station.commits.size() == 2 && station.commits[0] == ss::COMMIT_RESTART && station.commits[1] == ss::COMMIT_WRITE);

    // What the controller holds now.
    CHECK(holdsProfile(station.sim, profile));
    CHECK(onlyPlanChanged(station.sim, fresh));
    CHECK(!editPending(station.sim));
    CHECK_EQ(station.sim.resets, 2);
    CHECK_EQ(reg(station.sim, A_V_LVD), station.sim.volts(13.10));  // the new LVD is in effect
    CHECK(!station.programmer.controllerUnknown());
    CHECK(station.programmer.ended());
    CHECK(!station.programmer.resume());

    // The charger check now finds one thing wrong: switch 1, which only a person can set.
    const ss::Expectation want = {ss::CHEMISTRY_LIFEPO4, 12, ss::SCALE_UNKNOWN};
    ss::Evaluation evaluation;
    ss::evaluate(snapshotOf(station.sim), want, &evaluation);
    CHECK_EQ(evaluation.settingsScale.scale, ss::SCALE_100);  // the encoding can still be proven from what was written
    CHECK_EQ(evaluation.findings, ss::FINDING_PRESET_IN_USE);
    CHECK_EQ(evaluation.verdict, ss::VERDICT_MISMATCH);
    station.sim.regs[0x0025] = 0x000B;
    ss::evaluate(snapshotOf(station.sim), want, &evaluation);
    CHECK_EQ(evaluation.findings, 0);
    CHECK_EQ(evaluation.verdict, ss::VERDICT_OK);

    // The same request once more: nothing to do, nothing sent but the reads.
    const size_t had = station.bus.log.size();
    station.commits.clear();
    const ss::ProgramResult &again = station.run();
    CHECK_EQ(again.outcome, ss::OUTCOME_UNCHANGED);
    CHECK(ss::outcomeIsGood(again.outcome));
    CHECK_EQ(again.restart, ss::RESTART_NOT_NEEDED);
    CHECK_EQ(again.planned, ss::PLAN_ENTRIES);
    CHECK_EQ(ss::countEntries(again, ss::ENTRY_UNCHANGED), ss::PLAN_ENTRIES);
    CHECK(!again.wroteAny);
    CHECK_EQ(again.notes, 0);
    CHECK_EQ(station.bus.log.size() - had, ss::ITEM_COUNT);
    CHECK_EQ(station.bus.count('w'), 15);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK(station.commits.empty());
    CHECK_EQ(station.sim.resets, 2);
  }

  // However many requests a step may make, the run is the same.
  {
    const uint8_t budgets[] = {1, 2, 3, 7, 255};
    for (size_t b = 0; b < sizeof(budgets); ++b) {
      Station station;
      station.budget = budgets[b];
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
      checkSequence(station.bus, quietRun());
      checkPauses(station);
      CHECK(holdsProfile(station.sim, ss::lifepo4Profile()));
    }
  }

  // With the other function code for the reads, as a client whose poll settled on it.
  {
    Station station;
    station.bus.function = MB_FC_READ_HOLDING;
    CHECK_EQ(station.run().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(station.sim, profile));
  }

  // A controller that encodes with 96.667 gets other words, and the same voltages.
  {
    Station station(96.667);
    const SimSunSaver fresh(96.667);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.scale, ss::SCALE_96667);
    CHECK(holdsProfile(station.sim, profile));
    CHECK_EQ(reg(station.sim, A_EV_LVD), 4441);
    CHECK_EQ(reg(station.sim, A_EV_REG), 4813);
    CHECK(onlyPlanChanged(station.sim, fresh));
    CHECK_EQ(ss::judgeSettingsScale(snapshotOf(station.sim)).scale, ss::SCALE_96667);
    CHECK_EQ(station.run().outcome, ss::OUTCOME_UNCHANGED);
  }
  // Settings with 96.667 and readings with 100, and the other way round: each is judged by itself.
  {
    Station station(100.0, 96.667);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.scale, ss::SCALE_96667);
    CHECK_EQ(result.liveScale, ss::SCALE_100);
    CHECK_EQ(reg(station.sim, A_EV_LVR), 4491);
  }
  {
    Station station(96.667, 100.0);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.scale, ss::SCALE_100);
    CHECK_EQ(result.liveScale, ss::SCALE_96667);
    CHECK_EQ(reg(station.sim, A_EV_LVR), 4342);
  }

  // Another profile within the limits, on a controller with all its switches set for it.
  {
    Station station;
    station.sim.regs[0x0025] = 0x000B;
    const ss::Profile other = {1440, 1360, 1800, 1470, 1380, 1200, 1280};
    CHECK_EQ(ss::validateProfile(other), 0);
    const ss::ProgramResult &result = station.run(other);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes, 0);
    CHECK(holdsProfile(station.sim, other));
    CHECK_EQ(reg(station.sim, A_ET_FLOAT), 1800);
    CHECK_EQ(reg(station.sim, A_ET_FLOATLB2), 1800);
    CHECK_EQ(station.bus.disorder, 0);
    // And from there to the recommended one: thresholds that come down as well as go up.
    const ss::ProgramResult &back = station.run();
    CHECK_EQ(back.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(station.sim, profile));
    CHECK_EQ(station.bus.disorder, 0);
    CHECK_EQ(ss::countEntries(back, ss::ENTRY_UNCHANGED), 4);  // the two equalize voltages, the two compensations
  }

  // The notes about the switches.
  {
    Station station;
    station.sim.regs[0x0025] = 0x000C;  // switches 3 and 4
    station.sim.regs[A_V_LVD] = station.sim.volts(11.50);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF | ss::NOTE_SW2_OFF | ss::NOTE_SW3_ON);
    CHECK_EQ(result.dip, 0x000C);
  }
}

// ============================================================================
// A controller that was left waiting for a restart
// ============================================================================
static void checkNothingSent(const Station &station, const SimSunSaver &fresh);

static void testPendingBefore() {
  const ss::Profile profile = ss::lifepo4Profile();
  // It holds the settings already, and still waits for the restart that puts them to work.
  {
    Station station;
    holdProfile(station.sim, profile);
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    chargeForPending(station.sim);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF | ss::NOTE_WAS_PENDING);
    CHECK_EQ(result.scale, ss::SCALE_100);
    CHECK_EQ(result.liveScale, ss::SCALE_UNKNOWN);  // the lower battery reading counted
    CHECK(!result.wroteAny);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNCHANGED), ss::PLAN_ENTRIES);
    CHECK_EQ(result.arrayFault, EDIT_ARRAY);
    CHECK_EQ(result.loadFault, EDIT_LOAD);
    CHECK_EQ(result.loadStateEdit, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(result.loadStateAfter, 1);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.sim.resets, 1);
    CHECK(!editPending(station.sim));
    // It waited once, before the restart command, and never to write.
    CHECK_EQ(station.commits.size(), 1);
    CHECK(station.commits.size() == 1 && station.commits[0] == ss::COMMIT_RESTART);
    // 49 reads, the command, a request the restarting controller misses, the two fault words,
    // the 17 registers again, the load state.
    CHECK_EQ(station.bus.log.size(), ss::ITEM_COUNT + 1 + 1 + 2 + ss::PLAN_ENTRIES + 1);
    CHECK(!station.programmer.controllerUnknown());
  }
  // Only one of the two fault words says so: that is enough.
  for (int which = 0; which < 2; ++which) {
    Station station;
    holdProfile(station.sim, profile);
    station.sim.regs[which == 0 ? A_ARRAY_FAULT : A_LOAD_FAULT] = which == 0 ? EDIT_ARRAY : EDIT_LOAD;
    chargeForPending(station.sim);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes & ss::NOTE_WAS_PENDING, ss::NOTE_WAS_PENDING);
    CHECK_EQ(station.sim.resets, 1);
  }
  // It waits, and holds other settings: restarted, written, restarted.
  {
    Station station;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    chargeForPending(station.sim);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF | ss::NOTE_WAS_PENDING);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(holdsProfile(station.sim, profile));
    checkSequence(station.bus, quietRun());
  }
  // It waits, and the restart command is acknowledged without doing anything: nothing is written.
  {
    Station station;
    SimSunSaver fresh;
    chargeForPending(fresh);
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    chargeForPending(station.sim);
    station.sim.resetWorks = false;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK(!result.wroteAny);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.count('c'), ss::RESTART_ATTEMPTS);
    CHECK(onlyPlanChanged(station.sim, fresh));
    CHECK(beforeOrTarget(station.sim, fresh, profile) && !holdsProfile(station.sim, profile));
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }
  // It waits, and the battery is above the new LVR with one scale only. The stored LVD may not
  // be the one in effect, so it proves no scale: the lower reading counts, and nothing is sent,
  // not even the restart the controller waits for.
  {
    Station station;
    holdProfile(station.sim, profile);
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    SimSunSaver same;
    holdProfile(same, profile);
    same.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_BATTERY_LOW);
    CHECK_EQ(result.liveScale, ss::SCALE_UNKNOWN);
    CHECK_EQ(result.notes & ss::NOTE_WAS_PENDING, ss::NOTE_WAS_PENDING);
    checkNothingSent(station, same);
    CHECK(editPending(station.sim));
    const std::string text = textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_BATTERY_LOW, result, t); });
    CHECK_HAS(text, "(battery 13.23 V at the lower of its two possible readings, new LVR 13.25 V)");
    // Without the edit the same battery reads 13.68 V, and the run goes ahead.
    Station settled;
    holdProfile(settled.sim, profile);
    const ss::ProgramResult &done = settled.run();
    CHECK_EQ(done.outcome, ss::OUTCOME_UNCHANGED);
    CHECK_EQ(done.liveScale, ss::SCALE_100);
  }
}

// ============================================================================
// Runs that are refused: nothing is sent but reads
// ============================================================================

// A refused run has sent no write and no restart command, and has not waited for a go.
static void checkNothingSent(const Station &station, const SimSunSaver &fresh) {
  CHECK_EQ(station.bus.count('w'), 0);
  CHECK_EQ(station.bus.count('c'), 0);
  CHECK(station.commits.empty());
  CHECK_EQ(station.sim.resets, 0);
  CHECK(!station.programmer.result().wroteAny);
  CHECK(!station.programmer.controllerUnknown());
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    uint16_t now = 0;
    uint16_t was = 0;
    if (wordAt(station.sim, kPlanAddrs[i], &now) && wordAt(fresh, kPlanAddrs[i], &was)) {
      CHECK_EQ(now, was);
    }
  }
}

static void testRefusals() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;

  // Current flows from the LOAD terminals, and nobody said that this is all right.
  {
    Station station;
    const ss::ProgramResult &result = station.run(profile, false);
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK(!ss::outcomeIsGood(result.outcome));
    CHECK_EQ(result.refusals, ss::REFUSE_LOAD_CURRENT);
    CHECK_EQ(result.planned, 0);
    CHECK_EQ(result.restart, ss::RESTART_NOT_NEEDED);
    CHECK_EQ(station.bus.log.size(), ss::ITEM_COUNT);
    checkNothingSent(station, fresh);
    CHECK_HAS(textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_LOAD_CURRENT, result, t); }), "(0.14 A)");
  }
  // The limit is 0.05 A: 20 counts are below it, 21 above. A reading below zero is noise.
  {
    const struct {
      uint16_t raw;
      bool refused;
    } cases[] = {{0, false}, {17, false}, {20, false}, {21, true}, {25, true}, {0x7FFF, true}, {65528, false}, {0x8000, false}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      Station station;
      station.sim.regs[0x000C] = cases[i].raw;
      const ss::ProgramResult &result = station.run(profile, false);
      CHECK_MSG((result.refusals == ss::REFUSE_LOAD_CURRENT) == cases[i].refused, "load current word %u", (unsigned)cases[i].raw);
      CHECK_EQ(result.outcome, cases[i].refused ? ss::OUTCOME_REFUSED : ss::OUTCOME_PROGRAMMED);
      CHECK_EQ(result.loadCurrentRaw, cases[i].raw);
    }
  }

  // The battery is below the new LVR.
  {
    Station station;
    station.sim.regs[0x0008] = station.sim.volts(13.24);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_BATTERY_LOW);
    checkNothingSent(station, fresh);
    const std::string text = textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_BATTERY_LOW, result, t); });
    CHECK_HAS(text, "(battery 13.24 V, new LVR 13.25 V)");
  }
  {
    // At the LVR itself it is not below it.
    Station station;
    station.sim.regs[0x0008] = station.sim.volts(13.25);
    CHECK_EQ(station.run().outcome, ss::OUTCOME_PROGRAMMED);
    // And a lower LVR in the request lets a lower battery through.
    Station lower;
    lower.sim.regs[0x0008] = lower.sim.volts(13.24);
    ss::Profile wanted = profile;
    wanted.lvrCv = 1320;
    CHECK_EQ(lower.run(wanted).outcome, ss::OUTCOME_PROGRAMMED);
  }
  {
    // How the controller encodes what it measures is not known here (it reports no LVD in
    // effect), so the reading could be 3.3 % lower than it looks: the lower one counts.
    Station station;
    station.sim.regs[A_V_LVD] = 0;
    station.sim.regs[0x0008] = station.sim.volts(13.70);  // 13.24 V if this controller measures with 96.667
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_BATTERY_LOW);
    CHECK_EQ(result.liveScale, ss::SCALE_UNKNOWN);
    CHECK_EQ(result.scale, ss::SCALE_100);
    checkNothingSent(station, fresh);
    const std::string text = textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_BATTERY_LOW, result, t); });
    CHECK_HAS(text, "(battery 13.24 V at the lower of its two possible readings, new LVR 13.25 V)");
    Station enough;
    enough.sim.regs[A_V_LVD] = 0;
    enough.sim.regs[0x0008] = enough.sim.volts(13.71);  // 13.25 V at the least
    CHECK_EQ(enough.run().outcome, ss::OUTCOME_PROGRAMMED);
  }

  // Not a 12 V system, or no battery voltage that makes sense.
  {
    const double volts[] = {27.2, 17.5, 5.0, 0.0};
    for (size_t i = 0; i < sizeof(volts) / sizeof(volts[0]); ++i) {
      Station station;
      station.sim.regs[0x0008] = station.sim.volts(volts[i]);
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
      CHECK_MSG((result.refusals & ss::REFUSE_NOT_12V) != 0, "battery at %.1f V", volts[i]);
      CHECK_EQ(result.refusals & ss::REFUSE_BATTERY_LOW, 0);  // one reason for one thing
      checkNothingSent(station, fresh);
    }
    // A battery voltage that fits a 12 V system with one scale and a 24 V system with the other:
    // raw 5627 is 16.60 V with x96.667 and 17.17 V with x100. It does not show a 12 V system.
    Station between;
    between.sim.regs[0x0008] = 5627;
    const ss::ProgramResult &result = between.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK((result.refusals & ss::REFUSE_NOT_12V) != 0);
    checkNothingSent(between, fresh);
    const std::string text = textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_NOT_12V, result, t); });
    CHECK_HAS(text, "does not show a 12 V system");
  }

  // The controller reports a fault. The pending edit alone is none (see testPendingBefore).
  {
    const struct {
      uint16_t addr;
      uint16_t word;
    } cases[] = {{A_ARRAY_FAULT, 0x0001}, {A_ARRAY_FAULT, 0x0400}, {A_LOAD_FAULT, 0x0002},
                 {A_LOAD_FAULT, 0x0080},  {A_ARRAY_FAULT, (uint16_t)(EDIT_ARRAY | 0x0010)}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      Station station;
      SimSunSaver same;
      station.sim.regs[cases[i].addr] = cases[i].word;
      same.regs[cases[i].addr] = cases[i].word;
      chargeForPending(station.sim);  // the case with the edit leaves the live scale unproven
      chargeForPending(same);
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
      CHECK_EQ(result.refusals, ss::REFUSE_FAULT);
      checkNothingSent(station, same);
    }
    Station station;
    station.sim.regs[A_ARRAY_FAULT] = 0x0001;
    station.sim.regs[A_LOAD_FAULT] = 0x0082;
    const ss::ProgramResult &result = station.run();
    const std::string text = textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_FAULT, result, t); });
    CHECK_HAS(text, "(array faults 0x0001, load faults 0x0082)");
  }

  // The encoding of the stored voltages cannot be proven: no voltage is written, and nothing else either.
  {
    Station station(100.0, 98.3);  // setpoints that are round with neither scale
    const SimSunSaver same(100.0, 98.3);
    station.sim.regs[0x0008] = station.sim.volts(14.30);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_SCALE_UNPROVEN);
    CHECK_EQ(result.scale, ss::SCALE_UNKNOWN);
    checkNothingSent(station, same);
    // With it goes the proof of how the battery voltage is encoded (the stored LVD is the
    // yardstick), so a battery that is not clearly above the new LVR is named as well.
    Station lower(100.0, 98.3);
    CHECK_EQ(lower.run().refusals, ss::REFUSE_SCALE_UNPROVEN | ss::REFUSE_BATTERY_LOW);
  }

  // A register the run needs gives no value: the controller refuses it.
  {
    const uint16_t needed[] = {A_ER_ICOMP, A_EV_LVD, A_EV_EQ2, 0x0025, 0x000C, A_ARRAY_FAULT, A_LOAD_FAULT};
    for (size_t i = 0; i < sizeof(needed) / sizeof(needed[0]); ++i) {
      Station station;
      station.sim.regs[0x0008] = station.sim.volts(14.30);  // high enough with either scale
      station.sim.regs.erase(needed[i]);
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
      CHECK_MSG(result.refusals == ss::REFUSE_NOT_READ, "without 0x%04X the refusals are 0x%lX", needed[i],
                (unsigned long)result.refusals);
      checkNothingSent(station, fresh);
    }
    // One that stays silent is no refusal. The run ends at the first read that gets no reply,
    // and asks no register a second time: a reply that came late would be taken for the second
    // request's, and that request's for the next register's (testLateReplies()).
    Station silent;
    silent.bus.before = [&](size_t, char, uint16_t addr) {
      if (addr == A_EV_LVR) {
        silent.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = silent.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.refusals, 0);
    CHECK_EQ(result.planned, 0);
    CHECK_EQ(silent.bus.count('r', A_EV_LVR), 1);
    CHECK_EQ(silent.bus.log.back().addr, A_EV_LVR);
    CHECK_EQ(silent.bus.log.back().status, ss::SSIO_NO_REPLY);
    checkNothingSent(silent, fresh);
    checkPauses(silent);
  }
  {
    // Without the battery voltage there is neither a system voltage nor a level to compare.
    Station station;
    station.sim.regs.erase(0x0008);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.refusals, ss::REFUSE_NOT_READ);
    CHECK_EQ(result.seen & ss::SEEN_BATTERY, 0);
  }
  {
    // A register the run does not rely on may be missing, as on a controller with older firmware.
    Station station;
    station.sim.regs.erase(0xE030);  // an LED threshold
    station.sim.regs.erase(0x000E);  // the battery temperature
    station.sim.regs.erase(A_LOAD_STATE);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.loadStateBefore, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(result.loadStateEdit, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(result.loadStateAfter, ss::LOAD_STATE_NOT_READ);
  }

  // Values outside the limits.
  {
    Station station;
    ss::Profile wanted = profile;
    wanted.lvdCv = 900;
    wanted.absorbCv = 1480;
    const ss::ProgramResult &result = station.run(wanted);
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_PROFILE);
    CHECK_EQ(result.profileErrors, ss::PROFILE_LVD | ss::PROFILE_ABSORB | ss::PROFILE_HVD);
    CHECK_EQ(result.profile.lvdCv, 900);
    checkNothingSent(station, fresh);
  }

  // Several reasons at once are all named.
  {
    Station station;
    station.sim.regs[0x0008] = station.sim.volts(12.90);
    station.sim.regs[A_LOAD_FAULT] = 0x0001;
    ss::Profile wanted = profile;
    wanted.absorbSeconds = 5;
    const ss::ProgramResult &result = station.run(wanted, false);
    CHECK_EQ(result.refusals,
             ss::REFUSE_PROFILE | ss::REFUSE_BATTERY_LOW | ss::REFUSE_LOAD_CURRENT | ss::REFUSE_FAULT);
    CHECK_EQ(result.profileErrors, ss::PROFILE_TIME);
  }

  // The controller does not answer at all, or stops answering part way through the reading.
  {
    Station station;
    station.sim.powered = false;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK(!ss::outcomeIsGood(result.outcome));
    CHECK_EQ(result.refusals, 0);
    CHECK_EQ(result.planned, 0);
    CHECK_EQ(result.seen, 0);
    CHECK_EQ(station.bus.log.size(), 1);  // the first read without a reply ends the run
    checkPauses(station);
    station.sim.powered = true;
    checkNothingSent(station, fresh);
  }
  {
    Station station;
    station.bus.before = [&](size_t index, char, uint16_t) { station.sim.powered = index < 30; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(station.bus.log.size(), 31);
    station.sim.powered = true;
    checkNothingSent(station, fresh);
  }

  // The caller cannot record the run: it ends there. Before the restart command nothing was sent.
  {
    Station station;
    station.refuseAt = ss::COMMIT_RESTART;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_JOURNAL);
    CHECK_EQ(result.restart, ss::RESTART_NOT_NEEDED);
    CHECK_EQ(result.planned, ss::PLAN_ENTRIES);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), 15);
    CHECK_EQ(station.bus.count('c'), 0);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.commits.size(), 1);
    CHECK(!station.programmer.controllerUnknown());
  }
  // Before the first write the controller has restarted once, and holds what it held.
  {
    Station station;
    station.refuseAt = ss::COMMIT_WRITE;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_JOURNAL);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(!result.wroteAny);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.sim.resets, 1);
    CHECK_EQ(station.commits.size(), 2);
    CHECK(onlyPlanChanged(station.sim, fresh) && !holdsProfile(station.sim, profile));
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
  }
}

// ============================================================================
// The restart before the writes
// ============================================================================
static void testFirstRestart() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;

  // A controller that refuses the command is not written to.
  {
    Station station;
    station.sim.coils.erase(A_COIL_RESTART);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_REFUSED);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);  // it answered the command
    CHECK(!result.wroteAny);
    CHECK_EQ(result.planned, ss::PLAN_ENTRIES);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), 15);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.bus.log.size(), ss::ITEM_COUNT + 1);  // nothing is asked after the refusal
    CHECK_EQ(station.bus.log.back().status, ss::SSIO_REFUSED);
    CHECK_EQ(station.commits.size(), 1);
    CHECK(onlyPlanChanged(station.sim, fresh) && beforeOrTarget(station.sim, fresh, profile));
    CHECK(!holdsProfile(station.sim, profile));
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
  }
  // The first command gets no reply, and the controller refuses the second: a refusal, and the
  // result notes no command without a reply, as that is about the last command only.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 0) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      } else if (kind == 'c') {
        station.sim.coils.erase(A_COIL_RESTART);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_REFUSED);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.log[ss::ITEM_COUNT].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log.back().status, ss::SSIO_REFUSED);
    CHECK_EQ(station.sim.resets, 0);
    checkPauses(station);
  }

  // It restarts without acknowledging the command, and is still away when the run asks again:
  // that is no refusal, and the request it leaves unanswered shows the restart. Neither command
  // is sent a second time.
  {
    Station station;
    station.sim.resetAcknowledged = false;
    station.sim.resetDownMs = 9000;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.sim.resets, 2);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.bus.log[ss::ITEM_COUNT].kind, 'c');
    CHECK_EQ(station.bus.log[ss::ITEM_COUNT].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[ss::ITEM_COUNT + 1].addr, A_ARRAY_FAULT);
    CHECK_EQ(station.bus.log[ss::ITEM_COUNT + 1].status, ss::SSIO_NO_REPLY);
    checkPauses(station);
  }
  // A restart command that gets no reply shows nothing by itself: one that never reached the
  // controller looks the same, and so does a controller that does not take the command and says
  // nothing. Only what follows can show a restart. A controller that answers every request after
  // such a command is asked as long as one that acknowledged it, and is then sent the command
  // once more, as it may have been lost. When the second shows nothing either, nothing is
  // written. Three such controllers: one that restarts without acknowledging and is back before
  // the run asks again, one that never answers the command and never restarts, and one that the
  // first command does not reach and that acknowledges the second without restarting.
  for (int kind = 0; kind < 3; ++kind) {
    Station station;
    if (kind == 0) {
      station.sim.resetAcknowledged = false;
      station.sim.resetDownMs = 0;
    } else {
      station.sim.resetWorks = false;
      station.bus.before = [&station, kind](size_t, char request, uint16_t) {
        if (request == 'c' && (kind == 1 || station.bus.count('c') == 0)) {
          station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
        }
      };
    }
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_UNPROVEN);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK_EQ(result.probes, 0);
    // The result says that the last command got no reply, where it got none.
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, kind == 2 ? 0 : ss::NOTE_RESTART_UNANSWERED);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.count('c'), ss::RESTART_ATTEMPTS);
    CHECK_EQ(station.sim.resets, kind == 0 ? 2u : 0u);
    CHECK(onlyPlanChanged(station.sim, fresh));
    CHECK(!holdsProfile(station.sim, profile));
    CHECK(!editPending(station.sim));
    // After each command QUIET_PROBES requests for the array fault word, PROBE_GAP_MS apart and
    // all answered, and then the load fault word.
    const size_t round = 1 + ss::QUIET_PROBES + 1;
    const size_t whole = ss::ITEM_COUNT + ss::RESTART_ATTEMPTS * round;
    CHECK_EQ(station.bus.log.size(), whole);
    for (size_t n = 0; n < ss::RESTART_ATTEMPTS && station.bus.log.size() == whole; ++n) {
      const size_t command = ss::ITEM_COUNT + n * round;
      CHECK_EQ(station.bus.log[command].kind, 'c');
      CHECK_EQ(station.bus.log[command].status, kind == 2 && n == 1 ? ss::SSIO_OK : ss::SSIO_NO_REPLY);
      for (size_t i = command + 1; i < command + round; ++i) {
        const bool probe = i + 1 < command + round;
        CHECK_EQ(station.bus.log[i].kind, 'r');
        CHECK_EQ(station.bus.log[i].status, ss::SSIO_OK);
        CHECK_EQ(station.bus.log[i].addr, probe ? A_ARRAY_FAULT : A_LOAD_FAULT);
        if (probe && i > command + 1) {
          CHECK(station.bus.log[i].at - station.bus.log[i - 1].end >= ss::PROBE_GAP_MS);
        }
      }
    }
    CHECK_EQ(station.commits.size(), 1);
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
    checkPauses(station);
  }
  // The first command does not reach the controller, and it takes the second: the request it
  // misses while it restarts shows the restart, and the run goes on.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 0) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, 2);
    const size_t second = station.bus.nth('c', 1);
    CHECK_EQ(second, (size_t)ss::ITEM_COUNT + 1 + ss::QUIET_PROBES + 1);
    CHECK_EQ(station.bus.log[second].status, ss::SSIO_OK);
    CHECK_EQ(station.bus.log[second + 1].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.commits.size(), 2);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    checkPauses(station);
  }
  // A pending edit that has cleared shows the restart whatever became of the command's reply:
  // this controller restarts without acknowledging, and without missing a request.
  {
    Station station;
    station.sim.resetAcknowledged = false;
    station.sim.resetDownMs = 0;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    chargeForPending(station.sim);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.sim.resets, 2);
    for (size_t i = 0; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].status == ss::SSIO_NO_REPLY, station.bus.log[i].kind == 'c');
    }
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);  // the restart showed
    checkPauses(station);
  }

  // It takes longer to come back than the run waits at first: asked until it answers.
  {
    Station station;
    station.sim.resetDownMs = 9000;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(result.probes >= 4 && result.probes <= 5);  // those of the last restart: 9 s, about 2 s apart
    CHECK_EQ(station.sim.resets, 2);
    checkPauses(station);
    // The requests it missed were for the array fault word, one per step.
    const size_t command = station.bus.nth('c', 0);
    size_t missed = 0;
    for (size_t i = command + 1; station.bus.log[i].status == ss::SSIO_NO_REPLY; ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'r');
      CHECK_EQ(station.bus.log[i].addr, A_ARRAY_FAULT);
      ++missed;
    }
    CHECK(missed >= 4 && missed <= 5);
  }
  // After each probe the restarting controller missed, the run asks for a pause of its own, so
  // that a client whose rest after a miss is shorter than PROBE_GAP_MS still leaves it that long.
  {
    Station station;
    station.sim.resetDownMs = 9000;
    station.programmer.start(ss::lifepo4Profile(), true);
    unsigned missedProbes = 0;
    for (unsigned guard = 0; guard < 4000 && station.programmer.active(); ++guard) {
      const size_t had = station.bus.log.size();
      station.programmer.step(station.bus, station.budget);
      if (station.programmer.awaiting() != ss::COMMIT_NONE) {
        station.programmer.go();
        continue;
      }
      if (station.bus.log.size() > had && station.bus.count('c') > 0 && station.bus.log.back().kind == 'r' &&
          station.bus.log.back().addr == A_ARRAY_FAULT && station.bus.log.back().status == ss::SSIO_NO_REPLY) {
        ++missedProbes;
        CHECK_EQ(station.programmer.pauseMs(), ss::PROBE_GAP_MS);
      }
      const uint32_t rest = station.programmer.missed() ? station.master.responseTimeoutMs : station.gapMs;
      station.sim.advance(station.programmer.pauseMs() > rest ? station.programmer.pauseMs() : rest);
    }
    CHECK(!station.programmer.active());
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(missedProbes >= 4);  // two restarts, each with at least two
  }

  // It never comes back from the command. Nothing is written, and the run owes it nothing. (A
  // short timeout, so that BACK_PROBES ends the wait and not the time limit: see testTimeLimit().)
  {
    Station station;
    station.master.responseTimeoutMs = 300;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.resetDownMs = 3600UL * 1000UL;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK_EQ(result.refusals, 0);
    CHECK_EQ(result.probes, ss::BACK_PROBES);
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, 0);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);  // it acknowledged the command
    CHECK(!result.wroteAny);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.bus.log.size(), ss::ITEM_COUNT + 1 + ss::BACK_PROBES);
    CHECK_EQ(station.commits.size(), 1);
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
    checkPauses(station);
  }
  // The line goes dead before the command reaches the controller: the same, and the result says
  // that the command itself got no reply, so it may never have arrived.
  {
    Station station;
    station.master.responseTimeoutMs = 300;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.powered = false;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK_EQ(result.probes, ss::BACK_PROBES);
    CHECK(!result.wroteAny);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.sim.resets, 0);
    CHECK_EQ(station.bus.log.size(), ss::ITEM_COUNT + 1 + ss::BACK_PROBES);
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }

  // It comes back, and its fault words cannot be read: the run does not know that it is ready.
  {
    const uint16_t gone[] = {A_ARRAY_FAULT, A_LOAD_FAULT};
    for (int which = 0; which < 2; ++which) {
      Station station;
      station.bus.before = [&](size_t, char kind, uint16_t) {
        if (kind == 'r' && station.bus.count('c') == 1) {
          station.sim.regs.erase(gone[which]);
        }
      };
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
      CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
      CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);  // it acknowledged the command
      CHECK(!result.wroteAny);
      CHECK_EQ(station.bus.count('w'), 0);
      CHECK(!station.programmer.controllerUnknown());
    }
    // The same after a command that got no reply: the result says that too, and the command is not
    // sent again to a controller whose fault words cannot be read.
    for (int which = 0; which < 2; ++which) {
      Station station;
      station.bus.before = [&](size_t, char kind, uint16_t) {
        if (kind == 'c') {
          station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
        } else if (station.bus.count('c') == 1) {
          station.sim.regs.erase(gone[which]);
        }
      };
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
      CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
      CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
      CHECK(!result.wroteAny);
      CHECK_EQ(station.bus.count('w'), 0);
      CHECK_EQ(station.bus.count('c'), 1);
      CHECK_EQ(station.sim.resets, 0);
      CHECK_EQ(station.bus.log.back().addr, gone[which]);
      CHECK_EQ(station.bus.log.back().status, ss::SSIO_REFUSED);
      CHECK(!station.programmer.controllerUnknown());
    }
    // The load fault word stays silent twice, and answers on no third request.
    Station station;
    station.bus.before = [&](size_t index, char kind, uint16_t addr) {
      if (index > ss::ITEM_COUNT && kind == 'r' && addr == A_LOAD_FAULT) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
    // The command, the probe it missed while it restarted, the array fault word, and the load fault word twice.
    CHECK_EQ(station.bus.log.size(), ss::ITEM_COUNT + 1 + 1 + 1 + ss::READ_ATTEMPTS);
    CHECK_EQ(station.bus.count('w'), 0);
  }

  // The command is acknowledged and nothing restarts. With no edit pending, only a controller
  // that goes away for a moment shows that it restarted: this one goes on answering, so nothing
  // shows that the command works, and nothing is written.
  {
    Station station;
    station.sim.resetWorks = false;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_UNPROVEN);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);  // it acknowledged the command
    CHECK(!result.wroteAny);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.sim.resets, 0);
    CHECK(onlyPlanChanged(station.sim, fresh));
    CHECK(!editPending(station.sim));
    // Asked QUIET_PROBES times, PROBE_GAP_MS apart, as a restart may not begin at once; then
    // its load fault word.
    const size_t command = station.bus.nth('c', 0);
    CHECK_EQ(station.bus.log.size() - command, 1 + ss::QUIET_PROBES + 1);
    for (size_t i = command + 1; i < station.bus.log.size(); ++i) {
      const bool probe = i + 1 < station.bus.log.size();
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[i].addr, probe ? A_ARRAY_FAULT : A_LOAD_FAULT);
      if (probe && i > command + 1) {
        CHECK(station.bus.log[i].at - station.bus.log[i - 1].end >= ss::PROBE_GAP_MS);
      }
    }
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
    checkPauses(station);
  }
  // The same controller with an edit pending: that it is still pending shows the command did
  // nothing. Asked twice, refused, and nothing written.
  {
    Station station;
    station.sim.resetWorks = false;
    station.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    chargeForPending(station.sim);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(station.bus.count('c'), ss::RESTART_ATTEMPTS);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK(editPending(station.sim));
  }
  // The same pending edit on a controller that gives the command no reply at all: the same, and
  // the result says that the command got none.
  {
    Station station;
    station.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    chargeForPending(station.sim);
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK_EQ(station.bus.count('c'), ss::RESTART_ATTEMPTS);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.sim.resets, 0);
    CHECK(editPending(station.sim));
    checkPauses(station);
  }
  // A controller that restarts without missing a request: the pending edit it cleared shows the
  // restart. It is asked a few seconds first, as it would be if its restart were yet to come.
  {
    Station station;
    station.sim.resetDownMs = 0;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    chargeForPending(station.sim);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.sim.resets, 2);
    const size_t command = station.bus.nth('c', 0);
    for (size_t i = 1; i <= ss::QUIET_PROBES; ++i) {
      CHECK_EQ(station.bus.log[command + i].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[command + i].addr, A_ARRAY_FAULT);
    }
    CHECK_EQ(station.bus.log[command + ss::QUIET_PROBES + 1].addr, A_LOAD_FAULT);
    CHECK_EQ(station.bus.log[command + ss::QUIET_PROBES + 2].kind, 'w');
  }
  // One that restarts a moment after the command: it answers the first looks, then misses one
  // while it restarts. The miss shows the restart.
  {
    Station station;
    station.bus.before = [&](size_t index, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.resetWorks = station.bus.count('c') > 0;  // the first one takes effect late: below
      }
      if (station.bus.count('c') == 1 && index == station.bus.nth('c', 0) + 4) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    const size_t command = station.bus.nth('c', 0);
    for (size_t i = command + 1; i < command + 4; ++i) {
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_OK);
    }
    CHECK_EQ(station.bus.log[command + 4].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[command + 5].addr, A_ARRAY_FAULT);  // asked again until it is back
    CHECK_EQ(station.bus.log[command + 6].addr, A_LOAD_FAULT);
    CHECK_EQ(station.bus.log[command + 7].kind, 'w');
  }
  // The first restart is shown, the second is not: the controller goes on answering after it,
  // and reports no pending edit before or after (it never does). The values are written, and
  // nothing shows they are in effect.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      station.sim.regs[A_ARRAY_FAULT] = 0;
      station.sim.regs[A_LOAD_FAULT] = 0;
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.resetWorks = false;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_UNPROVEN);
    CHECK(!ss::outcomeIsGood(result.outcome));
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(station.bus.count('c'), 2);  // a pending edit it could clear was never seen: one command
    CHECK_EQ(station.sim.resets, 1);
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }
  // The same controller, and its last restart command gets no reply. That shows nothing, and no
  // pending edit was seen that could clear, so the command is sent once more. First: the command
  // was lost, the controller takes the second, and the request it misses shows the restart.
  // Then: it answers neither, and nothing shows that the values are in effect.
  for (int kind = 0; kind < 2; ++kind) {
    Station station;
    station.bus.before = [&station, kind](size_t, char request, uint16_t) {
      station.sim.regs[A_ARRAY_FAULT] = 0;
      station.sim.regs[A_LOAD_FAULT] = 0;
      if (request == 'c' && (kind == 0 ? station.bus.count('c') == 1 : station.bus.count('c') >= 1)) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, kind == 0 ? ss::OUTCOME_PROGRAMMED : ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, kind == 0 ? ss::RESTART_DONE : ss::RESTART_UNPROVEN);
    CHECK((result.notes & ss::NOTE_EDIT_FAULT_NOT_SEEN) != 0);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, kind == 0 ? 0 : ss::NOTE_RESTART_UNANSWERED);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, kind == 0 ? 2u : 1u);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
    const size_t last = station.bus.nth('c', 1);
    CHECK_EQ(station.bus.log[last].status, ss::SSIO_NO_REPLY);
    for (size_t i = 1; i <= ss::QUIET_PROBES; ++i) {
      CHECK_EQ(station.bus.log[last + i].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[last + i].addr, A_ARRAY_FAULT);
    }
    CHECK_EQ(station.bus.log[last + ss::QUIET_PROBES + 1].addr, A_LOAD_FAULT);
    CHECK_EQ(station.bus.nth('c', 2), last + ss::QUIET_PROBES + 2);
    CHECK_EQ(station.bus.log[station.bus.nth('c', 2)].status, kind == 0 ? ss::SSIO_OK : ss::SSIO_NO_REPLY);
    checkPauses(station);
  }
  // A command without a reply is forgotten once another has gone out. Here the first command of
  // the restart before the writes is lost and the second works. The last restart's command is
  // acknowledged and shows nothing, on a controller that never reports the edit: that one is not
  // sent again, as it would be had it got no reply.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      station.sim.regs[A_ARRAY_FAULT] = 0;
      station.sim.regs[A_LOAD_FAULT] = 0;
      if (kind == 'c') {
        if (station.bus.count('c') == 0) {
          station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
        }
        station.sim.resetWorks = station.bus.count('c') < 2;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_UNPROVEN);
    CHECK((result.notes & ss::NOTE_EDIT_FAULT_NOT_SEEN) != 0);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, 1);
    CHECK_EQ(station.bus.log[station.bus.nth('c', 0)].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[station.bus.nth('c', 1)].status, ss::SSIO_OK);
    CHECK_EQ(station.bus.log[station.bus.nth('c', 2)].status, ss::SSIO_OK);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }
  // The pending edit is not seen while the controller waits (its load fault word is silent then),
  // and the last restart command does nothing: the controller answers on, and then reports the
  // edit. That shows what the second command has to clear, and its clearing shows the restart,
  // although this controller restarts without missing a request.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'r' && addr == A_LOAD_FAULT && station.bus.count('w') > 0 && station.bus.count('c') == 1) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.resetWorks = false;
      } else if (kind == 'c' && station.bus.count('c') == 2) {
        station.sim.resetWorks = true;
        station.sim.resetDownMs = 0;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(!editPending(station.sim));
    for (size_t i = station.bus.nth('c', 2) + 1; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_OK);  // it missed nothing after the last command
    }
  }
}

// ============================================================================
// The writes
// ============================================================================

// A hook that injects `fault` into the request with index `at`.
static void failAt(Station &station, size_t at, SimSunSaver::Fault fault, unsigned times = 1) {
  station.bus.before = [&station, at, fault, times](size_t index, char, uint16_t) {
    if (index == at) {
      station.sim.failNext(fault, times);
    }
  };
}

static void testWrites() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  const Sequence quiet = quietRun();
  const size_t firstWrite = ss::ITEM_COUNT + 4;  // after the reads, the command, a missed probe and the two fault words
  CHECK_EQ(quiet[firstWrite].first, 'w');
  CHECK_EQ(quiet[firstWrite].second, A_EV_EQ2);
  const size_t hvdWrite = firstWrite + 2;  // the HVD comes down, and so goes right after equalization
  CHECK_EQ(quiet[hvdWrite].first, 'w');
  CHECK_EQ(quiet[hvdWrite].second, A_EV_HVD);

  // The acknowledgement of a write is lost, or damaged, on its way back. The register holds the
  // value, the read says so, and it is not written again.
  {
    const SimSunSaver::Fault faults[] = {SimSunSaver::FAULT_LOST_REPLY, SimSunSaver::FAULT_WRONG_ECHO,
                                         SimSunSaver::FAULT_BAD_CRC, SimSunSaver::FAULT_TRUNCATE,
                                         SimSunSaver::FAULT_GARBAGE};
    for (size_t f = 0; f < sizeof(faults) / sizeof(faults[0]); ++f) {
      Station station;
      failAt(station, hvdWrite, faults[f]);
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
      CHECK_EQ(station.bus.log[hvdWrite].status, ss::SSIO_NO_REPLY);
      CHECK_EQ(station.bus.count('w', A_EV_HVD), 1);
      CHECK_EQ(station.bus.count('w'), 15);
      CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_WRITTEN);
      checkPauses(station);
      CHECK_EQ(station.bus.disorder, 0);
    }
  }
  // The write itself is lost. The register reads what it held, and is written once more.
  {
    Station station;
    failAt(station, hvdWrite, SimSunSaver::FAULT_NO_REPLY);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.count('w', A_EV_HVD), 2);
    CHECK_EQ(station.bus.count('w'), 16);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_WRITTEN);
    CHECK(holdsProfile(station.sim, profile));
    checkPauses(station);
  }
  // It is lost twice: the run stops there, writes nothing after it, and still restarts the controller.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'w' && addr == A_EV_HVD) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK(!ss::outcomeIsGood(result.outcome));
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_NOT_TAKEN);
    CHECK_EQ(entryFor(result, A_EV_HVD)->found, reg(fresh, A_EV_HVD));
    CHECK_EQ(station.bus.count('w', A_EV_HVD), ss::WRITE_ATTEMPTS);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 1);    // EV_eq2
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNCHANGED), 2);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), 13);   // everything after it
    // Temperature compensation is among them: it goes off only once the charge voltages that
    // come down hold their new values.
    CHECK_EQ(statusOf(result, A_EV_TEMPCOMP), ss::ENTRY_PENDING);
    CHECK_EQ(reg(station.sim, A_EV_TEMPCOMP), reg(fresh, A_EV_TEMPCOMP));
    CHECK_EQ(station.bus.count('w'), 1 + ss::WRITE_ATTEMPTS);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(!editPending(station.sim));
    CHECK(onlyPlanChanged(station.sim, fresh) && beforeOrTarget(station.sim, fresh, profile));
    CHECK_EQ(reg(station.sim, A_EV_EQ2), 0);
    CHECK_EQ(reg(station.sim, A_EV_LVD), reg(fresh, A_EV_LVD));
    CHECK_EQ(station.bus.disorder, 0);
    CHECK(!station.programmer.controllerUnknown());
    // The registers that were written, or held their words already, are read once more after the
    // restart (EV_eq2, EV_eq and ER_icomp), the others are not.
    const size_t lastCommand = station.bus.nth('c', 1);
    CHECK_EQ(station.bus.log.size() - lastCommand, 1 + 1 + 2 + 3 + 1);
    checkPauses(station);
  }
  // The controller refuses to store anything.
  {
    Station station;
    station.sim.refuseWrites = true;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(statusOf(result, A_EV_EQ2), ss::ENTRY_REFUSED);
    CHECK_EQ(station.bus.count('w'), 1);  // refused is refused: not asked again
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), 14);
    CHECK(result.wroteAny);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(onlyPlanChanged(station.sim, fresh));
    CHECK(!holdsProfile(station.sim, profile));
    // It refused the write and reports no pending edit, which the note says.
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF | ss::NOTE_EDIT_FAULT_NOT_SEEN);
  }
  // It refuses, and holds the value all the same: the read decides.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'w' && addr == A_EV_EQ2) {
        station.sim.refuseWrites = true;
        station.sim.regs[A_EV_EQ2] = 0;
      } else {
        station.sim.refuseWrites = false;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(statusOf(result, A_EV_EQ2), ss::ENTRY_WRITTEN);
    CHECK_EQ(station.bus.log[firstWrite].status, ss::SSIO_REFUSED);
  }
  // It stores another word than it was given.
  {
    Station station;
    station.sim.storeMask = 0xFFF0;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    // EV_eq2's zero passes the mask. EV_hvd (4735 = 0x127F) does not, and the run stops before
    // temperature compensation.
    CHECK_EQ(statusOf(result, A_EV_EQ2), ss::ENTRY_WRITTEN);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_ALTERED);
    CHECK_EQ(statusOf(result, A_EV_TEMPCOMP), ss::ENTRY_PENDING);
    CHECK_EQ(entryFor(result, A_EV_HVD)->found, 0x1270);
    CHECK_EQ(station.bus.count('w', A_EV_HVD), 1);  // not written again: it is not a lost write
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), 13);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(!editPending(station.sim));
    const std::string text =
        textFrom([&](ss::Text *t) { ss::describeEntry(*entryFor(result, A_EV_HVD), result.scale, t); });
    CHECK_HAS(text, "EV_hvd: 15.20 V -> 14.45 V, altered by the charger: read back as 14.40 V, and not read again");
    CHECK(!has(text.c_str(), "holds"));
  }
  // The restart changes that word once more. The run does not read the register again, so what it
  // gives is the word read back after the write, said to be that, and the page says the same.
  {
    Station station;
    station.sim.storeMask = 0xFFF0;
    size_t coils = 0;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && ++coils == 2) {
        station.sim.regs[A_EV_HVD] = 0x1200;  // 14.06 V
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(coils, 2u);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_ALTERED);
    CHECK_EQ(entryFor(result, A_EV_HVD)->found, 0x1270);
    CHECK_EQ(station.sim.regs[A_EV_HVD], 0x1200);
    size_t restartAt = 0;
    for (size_t i = 0; i < station.bus.log.size(); ++i) {
      restartAt = station.bus.log[i].kind == 'c' ? i : restartAt;
    }
    size_t hvdAfter = 0;
    size_t eq2After = 0;
    for (size_t i = restartAt; i < station.bus.log.size(); ++i) {
      hvdAfter += (station.bus.log[i].kind == 'r' && station.bus.log[i].addr == A_EV_HVD) ? 1 : 0;
      eq2After += (station.bus.log[i].kind == 'r' && station.bus.log[i].addr == A_EV_EQ2) ? 1 : 0;
    }
    CHECK_EQ(hvdAfter, 0u);  // not read again
    CHECK_EQ(eq2After, 1u);  // while the one written before it is
    CHECK_EQ(statusOf(result, A_EV_EQ2), ss::ENTRY_WRITTEN);
    const std::string text =
        textFrom([&](ss::Text *t) { ss::describeEntry(*entryFor(result, A_EV_HVD), result.scale, t); });
    CHECK_HAS(text, "altered by the charger: read back as 14.40 V, and not read again");
    CHECK(!has(text.c_str(), "holds"));
    CHECK(!has(text.c_str(), "14.06 V"));
    JsonDocument page;
    ss::describeProgramResult(result, page.to<JsonObject>());
    std::string shown;
    serializeJson(page, shown);
    CHECK_HAS(shown, "\"15.20 V\",\"14.45 V\",\"altered by the charger: read back as 14.40 V, and not read again\"]");
    CHECK(!has(shown.c_str(), "altered by the charger: it holds"));
  }
  // The register cannot be read after its write.
  {
    Station station;
    station.bus.before = [&](size_t index, char kind, uint16_t addr) {
      if (index > firstWrite && kind == 'r' && addr == A_EV_HVD) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_NO_ANSWER);
    CHECK_EQ(station.bus.count('w', A_EV_HVD), 1);
    CHECK_EQ(station.bus.count('r', A_EV_HVD), 1 + ss::READ_ATTEMPTS);  // once before the run, twice after the write
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(!editPending(station.sim));
    checkPauses(station);
  }
  {
    // It answers the second request: one lost reply stops nothing.
    Station station;
    failAt(station, firstWrite + 5, SimSunSaver::FAULT_NO_REPLY);  // the read after the write of EV_hvd
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.count('w', A_EV_HVD), 1);
    checkPauses(station);
  }
  {
    // The controller refuses to let it be read.
    Station station;
    station.bus.before = [&](size_t index, char kind, uint16_t addr) {
      if (index > firstWrite && kind == 'r' && addr == A_EV_HVD) {
        station.sim.regs.erase(A_EV_HVD);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_NO_ANSWER);
    CHECK_EQ(station.bus.count('r', A_EV_HVD), 2);  // refused is refused: not asked again
  }

  // The controller does not report the pending edit that the specification promises.
  {
    Station station;
    station.bus.before = [&](size_t, char, uint16_t) {
      station.sim.regs[A_ARRAY_FAULT] = 0;
      station.sim.regs[A_LOAD_FAULT] = 0;
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF | ss::NOTE_EDIT_FAULT_NOT_SEEN);
    CHECK_EQ(station.bus.count('c'), 2);  // the command is sent all the same
  }
  {
    // One of the two words is enough to see it, and a word that cannot be read settles nothing.
    for (int which = 0; which < 4; ++which) {
      Station station;
      station.bus.before = [&](size_t index, char, uint16_t) {
        if (index <= firstWrite) {
          return;
        }
        if (which == 0) {
          station.sim.regs[A_ARRAY_FAULT] = 0;
        } else if (which == 1) {
          station.sim.regs[A_LOAD_FAULT] = 0;
        } else if (station.bus.count('c') < 2) {
          station.sim.regs.erase(which == 2 ? A_ARRAY_FAULT : A_LOAD_FAULT);
        } else {
          station.sim.regs[A_ARRAY_FAULT] = 0;
          station.sim.regs[A_LOAD_FAULT] = 0;
        }
      };
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.notes & ss::NOTE_EDIT_FAULT_NOT_SEEN, 0);
      CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
      // With the array fault word gone, the load fault word is not asked for while it waits.
      if (which == 2) {
        const size_t lastWrite = station.bus.nth('w', 14);
        CHECK_EQ(station.bus.log[lastWrite + 2].addr, A_LOAD_STATE);
        CHECK_EQ(station.bus.log[lastWrite + 3].addr, A_ARRAY_FAULT);
        CHECK_EQ(station.bus.log[lastWrite + 4].kind, 'c');
      }
    }
  }

  // What the LOAD output does while the controller waits, and afterwards.
  {
    Station station;
    station.bus.before = [&](size_t index, char, uint16_t) {
      if (index <= firstWrite) {
        return;
      }
      station.sim.regs[A_LOAD_STATE] = station.bus.count('c') < 2 ? 4 : 0;  // FAULT, then START
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.loadStateBefore, 1);
    CHECK_EQ(result.loadStateEdit, 4);
    CHECK_EQ(result.loadStateAfter, 0);
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeLoad(result, t); }),
             std::string("LOAD output: LOAD_ON before the run, FAULT while the charger waited for its restart, "
                         "START at the end."));
  }
  {
    // A word that is no state the controller has is kept apart from "not read".
    Station station;
    station.sim.regs[A_LOAD_STATE] = 0x1234;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.loadStateBefore, ss::LOAD_STATE_OTHER);
    CHECK_EQ(result.loadStateAfter, ss::LOAD_STATE_OTHER);
    station.sim.regs[A_LOAD_STATE] = 0x00FF;
    CHECK_EQ(station.run().loadStateBefore, ss::LOAD_STATE_OTHER);
    station.sim.regs[A_LOAD_STATE] = 0x00FD;
    CHECK_EQ(station.run().loadStateBefore, 0xFD);
  }
}

// ============================================================================
// The restart after the writes, and taking a run up again
// ============================================================================
static void testFinalRestart() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;

  // The command is lost once: the controller answers, still waits, and gets it again.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(!editPending(station.sim));
    checkPauses(station);
  }
  // It is acknowledged once without doing anything: the same.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.resetWorks = station.bus.count('c') != 1;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, 2);
  }
  // It gets no reply either time, and the controller still waits: the restart failed, the result
  // says that the command got no reply, and no look follows a controller that answers.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') >= 1) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(station.bus.count('c'), 1 + ss::RESTART_ATTEMPTS);
    CHECK_EQ(station.sim.resets, 1);
    CHECK(editPending(station.sim));
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }
  // The controller refuses it now, although it took it before the writes.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'w') {
        station.sim.coils.erase(A_COIL_RESTART);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_REFUSED);
    CHECK_EQ(result.refusals, 0);  // a refusal is for a run that wrote nothing
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(station.bus.count('c'), 2);  // refused is refused: not sent again
    CHECK(editPending(station.sim));
    CHECK(holdsProfile(station.sim, profile));
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
    // The registers are read again all the same: 17 and the load state.
    CHECK_EQ(station.bus.log.size() - station.bus.nth('c', 1), 1 + ss::PLAN_ENTRIES + 1);
    CHECK_EQ(result.loadStateAfter, 1);
  }

  // The controller does not come back from it. The run ends not knowing, and is taken up again.
  // (A short timeout, so that BACK_PROBES ends the wait and not the time limit.)
  {
    Station station;
    station.master.responseTimeoutMs = 300;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.resetDownMs = 3600UL * 1000UL;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);  // it acknowledged the command
    CHECK_EQ(result.probes, ss::BACK_PROBES);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(result.loadStateAfter, ss::LOAD_STATE_NOT_READ);
    CHECK(station.programmer.controllerUnknown());
    CHECK(station.programmer.ended());
    // Nothing is asked after the last unanswered request.
    CHECK_EQ(station.bus.log.size() - station.bus.nth('c', 1), 1 + ss::BACK_PROBES);
    checkPauses(station);

    // Taken up while it is still gone: two requests, and it still does not know.
    size_t had = station.bus.log.size();
    CHECK(station.programmer.resume());
    CHECK(station.programmer.active());
    CHECK(!station.programmer.controllerUnknown());  // not while it is looking
    station.drive();
    CHECK_EQ(station.bus.log.size() - had, ss::READ_ATTEMPTS);
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK(station.programmer.controllerUnknown());

    // It is back, and has restarted in the meantime: no command, the registers once more.
    station.sim.advance(3600UL * 1000UL);
    had = station.bus.log.size();
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.loadStateAfter, 1);
    CHECK_EQ(station.bus.log.size() - had, 2 + ss::PLAN_ENTRIES + 1);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.bus.count('w'), 15);
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
    CHECK(station.commits.size() == 2);  // taking a run up again waits for no go
  }
  // The line went dead before the command reached the controller, which still waits when it is back.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.powered = false;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);  // the result says that it may not have
    CHECK(station.programmer.controllerUnknown());
    station.bus.before = nullptr;
    station.sim.powered = true;
    CHECK(editPending(station.sim));
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(!editPending(station.sim));
    CHECK(holdsProfile(station.sim, profile));
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }
  // The controller restarts at the command without acknowledging it, and is not back while the
  // run asks: the run ends not knowing, and its result says that the command got no reply. The
  // look finds the controller back with no edit pending. That shows the restart, so the look
  // sends nothing and the result no longer notes the missing reply.
  {
    Station station;
    station.master.responseTimeoutMs = 300;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.resetAcknowledged = false;
        station.sim.resetDownMs = 3600UL * 1000UL;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK_EQ(result.probes, ss::BACK_PROBES);
    CHECK_EQ(station.bus.count('c'), 2);  // a controller that says nothing is not sent it again
    CHECK_EQ(station.bus.log[station.bus.nth('c', 1)].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(station.programmer.controllerUnknown());
    checkPauses(station);
    station.bus.before = nullptr;
    station.sim.advance(3600UL * 1000UL);
    CHECK(!editPending(station.sim));
    const size_t had = station.bus.log.size();
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(station.bus.log.size() - had, 2 + ss::PLAN_ENTRIES + 1);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK(holdsProfile(station.sim, profile));
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
  }

  // It comes back and its fault words cannot be read: not confirmed. The registers are read all
  // the same, and the run is taken up again later.
  {
    const uint16_t gone[] = {A_ARRAY_FAULT, A_LOAD_FAULT};
    for (int which = 0; which < 2; ++which) {
      Station station;
      station.bus.before = [&](size_t, char kind, uint16_t) {
        if (kind == 'r' && station.bus.count('c') == 2) {
          station.sim.regs.erase(gone[which]);
        }
      };
      const ss::ProgramResult &result = station.run();
      CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
      CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
      CHECK_EQ(result.loadStateAfter, 1);
      CHECK_EQ(result.notes & ss::NOTE_VERIFY_INCOMPLETE, 0);
      CHECK(station.programmer.controllerUnknown());
      // Still unreadable: the same again, with what the run read after the restart.
      CHECK(station.programmer.resume());
      station.drive();
      CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
      CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
      CHECK_EQ(result.loadStateAfter, 1);
      CHECK(station.programmer.controllerUnknown());
      station.bus.before = nullptr;
      station.sim.regs[gone[which]] = 0;
      // The second time the load state cannot be read then: the run does not give the one it
      // read before its look as this reading's.
      if (which == 1) {
        station.sim.regs.erase(A_LOAD_STATE);
      }
      CHECK(station.programmer.resume());
      station.drive();
      CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
      CHECK_EQ(result.restart, ss::RESTART_DONE);
      CHECK_EQ(result.loadStateAfter, which == 1 ? ss::LOAD_STATE_NOT_READ : 1);
      CHECK(!station.programmer.controllerUnknown());
    }
  }

  // A register no longer holds its word after the restart.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'r' && station.bus.count('c') == 2) {
        station.sim.regs[A_EV_LVD] = reg(fresh, A_EV_LVD);
        station.sim.regs[A_EV_EQ] = 0x1300;  // one that was not written, too
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_VERIFY_FAILED);
    CHECK(!ss::outcomeIsGood(result.outcome));
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_LVD), ss::ENTRY_LOST);
    CHECK_EQ(statusOf(result, A_EV_EQ), ss::ENTRY_LOST);
    CHECK_EQ(entryFor(result, A_EV_LVD)->found, reg(fresh, A_EV_LVD));
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_LOST), 2);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 14);
    CHECK_HAS(textFrom([&](ss::Text *t) { ss::describeEntry(*entryFor(result, A_EV_LVD), result.scale, t); }),
              "EV_lvd: 11.50 V -> 13.10 V, lost after the restart: it holds 11.50 V");
    CHECK(!station.programmer.controllerUnknown());
  }

  // Only one register has lost its word: the same.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'r' && station.bus.count('c') == 2) {
        station.sim.regs[A_EV_LVD] = reg(fresh, A_EV_LVD);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_VERIFY_FAILED);
    CHECK_EQ(statusOf(result, A_EV_LVD), ss::ENTRY_LOST);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_LOST), 1);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 14);
  }

  // A register cannot be read again after the restart: the run cannot say that the charger holds
  // what it asked for, and says so.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'r' && station.bus.count('c') == 2) {
        station.sim.regs.erase(A_ET_FLOAT);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK(!ss::outcomeIsGood(result.outcome));
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF | ss::NOTE_VERIFY_INCOMPLETE);
    CHECK_EQ(statusOf(result, A_ET_FLOAT), ss::ENTRY_UNREAD);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), 1);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 14);
    CHECK_EQ(result.loadStateAfter, 1);
    CHECK_EQ(station.bus.log.size(), quietRun().size());
    CHECK(!station.programmer.controllerUnknown());
    // It was written, and read back, before the restart.
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeRun(result, t); }),
               std::string("unverified: 15 of 17 registers written, 2 already set, 1 not read after the restart"));
  }
  // Two registers in a row miss one request each: each is asked once more, and both are read.
  {
    Station station;
    station.bus.before = [&](size_t index, char kind, uint16_t) {
      if (kind == 'r' && station.bus.count('c') == 2) {
        const size_t firstRead = station.bus.nth('c', 1) + 4;  // after the missed probe and the two fault words
        if (index == firstRead || index == firstRead + 2) {
          station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
        }
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes & ss::NOTE_VERIFY_INCOMPLETE, 0);
    CHECK_EQ(station.bus.log.size(), quietRun().size() + 2);
    const size_t firstRead = station.bus.nth('c', 1) + 4;
    CHECK_EQ(station.bus.log[firstRead + 1].addr, station.bus.log[firstRead].addr);
    CHECK_EQ(station.bus.log[firstRead + 3].addr, station.bus.log[firstRead + 2].addr);
    CHECK(station.bus.log[firstRead + 2].addr != station.bus.log[firstRead].addr);
    CHECK_EQ(station.bus.log[firstRead + 3].status, ss::SSIO_OK);
    checkPauses(station);
  }
  // The controller stops answering after its restart was seen: three registers are asked for,
  // twice each, and then the run ends without asking for the other fourteen. None of the 17 is
  // confirmed.
  {
    Station station;
    station.bus.before = [&](size_t index, char, uint16_t) {
      if (station.bus.count('c') == 2 && index >= station.bus.nth('c', 1) + 4) {
        station.sim.powered = false;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes, ss::NOTE_SW1_OFF | ss::NOTE_VERIFY_INCOMPLETE);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), ss::PLAN_ENTRIES);
    CHECK_EQ(result.loadStateAfter, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(station.bus.log.size() - station.bus.nth('c', 1), 1 + 1 + 2 + ss::VERIFY_MISSES * ss::READ_ATTEMPTS);
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }
  {
    // Two that cannot be read, then one that can: the count starts again, and the run reads on.
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'r' && station.bus.count('c') == 2) {
        station.sim.regs.erase(A_EV_EQ);
        station.sim.regs.erase(A_EV_EQ2);  // then EV_hvd, which reads
        station.sim.regs.erase(A_EV_HVR);
        station.sim.regs.erase(A_EVB_REF_LIM);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), 4);
    CHECK_EQ(result.loadStateAfter, 1);  // read at the very end: the run went through all 17
    CHECK_EQ(station.bus.log.size(), quietRun().size());
  }

  // The power goes while the run writes. It stops, cannot restart the controller, and is taken up
  // again when the controller is back: the outcome stays "stopped", the controller is restarted.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'w' && addr == A_EV_REG) {
        station.sim.powered = false;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK_EQ(statusOf(result, A_EV_REG), ss::ENTRY_NO_ANSWER);
    CHECK_EQ(statusOf(result, A_EVB_REF_LIM), ss::ENTRY_WRITTEN);
    // Bank 1's absorption goes up, and so after its float, which comes down, and after temperature
    // compensation.
    CHECK_EQ(statusOf(result, A_EV_FLOAT), ss::ENTRY_WRITTEN);
    CHECK_EQ(statusOf(result, A_EV_TEMPCOMP), ss::ENTRY_WRITTEN);
    CHECK_EQ(statusOf(result, A_EV_LVR), ss::ENTRY_PENDING);
    CHECK_EQ(result.loadStateEdit, ss::LOAD_STATE_NOT_READ);
    CHECK(station.programmer.controllerUnknown());
    checkPauses(station);
    station.bus.before = nullptr;
    station.sim.powered = true;
    CHECK(editPending(station.sim));
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_REG), ss::ENTRY_NO_ANSWER);
    CHECK_EQ(statusOf(result, A_EVB_REF_LIM), ss::ENTRY_WRITTEN);
    CHECK(!editPending(station.sim));
    CHECK(!station.programmer.controllerUnknown());
    CHECK(onlyPlanChanged(station.sim, fresh) && beforeOrTarget(station.sim, fresh, profile));
    CHECK_EQ(station.bus.disorder, 0);
  }

  // A run is taken up again only when it ended not knowing.
  {
    ss::Programmer idle;
    CHECK(!idle.resume());
    CHECK(!idle.controllerUnknown());
    Station station;
    station.programmer.start(profile, true);
    CHECK(!station.programmer.resume());  // not while it runs
    CHECK(!station.programmer.step(station.bus, 4));
    CHECK(!station.programmer.resume());
    CHECK_EQ(station.bus.log.size(), 4);
    station.drive(false);  // stepped once already
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(!station.programmer.resume());
    CHECK(station.programmer.ended());
  }
}

// ============================================================================
// A line that does not go quiet: requests the client's port does not send (SSIO_NOT_SENT)
// ============================================================================

// Whether `addr` is one of the registers a run writes.
static bool planAddr(uint16_t addr) {
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    if (kPlanAddrs[i] == addr) {
      return true;
    }
  }
  return false;
}

static void testLineNotQuiet() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  const uint32_t cutMs = ss::runCutMs(1000, ss::modbusRequestLimitMs(1000));

  // The first restart command does not go out once. It goes out after a rest, and nothing is
  // written before the controller has got it and restarted.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'c' && station.bus.count('c') == 0; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(holdsProfile(station.sim, profile));
    const size_t first = station.bus.nth('c', 0);
    CHECK_EQ(station.bus.log[first].status, ss::SSIO_NOT_SENT);
    CHECK_EQ(station.bus.log[first + 1].kind, 'c');  // the same command, and no look for a restart before it
    CHECK(station.bus.log[first + 1].status != ss::SSIO_NOT_SENT);
    CHECK(station.bus.log[first + 1].at - station.bus.log[first].end >= station.master.responseTimeoutMs);
    CHECK_EQ(station.bus.sent('c'), 2);
    CHECK(station.bus.nth('w', 0) > first + 1);
    CHECK_EQ(station.commits.size(), 2);
    checkPauses(station);
  }

  // It never goes out: the line stays busy from the first restart command on. The run asks for
  // nothing else, ends at its cut with no link, has written nothing and owes nothing.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'c' || station.bus.count('c') > 0; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_NOT_NEEDED);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, ss::NOTE_TIME_LIMIT);
    CHECK_EQ(station.sim.resets, 0);
    CHECK_EQ(station.bus.sent('c'), 0);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK(station.bus.count('c') >= 10);
    for (size_t i = station.bus.nth('c', 0); i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'c');
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_NOT_SENT);
    }
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)cutMs + 1100);
    CHECK(onlyPlanChanged(station.sim, fresh) && beforeOrTarget(station.sim, fresh, profile));
    CHECK(!holdsProfile(station.sim, profile));
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }

  // The first restart command goes out and gets no reply, nothing shows a restart, and the second
  // never goes out: the line is busy for it from then on. The run ends at its cut with nothing
  // written, and the result still says how the command that went out fared: a command that did
  // not go out takes nothing from that.
  {
    Station station;
    station.sim.resetWorks = false;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'c' && station.bus.sent('c') == 1; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_UNPROVEN);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK_EQ(station.bus.sent('c'), 1);
    CHECK(station.bus.count('c') >= 10);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.sim.resets, 0);
    for (size_t i = station.bus.nth('c', 1); i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'c');
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_NOT_SENT);
    }
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)cutMs + 1100);
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
  }

  // Looks after the command that do not go out show nothing. This controller takes the command
  // and does not restart, with no edit pending: it is asked until it has answered QUIET_PROBES
  // times, nothing shows that it restarted, and nothing is written.
  {
    Station station;
    station.sim.resetWorks = false;
    station.bus.busy = [&](size_t index, char, uint16_t) {
      const size_t command = station.bus.nth('c', 0);
      return command < station.bus.log.size() && index > command && index <= command + 3;
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_NO_RESTART);
    CHECK_EQ(result.restart, ss::RESTART_UNPROVEN);
    CHECK_EQ(result.probes, 0);  // the controller left none unanswered
    CHECK(!result.wroteAny);
    CHECK_EQ(station.bus.count('w'), 0);
    const size_t command = station.bus.nth('c', 0);
    CHECK_EQ(station.bus.log.size() - command, 1 + 3 + ss::QUIET_PROBES + 1);
    for (size_t i = command + 1; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].status, i <= command + 3 ? ss::SSIO_NOT_SENT : ss::SSIO_OK);
      CHECK_EQ(station.bus.log[i].addr, i + 1 < station.bus.log.size() ? A_ARRAY_FAULT : A_LOAD_FAULT);
    }
    CHECK(onlyPlanChanged(station.sim, fresh));
    checkPauses(station);
  }

  // The last restart command does not go out once: it goes out after a rest.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'c' && station.bus.count('c') == 1; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.sim.resets, 2);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.bus.sent('c'), 2);
    const size_t second = station.bus.nth('c', 1);
    CHECK_EQ(station.bus.log[second].status, ss::SSIO_NOT_SENT);
    CHECK_EQ(station.bus.log[second + 1].kind, 'c');
    CHECK(holdsProfile(station.sim, profile));
    checkPauses(station);
  }
  // A command that did not go out is no attempt: it does not go out, the next one is taken and
  // does nothing (the controller still waits), and the one after it restarts the controller.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'c' && station.bus.count('c') == 1; };
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.resetWorks = station.bus.sent('c') != 1;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.sim.resets, 2);
    CHECK_EQ(station.bus.count('c'), 4);
    CHECK_EQ(station.bus.sent('c'), 3);
    CHECK(!editPending(station.sim));
    checkPauses(station);
  }

  // Looks after the last command that do not go out, to the end: the cut ends them, the restart
  // is not confirmed, and the client owes the controller a look, which settles it on a line that
  // is quiet again.
  {
    Station station;
    station.bus.busy = [&](size_t index, char, uint16_t) {
      return station.bus.count('c') >= 2 && index > station.bus.nth('c', 1);
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK_EQ(result.probes, 0);
    CHECK(result.followUp);
    CHECK(result.wroteAny);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.sim.resets, 2);
    const size_t second = station.bus.nth('c', 1);
    CHECK(station.bus.log[second].status != ss::SSIO_NOT_SENT);
    CHECK(station.bus.log.size() - second > 5);
    for (size_t i = second + 1; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_NOT_SENT);
      CHECK_EQ(station.bus.log[i].addr, A_ARRAY_FAULT);
    }
    // No look goes out once the cut has come, but the one that finds the cut there.
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)cutMs + 1100);
    checkPauses(station);
    station.bus.busy = nullptr;
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.programmer.result().restart, ss::RESTART_DONE);
    CHECK(!station.programmer.controllerUnknown());
  }

  // The last restart command never goes out: the line stays busy for it. The run, which has
  // written, sends it again while its time limit allows and asks for nothing else, then leaves it
  // to a later look: the client owes the controller that look, which sends it on a line that is
  // quiet again.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'c' && station.bus.count('c') >= 1; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK(result.wroteAny);
    CHECK(result.followUp);
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, ss::NOTE_TIME_LIMIT);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.sim.resets, 1);
    CHECK(editPending(station.sim));
    CHECK_EQ(station.bus.sent('c'), 1);
    const size_t second = station.bus.nth('c', 1);
    CHECK(second < station.bus.log.size());
    CHECK(station.bus.log.size() - second >= 10);
    for (size_t i = second; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'c');
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_NOT_SENT);
    }
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)ss::RUN_LIMIT_MS);
    checkPauses(station);
    station.bus.busy = nullptr;
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.programmer.result().restart, ss::RESTART_DONE);
    CHECK(!station.programmer.controllerUnknown());
    CHECK_EQ(station.sim.resets, 2);
    CHECK(!editPending(station.sim));
    CHECK(holdsProfile(station.sim, profile));
  }

  // A write that does not go out once is written again after a rest, without a look first, and
  // it is no attempt: the next one is lost, and the one after it is still allowed.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'w' && station.bus.count('w') == 0; };
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'w' && station.bus.sent('w') == 0) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(station.sim, profile));
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_NOT_TAKEN), 0);
    const size_t first = station.bus.nth('w', 0);
    CHECK_EQ(station.bus.log[first].status, ss::SSIO_NOT_SENT);
    CHECK_EQ(station.bus.log[first + 1].kind, 'w');
    CHECK_EQ(station.bus.log[first + 1].addr, station.bus.log[first].addr);
    CHECK_EQ(station.bus.log[first + 1].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[first + 2].kind, 'r');
    CHECK_EQ(station.bus.log[first + 2].addr, station.bus.log[first].addr);
    CHECK_EQ(station.bus.log[first + 3].kind, 'w');
    CHECK_EQ(station.bus.log[first + 3].addr, station.bus.log[first].addr);
    CHECK_EQ(station.bus.log[first + 3].status, ss::SSIO_OK);
    checkPauses(station);
  }
  // Writes that never go out: the line stays busy from the first write on. Nothing was written,
  // so no restart is owed for it: the run ends at its cut with no link.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'w' || station.bus.count('w') > 0; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, ss::NOTE_TIME_LIMIT);
    CHECK_EQ(station.bus.sent('w'), 0);
    CHECK(station.bus.count('w') >= 10);
    CHECK_EQ(station.bus.count('c'), 1);  // the restart before the writes, and no other
    CHECK_EQ(station.sim.resets, 1);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN) + ss::countEntries(result, ss::ENTRY_NO_ANSWER) +
                 ss::countEntries(result, ss::ENTRY_NOT_TAKEN),
             0);
    const size_t first = station.bus.nth('w', 0);
    for (size_t i = first; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'w');
      CHECK_EQ(station.bus.log[i].addr, station.bus.log[first].addr);
    }
    CHECK(onlyPlanChanged(station.sim, fresh) && beforeOrTarget(station.sim, fresh, profile));
    CHECK(!holdsProfile(station.sim, profile));
    checkPauses(station);
  }

  // A line busy from the start: the reads before the run never go out. A request that did not go
  // out is no try, so the first register is asked again after each rest until the cut. The run
  // then ends with no link, as on a line where the controller does not answer, and has sent
  // nothing.
  {
    Station station;
    station.bus.busy = [](size_t, char, uint16_t) { return true; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, ss::NOTE_TIME_LIMIT);
    CHECK_EQ(station.bus.sent('r') + station.bus.sent('w') + station.bus.sent('c'), 0);
    CHECK_EQ(station.bus.count('w') + station.bus.count('c'), 0);
    CHECK(station.bus.count('r') >= 10);
    for (size_t i = 0; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].addr, A_EV_REG);  // the first register of the reading, every time
    }
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)cutMs + 1100);
    CHECK(station.commits.empty());
    CHECK(station.sim.requests.empty());
    checkPauses(station);
  }

  // The registers read again after the restart never go out: the first of them is asked until
  // the cut, and none is confirmed.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t addr) {
      return kind == 'r' && station.bus.count('c') >= 2 && planAddr(addr);
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes & ss::NOTE_VERIFY_INCOMPLETE, ss::NOTE_VERIFY_INCOMPLETE);
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, ss::NOTE_TIME_LIMIT);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), result.planned - ss::countEntries(result, ss::ENTRY_PENDING));
    CHECK(holdsProfile(station.sim, profile));
    const size_t second = station.bus.nth('c', 1);
    size_t unsent = 0;
    uint16_t firstAsked = 0;
    for (size_t i = second + 1; i < station.bus.log.size(); ++i) {
      if (station.bus.log[i].status == ss::SSIO_NOT_SENT) {
        firstAsked = unsent++ == 0 ? station.bus.log[i].addr : firstAsked;
        CHECK_EQ(station.bus.log[i].addr, firstAsked);
      }
    }
    CHECK(unsent >= 10);
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)ss::RUN_LIMIT_MS);
    checkPauses(station);
  }
}

// ============================================================================
// Reads that the line does not let go out
// ============================================================================
// A read that did not go out reached no controller, so it is no try: it is asked again after a
// rest, as after a miss, for as long as the run's time limit allows. That holds in every phase
// of a run, in its reading of the settings, and in a look at the charger.
static void testUnsentReads() {
  const ss::Profile profile = ss::lifepo4Profile();
  const uint32_t cutMs = ss::runCutMs(1000, ss::modbusRequestLimitMs(1000));
  // More in a row than a register has tries, and than a reading of the settings puts up with
  // misses.
  const size_t kUnsent = 2u * (ss::SnapshotReader::MISSES_PER_PASS + 1u);

  // The reading before the run: one register does not go out kUnsent times. It is asked again
  // each time, and the run goes on with every register read.
  {
    Station station;
    station.bus.busy = [&](size_t index, char kind, uint16_t) { return kind == 'r' && index >= 2 && index < 2 + kUnsent; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(station.sim, profile));
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, 0);
    for (size_t i = 2; i <= 2 + kUnsent && i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'r');
      CHECK_EQ(station.bus.log[i].addr, A_ET_FLOAT);
      CHECK_EQ(station.bus.log[i].status, i < 2 + kUnsent ? ss::SSIO_NOT_SENT : ss::SSIO_OK);
    }
    for (uint8_t i = 0; i < ss::ITEM_COUNT; ++i) {
      CHECK_MSG(station.programmer.before().status[i] != ss::SSIO_NO_REPLY, "register %u of the reading", (unsigned)i);
    }
    CHECK(ss::have(station.programmer.before(), ss::I_ET_FLOAT));
    checkPauses(station);
  }

  // A write's read-back does not go out three times: it is asked again, and the write stands.
  {
    Station station;
    station.bus.busy = [&](size_t index, char kind, uint16_t) {
      const size_t first = station.bus.nth('w', 0);
      return kind == 'r' && first < station.bus.log.size() && index > first && index <= first + 3;
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(station.sim, profile));
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_NO_ANSWER), 0);
    const size_t first = station.bus.nth('w', 0);
    CHECK(first + 5 < station.bus.log.size());
    for (size_t i = first + 1; i <= first + 4 && i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'r');
      CHECK_EQ(station.bus.log[i].addr, station.bus.log[first].addr);
      CHECK_EQ(station.bus.log[i].status, i <= first + 3 ? ss::SSIO_NOT_SENT : ss::SSIO_OK);
    }
    if (first + 5 < station.bus.log.size()) {
      CHECK_EQ(station.bus.log[first + 5].kind, 'w');  // the next register: the first is written
      CHECK(station.bus.log[first + 5].addr != station.bus.log[first].addr);
    }
    checkPauses(station);
  }

  // A read-back that gets no reply, then does not go out twice, then gets no reply again: the
  // requests that did not go out change nothing, and the two misses end the writes as they would
  // without them.
  {
    Station station;
    station.bus.busy = [&](size_t index, char kind, uint16_t) {
      const size_t first = station.bus.nth('w', 0);
      return kind == 'r' && first < station.bus.log.size() && (index == first + 2 || index == first + 3);
    };
    station.bus.before = [&](size_t index, char kind, uint16_t) {
      const size_t first = station.bus.nth('w', 0);
      if (kind == 'r' && first < station.bus.log.size() && (index == first + 1 || index == first + 4)) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_NO_ANSWER), 1);
    CHECK_EQ(station.bus.count('w'), 1);
    const size_t first = station.bus.nth('w', 0);
    CHECK(first + 5 < station.bus.log.size());
    for (size_t i = first + 1; i <= first + 4 && i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'r');
      CHECK_EQ(station.bus.log[i].addr, station.bus.log[first].addr);
      CHECK_EQ(station.bus.log[i].status, i == first + 2 || i == first + 3 ? ss::SSIO_NOT_SENT : ss::SSIO_NO_REPLY);
    }
    if (first + 5 < station.bus.log.size()) {
      CHECK(station.bus.log[first + 5].addr != station.bus.log[first].addr);  // not asked a third time
    }
    CHECK_EQ(result.restart, ss::RESTART_DONE);  // the writes stop, and the restart still ends them
    CHECK(!result.followUp);
    checkPauses(station);
  }

  // The look for a restart after the first command: its read of the load faults does not go out
  // three times. It is asked again, the restart is shown, and the run writes.
  {
    Station station;
    size_t unsent = 0;
    station.bus.busy = [&](size_t, char kind, uint16_t addr) {
      const bool hold = kind == 'r' && addr == A_LOAD_FAULT && station.bus.count('c') == 1 &&
                        station.bus.count('w') == 0 && unsent < 3;
      unsent += hold ? 1 : 0;
      return hold;
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(unsent, 3);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(holdsProfile(station.sim, profile));
    checkPauses(station);
  }

  // The look at the controller while it waits for its restart, after the writes: its read of the
  // load state does not go out three times. It is asked again, and the load state is known.
  {
    Station station;
    size_t unsent = 0;
    station.bus.busy = [&](size_t, char kind, uint16_t addr) {
      const bool hold = kind == 'r' && addr == A_LOAD_STATE && station.bus.count('c') == 1 && unsent < 3;
      unsent += hold ? 1 : 0;
      return hold;
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(unsent, 3);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(result.loadStateEdit != ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(result.notes & ss::NOTE_EDIT_FAULT_NOT_SEEN, 0);
    CHECK(holdsProfile(station.sim, profile));
    checkPauses(station);
  }

  // The reading once more after the last command: the first register, and then the load state,
  // do not go out three times each. Both are asked again: every register is confirmed, and the
  // load state is known.
  {
    Station station;
    size_t unsentPlan = 0;
    size_t unsentLoad = 0;
    station.bus.busy = [&](size_t, char kind, uint16_t addr) {
      if (kind != 'r' || station.bus.count('c') < 2) {
        return false;
      }
      if (planAddr(addr) && unsentPlan < 3) {
        ++unsentPlan;
        return true;
      }
      if (addr == A_LOAD_STATE && unsentLoad < 3) {
        ++unsentLoad;
        return true;
      }
      return false;
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(unsentPlan, 3);
    CHECK_EQ(unsentLoad, 3);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes & ss::NOTE_VERIFY_INCOMPLETE, 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), 0);
    CHECK(result.loadStateAfter != ss::LOAD_STATE_NOT_READ);
    checkPauses(station);
  }

  // A look at the charger after the client's own restart: its read of the array faults does not
  // go out three times. It is asked again within the same look, which settles it: the restart the
  // charger waited for is sent, and no other look is owed.
  {
    Station station;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.bus.busy = [](size_t index, char kind, uint16_t) { return kind == 'r' && index < 3; };
    station.programmer.startRecovery(false);
    station.drive();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes, ss::NOTE_WAS_PENDING);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
    CHECK_EQ(station.sim.resets, 1);
    CHECK(!editPending(station.sim));
    CHECK(station.bus.log.size() > 4);
    for (size_t i = 0; i <= 3 && i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[i].status, i < 3 ? ss::SSIO_NOT_SENT : ss::SSIO_OK);
    }
    checkPauses(station);
  }

  // A look whose reads never go out: it asks until its cut, says that it could not read the
  // charger, and is owed again. The next look, on a quiet line, settles it.
  {
    Station station;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.bus.busy = [](size_t, char kind, uint16_t) { return kind == 'r'; };
    station.programmer.startRecovery(false);
    station.drive();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(result.notes, ss::NOTE_NOT_ANSWERED | ss::NOTE_TIME_LIMIT);
    CHECK(result.followUp);
    CHECK_EQ(result.seen, 0);
    CHECK(station.programmer.controllerUnknown());
    CHECK(station.bus.log.size() >= 10);
    for (size_t i = 0; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'r');
      CHECK_EQ(station.bus.log[i].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_NOT_SENT);
    }
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)cutMs + 1100);
    CHECK_EQ(station.sim.resets, 0);
    checkPauses(station);
    station.bus.busy = nullptr;
    station.programmer.startRecovery(false);
    station.drive();
    CHECK_EQ(station.programmer.result().restart, ss::RESTART_DONE);
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!editPending(station.sim));
  }

  // A write's read-back that never goes out: the line stays busy for reads from the first write
  // on. The read-back is asked until the cut, the register counts as not read back, and the last
  // restart command still goes out within the time limit. The look for the restart does not go
  // out either, so the client owes the controller a look.
  {
    Station station;
    station.bus.busy = [&](size_t, char kind, uint16_t) { return kind == 'r' && station.bus.count('w') > 0; };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK(result.wroteAny);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(result.notes & ss::NOTE_TIME_LIMIT, ss::NOTE_TIME_LIMIT);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_NO_ANSWER), 1);
    CHECK_EQ(station.bus.count('w'), 1);
    const size_t first = station.bus.nth('w', 0);
    size_t readBacks = 0;
    for (size_t i = first + 1; i < station.bus.log.size() && station.bus.log[i].kind == 'r'; ++i) {
      CHECK_EQ(station.bus.log[i].addr, station.bus.log[first].addr);
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_NOT_SENT);
      ++readBacks;
    }
    CHECK(readBacks >= 10);
    // Past the cut nothing is asked again: the read-back that finds the cut there is the last.
    size_t lateReadBacks = 0;
    for (size_t i = first + 1; i <= first + readBacks; ++i) {
      lateReadBacks += station.bus.log[i].at - station.bus.log.front().at >= cutMs ? 1 : 0;
    }
    CHECK(lateReadBacks <= 1);
    CHECK_EQ(station.bus.count('c'), 2);  // the one before the writes, and the last
    CHECK_EQ(station.bus.sent('c'), 2);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(station.bus.log.back().end - station.bus.log.front().at <= (uint64_t)ss::RUN_LIMIT_MS);
    checkPauses(station);
  }
}

// ============================================================================
// After the client itself restarted during a run
// ============================================================================
static void testRecovery() {
  // The controller does not wait for anything: two fault words, the load state, no command.
  for (int before = 0; before < 2; ++before) {
    Station station;
    station.programmer.startRecovery(before == 1);
    CHECK(station.programmer.active());
    station.drive();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(!ss::outcomeIsGood(result.outcome));
    CHECK_EQ(result.restart, ss::RESTART_NOT_NEEDED);
    CHECK_EQ(result.notes, before == 1 ? (ss::NOTE_NOTHING_WRITTEN | ss::NOTE_AT_FIRST_RESTART) : 0);
    CHECK_EQ(result.planned, 0);
    CHECK_EQ(result.seen, ss::SEEN_FAULTS);
    CHECK_EQ(result.loadStateAfter, 1);
    CHECK_EQ(result.loadStateBefore, ss::LOAD_STATE_NOT_READ);
    CHECK(!result.wroteAny);
    CHECK_EQ(result.refusals, 0);
    CHECK(station.commits.empty());  // it waits for no go: there is nothing to record
    Sequence want;
    want.push_back(std::make_pair('r', A_ARRAY_FAULT));
    want.push_back(std::make_pair('r', A_LOAD_FAULT));
    want.push_back(std::make_pair('r', A_LOAD_STATE));
    checkSequence(station.bus, want);
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());
  }

  // It waits for a restart: it gets one.
  for (int which = 0; which < 3; ++which) {
    Station station;
    if (which != 1) {
      station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    }
    if (which != 0) {
      station.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    }
    station.programmer.startRecovery(false);
    station.drive();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes, ss::NOTE_WAS_PENDING);
    CHECK_EQ(result.arrayFault, which != 1 ? EDIT_ARRAY : 0);
    CHECK_EQ(result.loadFault, which != 0 ? EDIT_LOAD : 0);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.sim.resets, 1);
    CHECK(!editPending(station.sim));
    CHECK_EQ(result.loadStateAfter, 1);
    CHECK(!station.programmer.controllerUnknown());
    checkPauses(station);
    CHECK_EQ(station.bus.log.size(), 2 + 1 + 1 + 2 + 1);  // with the probe it missed while it restarted
  }

  // It waits, and the command does not work: said, and nothing to find out later.
  {
    Station station;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.sim.coils.erase(A_COIL_RESTART);
    station.programmer.startRecovery(false);
    station.drive();
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(station.programmer.result().restart, ss::RESTART_REFUSED);
    CHECK_EQ(station.programmer.result().refusals, 0);
    CHECK(!station.programmer.controllerUnknown());
    Station ignored;
    ignored.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ignored.sim.resetWorks = false;
    ignored.programmer.startRecovery(false);
    ignored.drive();
    CHECK_EQ(ignored.programmer.result().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(ignored.programmer.result().restart, ss::RESTART_NOT_DONE);
    CHECK_EQ(ignored.bus.count('c'), ss::RESTART_ATTEMPTS);
    CHECK(!ignored.programmer.controllerUnknown());
  }

  // The controller does not answer: the recovery is owed again. Its result speaks for the run
  // that was cut short, which may have written: it is no "no link", which says nothing was.
  {
    Station station;
    station.sim.powered = false;
    station.programmer.startRecovery(true);
    station.drive();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(result.notes, ss::NOTE_NOTHING_WRITTEN | ss::NOTE_AT_FIRST_RESTART | ss::NOTE_NOT_ANSWERED);
    CHECK(result.followUp);
    CHECK_EQ(result.seen, 0);
    CHECK_EQ(station.bus.log.size(), ss::READ_ATTEMPTS);
    CHECK(station.programmer.controllerUnknown());
    CHECK(!station.programmer.resume());  // a recovery is started anew, not taken up
    checkPauses(station);
    // The second word is the one that does not answer.
    Station second;
    second.sim.regs.erase(A_LOAD_FAULT);
    second.programmer.startRecovery(false);
    second.drive();
    CHECK_EQ(second.programmer.result().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(second.programmer.result().notes, ss::NOTE_NOT_ANSWERED);
    CHECK(second.programmer.result().followUp);
    CHECK_EQ(second.programmer.result().seen, 0);
    CHECK_EQ(second.bus.count('c'), 0);
    CHECK(second.programmer.controllerUnknown());
  }
  // It waits, gets the command, and does not come back: owed again as well.
  {
    Station station;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.powered = false;
      }
    };
    station.programmer.startRecovery(false);
    station.drive();
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(station.programmer.result().restart, ss::RESTART_NO_ANSWER);
    CHECK(station.programmer.controllerUnknown());
    // The next recovery finds it.
    station.bus.before = nullptr;
    station.sim.powered = true;
    station.programmer.startRecovery(false);
    station.drive();
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(station.programmer.result().restart, ss::RESTART_DONE);
    CHECK(!editPending(station.sim));
    CHECK(!station.programmer.controllerUnknown());
  }

  // A recovery after a run leaves nothing of that run in its result.
  {
    Station station;
    CHECK_EQ(station.run().outcome, ss::OUTCOME_PROGRAMMED);
    station.programmer.startRecovery(false);
    station.drive();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(result.planned, 0);
    CHECK(!result.wroteAny);
    CHECK_EQ(result.profile.absorbCv, 0);
    CHECK_EQ(result.notes, 0);
    // And a run after a recovery is a run like any other.
    station.sim.regs[A_EV_LVD] = station.sim.setVolts(12.00);
    station.sim.regs[A_V_LVD] = station.sim.volts(12.00);
    station.commits.clear();
    const ss::ProgramResult &again = station.run();
    CHECK_EQ(again.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(ss::countEntries(again, ss::ENTRY_WRITTEN), 1);
    CHECK_EQ(station.commits.size(), 2);
  }
}

// ============================================================================
// The sweeps: the quiet run, disturbed at every request in turn
// ============================================================================

// What must hold however a run went.
// Has the bus judge the settings before every request, against what the station's controller
// holds now and what the profile would leave it with.
static void watchHarm(Station &station, const ss::Profile &profile) {
  std::map<uint16_t, uint16_t> after = station.sim.regs;
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    after[kPlanAddrs[i]] = wantedWord(station.sim, kPlanAddrs[i], profile);
  }
  station.bus.harmBefore = harmOf(station.sim.regs);
  station.bus.harmAfter = harmOf(after);
  station.bus.watchHarm = true;
}

static void checkLeftSafe(const Station &station, const SimSunSaver &fresh, const ss::Profile &profile, const char *what,
                          size_t at) {
  const ss::ProgramResult &result = station.programmer.result();
  CHECK_MSG(station.bus.disorder == 0, "%s at request %u: the settings were out of order at some moment", what,
            (unsigned)at);
  if (station.bus.watchHarm) {
    CHECK_MSG(station.bus.harmful == 0, "%s at request %u: at some moment %s", what, (unsigned)at,
              station.bus.firstHarm.c_str());
    const std::string left = harmBeyond(harmOf(station.sim.regs), station.bus.harmBefore, station.bus.harmAfter);
    CHECK_MSG(left.empty(), "%s at request %u: left so that %s", what, (unsigned)at, left.c_str());
  }
  CHECK_MSG(onlyPlanChanged(station.sim, fresh), "%s at request %u: a register outside the plan changed", what,
            (unsigned)at);
  CHECK_MSG(beforeOrTarget(station.sim, fresh, profile), "%s at request %u: a register holds a third word", what,
            (unsigned)at);
  // What the result says about a register is what the controller holds.
  for (uint8_t i = 0; i < result.planned; ++i) {
    const ss::PlanEntry &entry = result.entries[i];
    const uint16_t now = reg(station.sim, ss::item(entry.item).addr);
    if (entry.status == ss::ENTRY_WRITTEN || entry.status == ss::ENTRY_UNCHANGED) {
      CHECK_MSG(now == entry.target, "%s at request %u: %s is reported as %s and holds 0x%04X", what, (unsigned)at,
                ss::item(entry.item).name, ss::entryStatusName(entry.status), now);
    } else if (entry.status == ss::ENTRY_PENDING || entry.status == ss::ENTRY_NOT_TAKEN ||
               entry.status == ss::ENTRY_REFUSED) {
      CHECK_MSG(now == entry.before, "%s at request %u: %s is reported as %s and holds 0x%04X", what, (unsigned)at,
                ss::item(entry.item).name, ss::entryStatusName(entry.status), now);
    }
  }
  if (ss::outcomeIsGood(result.outcome)) {
    CHECK_MSG(holdsProfile(station.sim, profile) && !editPending(station.sim), "%s at request %u: reported as %s", what,
              (unsigned)at, ss::outcomeName(result.outcome));
  }
  if (!result.wroteAny) {
    CHECK_MSG(station.bus.count('w') == 0, "%s at request %u: wrote, and says it did not", what, (unsigned)at);
  }
  // Not left waiting for a restart without the run knowing that something is open.
  if (editPending(station.sim)) {
    CHECK_MSG(station.programmer.controllerUnknown() || result.restart == ss::RESTART_REFUSED ||
                  result.restart == ss::RESTART_NOT_DONE,
              "%s at request %u: the controller waits for a restart and the run ended as %s", what, (unsigned)at,
              ss::outcomeName(result.outcome));
  }
}

// In each sweep the bus also judges the settings before every request (watchHarm()): at no
// moment does a factory-default controller asked for the recommended values charge above the
// higher of what it charged to before and what it is to charge to after, at any battery
// temperature, or disconnect the load below the lower of the two LVDs.
static void testSweeps() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  const size_t length = quietRun().size();

  // One frame lost or damaged, at any request. Among the run's first reads, a request that gets
  // no reply for it ends the run there, with nothing sent that changes the controller, and the
  // run asked for again ends as programmed. From the first restart command on, the run still
  // ends as programmed.
  {
    long endedAtARead = 0;
    const struct {
      SimSunSaver::Fault fault;
      const char *name;
    } kinds[] = {{SimSunSaver::FAULT_NO_REPLY, "a lost request"},
                 {SimSunSaver::FAULT_LOST_REPLY, "a lost reply"},
                 {SimSunSaver::FAULT_BAD_CRC, "a damaged reply"},
                 {SimSunSaver::FAULT_TRUNCATE, "a reply cut short"},
                 {SimSunSaver::FAULT_WRONG_SLAVE, "another slave's reply"},
                 {SimSunSaver::FAULT_WRONG_FUNCTION, "a reply for another function"},
                 {SimSunSaver::FAULT_EXTRA_REGISTER, "a reply that is too long"},
                 {SimSunSaver::FAULT_WRONG_ECHO, "a wrong echo"},
                 {SimSunSaver::FAULT_GARBAGE, "noise for a reply"}};
    for (size_t k = 0; k < sizeof(kinds) / sizeof(kinds[0]); ++k) {
      for (size_t at = 0; at < length; ++at) {
        Station station;
        watchHarm(station, profile);
        failAt(station, at, kinds[k].fault);
        const ss::ProgramResult &result = station.run();
        if (at < ss::ITEM_COUNT && at < station.bus.log.size() && station.bus.log[at].status == ss::SSIO_NO_REPLY) {
          ++endedAtARead;
          CHECK_MSG(result.outcome == ss::OUTCOME_NO_LINK, "%s at request %u: the run ended as %s", kinds[k].name,
                    (unsigned)at, ss::outcomeName(result.outcome));
          CHECK_MSG(station.bus.log.size() == at + 1, "%s at request %u: %u requests", kinds[k].name, (unsigned)at,
                    (unsigned)station.bus.log.size());
          CHECK_EQ(result.refusals, 0);
          CHECK_EQ(result.planned, 0);
          checkNothingSent(station, fresh);
          checkLeftSafe(station, fresh, profile, kinds[k].name, at);
          checkPauses(station);
          const ss::ProgramResult &again = station.run();
          CHECK_MSG(again.outcome == ss::OUTCOME_PROGRAMMED, "%s at request %u: asked for again, the run ended as %s",
                    kinds[k].name, (unsigned)at, ss::outcomeName(again.outcome));
          checkLeftSafe(station, fresh, profile, kinds[k].name, at);
          continue;
        }
        CHECK_MSG(result.outcome == ss::OUTCOME_PROGRAMMED, "%s at request %u: the run ended as %s", kinds[k].name,
                  (unsigned)at, ss::outcomeName(result.outcome));
        CHECK_MSG(result.restart == ss::RESTART_DONE && !editPending(station.sim), "%s at request %u: restart %u",
                  kinds[k].name, (unsigned)at, (unsigned)result.restart);
        CHECK_MSG(ss::countEntries(result, ss::ENTRY_WRITTEN) == 15, "%s at request %u", kinds[k].name, (unsigned)at);
        CHECK(!station.programmer.controllerUnknown());
        checkLeftSafe(station, fresh, profile, kinds[k].name, at);
        checkPauses(station);
      }
    }
    // Every kind but the wrong echo, which only an acknowledgement can carry, at every first read.
    CHECK_EQ(endedAtARead, (long)(sizeof(kinds) / sizeof(kinds[0]) - 1) * ss::ITEM_COUNT);
  }

  // Two requests lost in a row. The run may end in several ways, and in none of them is the
  // controller left in a worse state, or waiting.
  {
    long outcomes[ss::OUTCOME_LAST + 1] = {0};
    for (size_t at = 0; at < length; ++at) {
      Station station;
      watchHarm(station, profile);
      failAt(station, at, SimSunSaver::FAULT_NO_REPLY, 2);
      station.run();
      if (station.programmer.controllerUnknown()) {
        CHECK_MSG(station.programmer.resume(), "two lost requests at %u: not taken up again", (unsigned)at);
        station.drive();
      }
      const ss::ProgramResult &result = station.programmer.result();
      CHECK(result.outcome <= ss::OUTCOME_LAST);
      ++outcomes[result.outcome <= ss::OUTCOME_LAST ? result.outcome : 0];
      CHECK_MSG(!editPending(station.sim), "two lost requests at %u: the controller still waits for a restart", (unsigned)at);
      CHECK(!station.programmer.controllerUnknown());
      checkLeftSafe(station, fresh, profile, "two lost requests", at);
      checkPauses(station);
    }
    CHECK_EQ(outcomes[ss::OUTCOME_NONE], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_UNCHANGED], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_INTERRUPTED], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_VERIFY_FAILED], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_RESTART_FAILED], 0);  // taken up again, it ends as programmed
    // One of the run's first reads silent: no link, at the first silence. A register silent
    // twice after its write: stopped. The fault word silent twice after the first restart: no
    // link. A register silent twice in the last reading: unverified. Everywhere else the run
    // ends as programmed, and no register is refused for its silence.
    CHECK_EQ(outcomes[ss::OUTCOME_REFUSED], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_STOPPED], 15);
    CHECK_EQ(outcomes[ss::OUTCOME_NO_LINK], ss::ITEM_COUNT + 1);
    CHECK_EQ(outcomes[ss::OUTCOME_UNVERIFIED], ss::PLAN_ENTRIES);
    CHECK_EQ(outcomes[ss::OUTCOME_PROGRAMMED], (long)length - ss::ITEM_COUNT - 16 - ss::PLAN_ENTRIES);
  }

  // The controller loses its power at any request, for good as far as the run can tell. When it
  // is back, a run that wrote is taken up again, and the controller is restarted if it waits.
  for (size_t at = 0; at < length; ++at) {
    Station station;
    watchHarm(station, profile);
    station.bus.before = [&station, at](size_t index, char, uint16_t) {
      if (index >= at) {
        station.sim.powered = false;
      }
    };
    station.run();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_MSG(result.outcome != ss::OUTCOME_UNCHANGED && result.outcome != ss::OUTCOME_NONE, "power lost at %u", (unsigned)at);
    checkPauses(station);
    const bool owed = station.programmer.controllerUnknown();
    if (owed) {
      // Still without power: the look is owed again.
      CHECK(station.programmer.resume());
      station.drive();
      CHECK_MSG(station.programmer.controllerUnknown(), "power lost at %u: gave up on the controller", (unsigned)at);
    }
    station.bus.before = nullptr;
    station.sim.powered = true;
    if (editPending(station.sim)) {
      CHECK_MSG(owed, "power lost at %u: the controller waits for a restart and the run does not know", (unsigned)at);
    }
    if (owed) {
      CHECK(station.programmer.resume());
      station.drive();
    }
    CHECK_MSG(!editPending(station.sim), "power lost at %u: the controller still waits for a restart", (unsigned)at);
    CHECK_MSG(!station.programmer.controllerUnknown(), "power lost at %u: still not known", (unsigned)at);
    if (owed) {
      CHECK_MSG(result.restart == ss::RESTART_DONE, "power lost at %u: restart %u after it was taken up", (unsigned)at,
                (unsigned)result.restart);
      CHECK_EQ(result.notes & ss::NOTE_VERIFY_INCOMPLETE, 0);
    }
    checkLeftSafe(station, fresh, profile, "power lost", at);
  }

  // The client itself is gone at any request, and the client that starts afterwards runs a
  // recovery: whatever the first one had done, the controller does not stay waiting.
  for (size_t at = 0; at <= length; ++at) {
    Station station;
    watchHarm(station, profile);
    station.budget = 1;
    station.programmer.start(profile, true);
    // Driven by hand, so that it can be dropped after exactly `at` requests.
    for (unsigned guard = 0; guard < 4000 && station.bus.log.size() < at; ++guard) {
      const bool ended = station.programmer.step(station.bus, 1);
      if (station.programmer.awaiting() != ss::COMMIT_NONE) {
        station.programmer.go();
        continue;
      }
      if (ended) {
        break;
      }
      const uint32_t wait = station.programmer.pauseMs() > 250 ? station.programmer.pauseMs() : 250;
      station.sim.advance(wait);
    }
    const size_t wrote = station.bus.count('w');
    station.sim.advance(20000);  // the client restarts
    station.programmer = ss::Programmer();
    CHECK(!station.programmer.active());
    station.programmer.startRecovery(wrote == 0);
    station.drive();
    const ss::ProgramResult &result = station.programmer.result();
    CHECK_MSG(result.outcome == ss::OUTCOME_INTERRUPTED, "client gone at %u: the recovery ended as %s", (unsigned)at,
              ss::outcomeName(result.outcome));
    CHECK_MSG(!editPending(station.sim), "client gone at %u: the controller still waits for a restart", (unsigned)at);
    CHECK_MSG((result.restart == ss::RESTART_DONE) == ((result.notes & ss::NOTE_WAS_PENDING) != 0), "client gone at %u",
              (unsigned)at);
    CHECK_EQ(station.bus.count('w'), wrote);  // a recovery writes nothing
    CHECK(!station.programmer.controllerUnknown());
    CHECK_MSG(station.bus.disorder == 0, "client gone at %u: out of order", (unsigned)at);
    CHECK_MSG(onlyPlanChanged(station.sim, fresh) && beforeOrTarget(station.sim, fresh, profile), "client gone at %u",
              (unsigned)at);
    CHECK_MSG(station.bus.harmful == 0, "client gone at %u: at some moment %s", (unsigned)at,
              station.bus.firstHarm.c_str());
    CHECK_MSG(harmBeyond(harmOf(station.sim.regs), station.bus.harmBefore, station.bus.harmAfter).empty(),
              "client gone at %u: left worse for the battery", (unsigned)at);
  }
}

// ============================================================================
// Replies that come late
// ============================================================================
// A Modbus reply does not say which register it answers. One that comes after its request was
// given up is taken for the answer to the request that waits then, and that request's own reply
// for the answer to the next: the client's port cannot tell them apart (TestBus::lateBy is such
// a port). So a run ends, with nothing written, at the first of its first reads that gets no
// reply. From its first restart command on it pauses after the first answer that follows a
// request without one, and takes no value from that answer when it may tell nothing of the
// register asked for as it is now. Station::drive() checks the pause and the second request in
// every run of this suite.

// The reply to the request at `at` reaches the client `ms` after the request went out.
static void lateAt(Station &station, size_t at, uint32_t ms) {
  station.bus.lateBy = [at, ms](size_t index, char, uint16_t) { return index == at ? ms : 0u; };
}

// No read gave the run the word of another register: wherever the bus handed one out, the run
// asked for that register again, and went by the second answer.
static void checkNoWordTaken(const Station &station, size_t at, uint32_t lateMs) {
  for (size_t i = 0; i < station.bus.misread.size(); ++i) {
    const size_t index = station.bus.misread[i];
    const bool again = index + 1 < station.bus.log.size() && station.bus.log[index + 1].kind == 'r' &&
                       station.bus.log[index + 1].addr == station.bus.log[index].addr &&
                       station.bus.log[index + 1].at - station.bus.log[index].end >= ss::SETTLE_MS;
    CHECK_MSG(again,
              "a reply %u ms late at request %u: request %u took the word of another register, and the run did not "
              "ask again after a pause",
              (unsigned)lateMs, (unsigned)at, (unsigned)index);
  }
}

static void testLateReplies() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  const Sequence quiet = quietRun();
  const uint32_t timeout = 1000;  // of a Station's bus
  {
    Station station;
    CHECK_EQ(station.master.responseTimeoutMs, timeout);
    CHECK_EQ(ss::SETTLE_MS, 500);
    CHECK(station.bus.promptMs < ss::SETTLE_MS);  // what the line still owes comes within the pause
  }

  // The case of the review. A controller with a load fault, which a run refuses, and its load
  // state at 0 (START). The read just before the load fault's, of the load state, is answered
  // late: into the second request that a reading of the settings makes for a register. That
  // request would take the late reply, and the read of the load fault the reply to that request,
  // the load state's word for the load fault's: the fault would be gone from what the run
  // decides by. The run makes no second request. It ends at the read that got no reply, and
  // nothing is sent that changes the controller.
  {
    Station station;
    station.sim.regs[A_LOAD_FAULT] = 0x0001;
    station.sim.regs[A_LOAD_STATE] = 0;
    size_t loadState = 0;
    while (loadState + 1 < ss::ITEM_COUNT && ss::item((uint8_t)loadState).addr != A_LOAD_STATE) {
      ++loadState;
    }
    CHECK_EQ(ss::item((uint8_t)(loadState + 1)).addr, A_LOAD_FAULT);  // a reading asks them in this order
    CHECK_EQ(reg(station.sim, A_LOAD_STATE) & (uint16_t)~EDIT_LOAD, 0);  // as a load fault, it would be none
    lateAt(station, loadState, 2 * timeout + 300);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.refusals, 0);
    CHECK_EQ(result.planned, 0);
    CHECK_EQ(station.bus.log.size(), loadState + 1);
    CHECK_EQ(station.bus.log.back().status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.count('r', A_LOAD_STATE), 1);
    CHECK(station.bus.strayed.empty());
    checkNothingSent(station, fresh);
    checkPauses(station);
    // Asked for again on a line that owes nothing, the run reads the fault, and refuses.
    station.sim.advance(10 * timeout);
    const ss::ProgramResult &again = station.run();
    CHECK_EQ(again.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(again.refusals, ss::REFUSE_FAULT);
    CHECK_EQ(again.loadFault, 0x0001);
    CHECK(station.bus.strayed.empty());
    checkNothingSent(station, fresh);
  }

  // A late reply at every request of a quiet run, from just past the timeout to nine times as
  // late: into the rest after its request, into the second request for its register, into the
  // request after that one, and later still. Among the first reads the run ends at that
  // request, whenever its reply comes. After them no read gives the run the word of another
  // register, the result says nothing of a register that the controller does not hold, and the
  // controller is left neither in a worse state nor waiting. A reply that comes before both
  // requests for its register are over costs the run nothing but time: it ends as programmed.
  {
    long outcomes[ss::OUTCOME_LAST + 1] = {0};
    long strayed = 0;
    long misread = 0;
    long settles = 0;
    long askedAgain = 0;
    for (uint32_t late = timeout + 100; late <= 9 * timeout + 100; late += 800) {
      for (size_t at = 0; at < quiet.size(); ++at) {
        Station station;
        watchHarm(station, profile);
        lateAt(station, at, late);
        station.run();
        if (at < ss::ITEM_COUNT) {
          const ss::ProgramResult &result = station.programmer.result();
          CHECK_MSG(result.outcome == ss::OUTCOME_NO_LINK, "a reply %u ms late at request %u: the run ended as %s",
                    (unsigned)late, (unsigned)at, ss::outcomeName(result.outcome));
          CHECK_MSG(station.bus.log.size() == at + 1, "a reply %u ms late at request %u: %u requests", (unsigned)late,
                    (unsigned)at, (unsigned)station.bus.log.size());
          CHECK(station.bus.strayed.empty());
          checkNothingSent(station, fresh);
          checkPauses(station);
          continue;
        }
        if (station.programmer.controllerUnknown()) {
          // The client takes such a run up again ten minutes later (DUTY_RETRY_MS), and only on
          // a line that owes nothing as far as it can tell (Line).
          station.sim.advance(10 * timeout);
          CHECK_MSG(station.programmer.resume(), "a reply %u ms late at request %u: not taken up again", (unsigned)late,
                    (unsigned)at);
          station.drive();
        }
        const ss::ProgramResult &result = station.programmer.result();
        CHECK(result.outcome <= ss::OUTCOME_LAST);
        ++outcomes[result.outcome <= ss::OUTCOME_LAST ? result.outcome : 0];
        strayed += (long)station.bus.strayed.size();
        misread += (long)station.bus.misread.size();
        settles += station.settles;
        askedAgain += station.askedAgain;
        checkNoWordTaken(station, at, late);
        CHECK_MSG(ss::countEntries(result, ss::ENTRY_LOST) == 0 && ss::countEntries(result, ss::ENTRY_ALTERED) == 0,
                  "a reply %u ms late at request %u: a register is reported as changed", (unsigned)late, (unsigned)at);
        CHECK_MSG((result.notes & ss::NOTE_TIME_LIMIT) == 0, "a reply %u ms late at request %u: the time limit",
                  (unsigned)late, (unsigned)at);
        CHECK_MSG(!editPending(station.sim), "a reply %u ms late at request %u: the controller still waits for a restart",
                  (unsigned)late, (unsigned)at);
        CHECK(!station.programmer.controllerUnknown());
        if (late < 3 * timeout) {
          CHECK_MSG(result.outcome == ss::OUTCOME_PROGRAMMED, "a reply %u ms late at request %u: the run ended as %s",
                    (unsigned)late, (unsigned)at, ss::outcomeName(result.outcome));
        }
        checkLeftSafe(station, fresh, profile, "a late reply", at);
        checkPauses(station);
      }
    }
    CHECK_EQ(outcomes[ss::OUTCOME_NONE], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_UNCHANGED], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_REFUSED], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_INTERRUPTED], 0);
    CHECK_EQ(outcomes[ss::OUTCOME_VERIFY_FAILED], 0);  // no late reply makes a register look lost
    CHECK_EQ(outcomes[ss::OUTCOME_RESTART_FAILED], 0);
    // Later than both requests for its register: the fault word after the first restart leaves
    // the run without a link, a register that was written or read back stops the run, one of the
    // last reading leaves it unverified, at each of the eight delays from 3.5 s on. (A reply 3.5 s
    // late to a write comes in the rest before the second request for its register, and costs
    // nothing.)
    const long laterDelays = 8;
    CHECK_EQ(outcomes[ss::OUTCOME_NO_LINK], laterDelays);
    CHECK_EQ(outcomes[ss::OUTCOME_STOPPED], 15 * (2 * laterDelays - 1));
    CHECK_EQ(outcomes[ss::OUTCOME_UNVERIFIED], ss::PLAN_ENTRIES * laterDelays);
    CHECK_EQ(outcomes[ss::OUTCOME_PROGRAMMED],
             11 * (long)(quiet.size() - ss::ITEM_COUNT) - laterDelays * (1 + ss::PLAN_ENTRIES) - 15 * (2 * laterDelays - 1));
    // The sweep reaches what it is about: requests that took a reply to another request for
    // their own, reads among them that were handed the word of another register, pauses, and
    // second requests.
    CHECK_EQ(strayed, 150);
    CHECK_EQ(misread, 102);
    CHECK_EQ(settles, 1850);
    CHECK_EQ(askedAgain, 387);
  }

  // A register of the last reading whose two requests both go unanswered, and whose reply comes
  // into the first request for the register after it. The HVD's word is no word of the HVR: the
  // run takes nothing from that answer, pauses, asks for the HVR again, and finds what it wrote.
  // The HVD stays unread, which is all that is wrong with the result.
  {
    const size_t at = quiet.size() - 1 - ss::PLAN_ENTRIES + 2;
    CHECK(quiet[at] == std::make_pair('r', A_EV_HVD));
    CHECK(quiet[at + 1] == std::make_pair('r', A_EV_HVR));
    CHECK(wantedWord(fresh, A_EV_HVD, profile) != wantedWord(fresh, A_EV_HVR, profile));
    Station station;
    lateAt(station, at, 4 * timeout + 300);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_UNREAD);
    CHECK_EQ(statusOf(result, A_EV_HVR), ss::ENTRY_WRITTEN);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), 1);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 14);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_LOST), 0);
    const ss::PlanEntry *hvr = entryFor(result, A_EV_HVR);
    CHECK(hvr != nullptr && hvr->found == hvr->target);
    // The HVD twice without a reply, then the HVR twice: the first answer was the HVD's word.
    CHECK_EQ(station.bus.log.size(), quiet.size() + 2);
    CHECK_EQ(station.bus.log[at].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[at + 1].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[at + 1].addr, A_EV_HVD);
    CHECK_EQ(station.bus.log[at + 2].addr, A_EV_HVR);
    CHECK_EQ(station.bus.log[at + 2].status, ss::SSIO_OK);
    CHECK_EQ(station.bus.log[at + 3].addr, A_EV_HVR);
    CHECK_EQ(station.bus.log[at + 3].status, ss::SSIO_OK);
    CHECK(station.bus.log[at + 3].at - station.bus.log[at + 2].end >= ss::SETTLE_MS);
    CHECK_EQ(station.bus.misread.size(), 1);
    CHECK(!station.bus.misread.empty() && station.bus.misread[0] == at + 2);
    CHECK_EQ(station.bus.strayed.size(), 1);  // the replies behind it came in the pause, and were dropped
    CHECK_EQ(station.askedAgain, 1);
    CHECK(holdsProfile(station.sim, profile));
  }

  // The array fault word read while the controller waited for its restart, with the pending edit
  // in it, goes unanswered twice, and so does the restart command after it: its acknowledgement
  // waits behind those replies. The controller restarts. The first request that looks for it
  // goes unanswered as well, and the second gets the old reply: the word of the right register,
  // as it was before the restart. Taken for the word as it is now, it would say that the
  // controller still waits, and the command would go out a second time. The run takes nothing
  // from it, asks again, and finds the restart done.
  {
    const size_t secondCommand = (size_t)(std::find(quiet.begin() + ss::ITEM_COUNT + 1, quiet.end(),
                                                    std::make_pair('c', A_COIL_RESTART)) -
                                          quiet.begin());
    const size_t at = secondCommand - 2;
    CHECK(quiet[at] == std::make_pair('r', A_ARRAY_FAULT));
    Station station;
    lateAt(station, at, 8 * timeout + 300);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(!station.programmer.controllerUnknown());
    // What went out from there: the word twice, the command, and three requests that look for
    // the controller, of which the second was answered with the old reply.
    CHECK_EQ(station.bus.log[at + 1].addr, A_ARRAY_FAULT);
    CHECK_EQ(station.bus.log[at + 1].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[at + 2].kind, 'c');
    CHECK_EQ(station.bus.log[at + 2].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[at + 3].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[at + 4].status, ss::SSIO_OK);
    for (size_t i = at + 3; i <= at + 5; ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'r');
      CHECK_EQ(station.bus.log[i].addr, A_ARRAY_FAULT);
    }
    CHECK_EQ(station.bus.log[at + 6].addr, A_LOAD_FAULT);
    CHECK_EQ(station.bus.strayed.size(), 1);
    CHECK(!station.bus.strayed.empty() && station.bus.strayed[0] == at + 4);
    CHECK(station.bus.misread.empty());  // the same register's word, from before the restart
    CHECK_EQ(station.askedAgain, 1);
    CHECK(holdsProfile(station.sim, profile));
    CHECK(!editPending(station.sim));
  }

  // The pause falls on a commit point. After the first restart the load fault word is answered
  // late, into its second request: with that answer the restart has shown, and the run waits
  // for go(). The pause comes with the step after it, before the first write.
  {
    const size_t at = ss::ITEM_COUNT + 3;
    CHECK(quiet[at] == std::make_pair('r', A_LOAD_FAULT));
    CHECK_EQ(quiet[at + 1].first, 'w');
    Station station;
    lateAt(station, at, 2 * timeout + 300);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.log.size(), quiet.size() + 1);
    CHECK_EQ(station.bus.log[at].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[at + 1].addr, A_LOAD_FAULT);
    CHECK_EQ(station.bus.log[at + 1].status, ss::SSIO_OK);
    CHECK_EQ(station.bus.log[at + 2].kind, 'w');
    CHECK_EQ(station.bus.log[at + 2].status, ss::SSIO_OK);
    CHECK(station.bus.log[at + 2].at - station.bus.log[at + 1].end >= ss::SETTLE_MS);
    CHECK_EQ(station.commits.size(), 2);
    CHECK_EQ(station.bus.strayed.size(), 1);
    CHECK(station.bus.misread.empty());
    CHECK_EQ(station.askedAgain, 0);
  }

  // Past its cut a run does not pause after such an answer: it takes the shortest way to its
  // end. A timeout of 4 s, and the client held up just before the last restart command, whose
  // acknowledgement is lost. The controller restarts, and answers the request that looks for
  // it: the first answer since the command, past the cut. The read of the load fault word
  // follows at once.
  {
    Station station;
    station.master.responseTimeoutMs = 4000;
    const uint32_t cutMs = ss::runCutMs(4000, ss::modbusRequestLimitMs(4000));
    uint64_t began = 0;
    bool held = false;
    station.bus.before = [&](size_t index, char kind, uint16_t) {
      if (index == 0) {
        began = station.sim.elapsedMs();
      }
      if (kind == 'c' && station.bus.count('w') > 0 && !held) {
        held = true;
        const uint64_t elapsed = station.sim.elapsedMs() - began;
        CHECK(elapsed < cutMs);
        station.sim.advance((uint32_t)(cutMs - elapsed) + 1000);  // the command goes out past the cut
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK(held);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);  // no time for the last reading
    const size_t command = station.bus.nth('c', 1);
    CHECK_EQ(station.bus.log.size(), command + 3);
    CHECK_EQ(station.bus.log[command].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[command + 1].addr, A_ARRAY_FAULT);
    CHECK_EQ(station.bus.log[command + 1].status, ss::SSIO_OK);
    CHECK_EQ(station.bus.log[command + 2].addr, A_LOAD_FAULT);
    CHECK_EQ(station.bus.log[command + 2].status, ss::SSIO_OK);
    CHECK(station.bus.log[command + 2].at - station.bus.log[command + 1].end < ss::SETTLE_MS);
    CHECK_EQ(station.settles, 1);  // the one of the first restart, before the cut
    CHECK(!editPending(station.sim));
    checkPauses(station);
  }

  // Past the cut a doubtful answer to a request that looks for the controller settles nothing.
  // A timeout of 3 s. The array fault word read while the controller waited for its restart goes
  // unanswered twice. The client is held up before the restart command, which goes out past the
  // cut and gets no reply either: its acknowledgement waits behind the two replies. The first
  // of those comes into the one request that looks for the controller: the right register's
  // word, as it was before the restart. Before the cut the run would ask again. Past it, the
  // answer is taken for nothing, neither for the word as it is now nor for a sign of a restart:
  // the restart stays unconfirmed, the last reading is left out, and a look is owed, which
  // finds the controller restarted.
  {
    const uint32_t wide = 3000;
    const size_t secondCommand = (size_t)(std::find(quiet.begin() + ss::ITEM_COUNT + 1, quiet.end(),
                                                    std::make_pair('c', A_COIL_RESTART)) -
                                          quiet.begin());
    const size_t at = secondCommand - 2;
    CHECK(quiet[at] == std::make_pair('r', A_ARRAY_FAULT));
    Station station;
    station.master.responseTimeoutMs = wide;
    const uint32_t cutMs = ss::runCutMs(wide, ss::modbusRequestLimitMs(wide));
    uint64_t began = 0;
    bool held = false;
    station.bus.before = [&](size_t index, char kind, uint16_t) {
      if (index == 0) {
        began = station.sim.elapsedMs();
      }
      if (kind == 'c' && station.bus.count('w') > 0 && !held) {
        held = true;
        const uint64_t elapsed = station.sim.elapsedMs() - began;
        CHECK(elapsed < cutMs);
        if (elapsed < cutMs) {
          station.sim.advance((uint32_t)(cutMs - elapsed) + 1000);  // the command goes out past the cut
        }
      }
    };
    // The command goes out a second past the cut, and the request that looks for the controller
    // two timeouts after it: the old reply comes 300 ms into that one.
    station.bus.lateBy = [&](size_t index, char, uint16_t) {
      return index == at ? (uint32_t)(began + cutMs + 1000 + 2 * wide + 300 - station.sim.elapsedMs()) : 0u;
    };
    const ss::ProgramResult &result = station.run();
    CHECK(held);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.bus.log.size(), at + 4);
    if (station.bus.log.size() == at + 4) {
      CHECK_EQ(station.bus.log[at].status, ss::SSIO_NO_REPLY);
      CHECK_EQ(station.bus.log[at + 1].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[at + 1].status, ss::SSIO_NO_REPLY);
      CHECK_EQ(station.bus.log[at + 2].kind, 'c');
      CHECK_EQ(station.bus.log[at + 2].status, ss::SSIO_NO_REPLY);
      CHECK(station.bus.log[at + 2].at - began > cutMs);
      CHECK_EQ(station.bus.log[at + 3].kind, 'r');
      CHECK_EQ(station.bus.log[at + 3].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[at + 3].status, ss::SSIO_OK);
    }
    CHECK_EQ(station.bus.strayed.size(), 1);
    CHECK(!station.bus.strayed.empty() && station.bus.strayed[0] == at + 3);
    CHECK(station.bus.misread.empty());  // the same register's word, from before the restart
    CHECK_EQ(station.sim.resets, 2);     // the controller took the command
    CHECK(!editPending(station.sim));
    checkPauses(station);
    station.bus.before = nullptr;
    station.sim.advance(10 * wide);
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(station.bus.count('c'), 2);  // the look sends no command: the controller no longer waits
    CHECK(!station.programmer.controllerUnknown());
    CHECK(holdsProfile(station.sim, profile));
  }

  // What a run keeps of the requests that went without a reply ends with the first answer. The
  // run of the HVD and the HVR above once more, and after it the reply to the first request for
  // the register that follows the HVR is lost. That register is asked once more, as any is, and
  // the answer is its own: since the last answer nothing but this register went unanswered. It
  // is taken, with no third request.
  {
    const size_t at = quiet.size() - 1 - ss::PLAN_ENTRIES + 2;
    const uint16_t next = quiet[at + 2].second;
    CHECK(quiet[at + 2].first == 'r' && next != A_EV_HVR && next != A_EV_HVD);
    Station station;
    lateAt(station, at, 4 * timeout + 300);
    station.bus.before = [&station, at](size_t index, char, uint16_t) {
      if (index == at + 4) {
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(station.bus.log.size(), quiet.size() + 3);
    if (station.bus.log.size() == quiet.size() + 3) {
      CHECK_EQ(station.bus.log[at + 3].addr, A_EV_HVR);
      CHECK_EQ(station.bus.log[at + 3].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[at + 4].addr, next);
      CHECK_EQ(station.bus.log[at + 4].status, ss::SSIO_NO_REPLY);
      CHECK_EQ(station.bus.log[at + 5].addr, next);
      CHECK_EQ(station.bus.log[at + 5].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[at + 6].addr, quiet[at + 3].second);
      CHECK(station.bus.log[at + 6].at - station.bus.log[at + 5].end >= ss::SETTLE_MS);
    }
    const ss::PlanEntry *entry = entryFor(result, next);
    CHECK(entry != nullptr && entry->found == entry->target && entry->status != ss::ENTRY_UNREAD);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), 1);  // the HVD
    CHECK_EQ(station.askedAgain, 1);                          // the HVR, and no register after it
    CHECK(holdsProfile(station.sim, profile));
  }

  // A doubtful answer is no try. The HVR's first answer was the HVD's word, and the reply to the
  // request that asks for it once more is lost: it is asked a third time, as a register that
  // has had one request without a reply, and that answer is its own.
  {
    const size_t at = quiet.size() - 1 - ss::PLAN_ENTRIES + 2;
    Station station;
    lateAt(station, at, 4 * timeout + 300);
    station.bus.before = [&station, at](size_t index, char, uint16_t) {
      if (index == at + 3) {
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(station.bus.log.size(), quiet.size() + 3);
    if (station.bus.log.size() == quiet.size() + 3) {
      CHECK_EQ(station.bus.log[at + 2].addr, A_EV_HVR);
      CHECK_EQ(station.bus.log[at + 2].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[at + 3].addr, A_EV_HVR);
      CHECK_EQ(station.bus.log[at + 3].status, ss::SSIO_NO_REPLY);
      CHECK_EQ(station.bus.log[at + 4].addr, A_EV_HVR);
      CHECK_EQ(station.bus.log[at + 4].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[at + 5].addr, quiet[at + 2].second);
    }
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_UNREAD);
    CHECK_EQ(statusOf(result, A_EV_HVR), ss::ENTRY_WRITTEN);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), 1);
    CHECK_EQ(station.bus.misread.size(), 1);
    CHECK_EQ(station.askedAgain, 1);
  }
  // And it takes no try away. Here the HVD's reply comes later still, into the second request
  // for the HVR, whose first went unanswered too. The HVR is asked again, that reply is lost,
  // and it is asked once more: two tries after the doubtful answer, as before it.
  {
    const size_t at = quiet.size() - 1 - ss::PLAN_ENTRIES + 2;
    Station station;
    lateAt(station, at, 6 * timeout + 300);
    station.bus.before = [&station, at](size_t index, char, uint16_t) {
      if (index == at + 4) {
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(station.bus.log.size(), quiet.size() + 4);
    if (station.bus.log.size() == quiet.size() + 4) {
      CHECK_EQ(station.bus.log[at + 1].addr, A_EV_HVD);
      CHECK_EQ(station.bus.log[at + 1].status, ss::SSIO_NO_REPLY);
      for (size_t i = at + 2; i <= at + 5; ++i) {
        CHECK_EQ(station.bus.log[i].addr, A_EV_HVR);
        CHECK_EQ(station.bus.log[i].status, i % 2 == (at + 2) % 2 ? ss::SSIO_NO_REPLY : ss::SSIO_OK);
      }
      CHECK_EQ(station.bus.log[at + 6].addr, quiet[at + 2].second);
    }
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_UNREAD);
    CHECK_EQ(statusOf(result, A_EV_HVR), ss::ENTRY_WRITTEN);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), 1);
    CHECK_EQ(station.bus.misread.size(), 1);
    CHECK(!station.bus.misread.empty() && station.bus.misread[0] == at + 3);
    CHECK_EQ(station.askedAgain, 1);
    CHECK(holdsProfile(station.sim, profile));
  }

  // A controller that comes back answers for itself. It stays away for two of the requests that
  // look for it after each restart command, and answers the third: the array fault word, to
  // that request or to one of the two before it, which asked for the same word after the same
  // command. That answer is taken, and the load fault word follows after the pause.
  {
    Station station;
    station.sim.resetDownMs = 4000;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.log.size(), quiet.size() + 2);
    CHECK_EQ(station.bus.count('c'), 2);
    for (size_t n = 0; n < 2; ++n) {
      const size_t command = station.bus.nth('c', n);
      if (command + 4 >= station.bus.log.size()) {
        CHECK(false);
        continue;
      }
      CHECK_EQ(station.bus.log[command].status, ss::SSIO_OK);
      for (size_t i = command + 1; i <= command + 3; ++i) {
        CHECK_EQ(station.bus.log[i].addr, A_ARRAY_FAULT);
        CHECK_EQ(station.bus.log[i].status, i < command + 3 ? ss::SSIO_NO_REPLY : ss::SSIO_OK);
      }
      CHECK_EQ(station.bus.log[command + 4].addr, A_LOAD_FAULT);
      CHECK(station.bus.log[command + 4].at - station.bus.log[command + 3].end >= ss::SETTLE_MS);
    }
    CHECK_EQ(station.askedAgain, 0);
    checkPauses(station);
  }
  // So it does after a command whose acknowledgement was lost: the command went unanswered
  // before the request that looks for the controller, not after it, and an acknowledgement is
  // no reply to a read.
  {
    Station station;
    station.sim.resetDownMs = 3500;
    bool lost = false;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('w') > 0 && !lost) {
        lost = true;
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK(lost);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(station.bus.count('c'), 2);
    const size_t command = station.bus.nth('c', 1);
    CHECK(command + 3 < station.bus.log.size());
    if (command + 3 < station.bus.log.size()) {
      CHECK_EQ(station.bus.log[command].status, ss::SSIO_NO_REPLY);
      CHECK_EQ(station.bus.log[command + 1].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[command + 1].status, ss::SSIO_NO_REPLY);
      CHECK_EQ(station.bus.log[command + 2].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[command + 2].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[command + 3].addr, A_LOAD_FAULT);
    }
    CHECK_EQ(station.askedAgain, 0);
    CHECK(holdsProfile(station.sim, profile));
  }

  // A run that has ended asks for no pause. The last request of a run, the load state after the
  // last reading, loses its reply and is asked again: the first answer after a request without
  // one, and the run's last.
  {
    const size_t last = quiet.size() - 1;
    Station station;
    station.bus.before = [&station, last](size_t index, char, uint16_t) {
      if (index == last) {
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.log.size(), quiet.size() + 1);
    CHECK_EQ(station.bus.log[last].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log.back().status, ss::SSIO_OK);
    CHECK(!station.programmer.active());
    CHECK_EQ(station.programmer.pauseMs(), 0);
  }

  // A new run starts with nothing on its books, whatever the run before it was owed. That one
  // ended at a first read without a reply. The next, on a line that owes nothing by then, finds
  // the line busy at its first request: a request that was not sent is asked again, and is no
  // reason to end. And its first answer is no first answer after a request without a reply: the
  // second read follows without a pause.
  {
    Station station;
    station.bus.before = [&station](size_t index, char, uint16_t) {
      if (index == 3) {
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    CHECK_EQ(station.run().outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(station.bus.log.size(), 4);
    CHECK_EQ(station.bus.log.back().status, ss::SSIO_NO_REPLY);
    station.bus.before = nullptr;
    station.sim.advance(10 * timeout);
    const size_t from = station.bus.log.size();
    station.bus.busy = [from](size_t index, char, uint16_t) { return index == from; };
    const ss::ProgramResult &again = station.run();
    CHECK_EQ(again.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.log.size(), from + 1 + quiet.size());
    if (station.bus.log.size() > from + 2) {
      CHECK_EQ(station.bus.log[from].status, ss::SSIO_NOT_SENT);
      CHECK_EQ(station.bus.log[from + 1].addr, ss::item(0).addr);
      CHECK_EQ(station.bus.log[from + 1].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[from + 2].addr, ss::item(1).addr);
      CHECK(station.bus.log[from + 2].at - station.bus.log[from + 1].end < ss::SETTLE_MS);
    }
    CHECK(holdsProfile(station.sim, profile));
  }

  // So does a look that takes a run up again. The controller loses its power while it waits for
  // its restart: the load state and the array fault word go unanswered twice each, then the
  // restart command, then the requests that look for the controller, and the run ends with all
  // of that owed. When the power is back the look's first answer is the array fault word's own:
  // the load fault word follows without a pause. And where the look's own first request loses
  // its reply, the second answer is taken: nothing but that request was owed.
  for (int lose = 0; lose < 2; ++lose) {
    const size_t secondCommand = (size_t)(std::find(quiet.begin() + ss::ITEM_COUNT + 1, quiet.end(),
                                                    std::make_pair('c', A_COIL_RESTART)) -
                                          quiet.begin());
    const size_t at = secondCommand - 3;
    CHECK(quiet[at] == std::make_pair('r', A_LOAD_STATE));
    Station station;
    station.bus.before = [&station, at](size_t index, char, uint16_t) {
      if (index >= at) {
        station.sim.powered = false;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK(station.programmer.controllerUnknown());
    CHECK(station.bus.log.size() > at + 5);
    if (station.bus.log.size() > at + 5) {
      CHECK_EQ(station.bus.log[at + 1].addr, A_LOAD_STATE);
      CHECK_EQ(station.bus.log[at + 2].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[at + 3].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[at + 4].kind, 'c');
      CHECK_EQ(station.bus.log.back().addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log.back().status, ss::SSIO_NO_REPLY);
    }
    station.sim.powered = true;
    station.sim.advance(10 * timeout);
    const size_t from = station.bus.log.size();
    station.bus.before = [&station, from, lose](size_t index, char, uint16_t) {
      if (lose != 0 && index == from) {
        station.sim.failNext(SimSunSaver::FAULT_LOST_REPLY);
      }
    };
    CHECK(editPending(station.sim));
    CHECK(station.programmer.resume());
    station.drive();
    const size_t first = from + (size_t)lose;  // the look's first request that is answered
    CHECK(station.bus.log.size() > first + 1);
    if (station.bus.log.size() > first + 1) {
      CHECK_EQ(station.bus.log[from].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[from].status, lose != 0 ? ss::SSIO_NO_REPLY : ss::SSIO_OK);
      CHECK_EQ(station.bus.log[first].addr, A_ARRAY_FAULT);
      CHECK_EQ(station.bus.log[first].status, ss::SSIO_OK);
      CHECK_EQ(station.bus.log[first + 1].addr, A_LOAD_FAULT);
      CHECK_EQ(station.bus.log[first + 1].status, ss::SSIO_OK);
      if (lose == 0) {
        CHECK(station.bus.log[first + 1].at - station.bus.log[first].end < ss::SETTLE_MS);
      } else {
        CHECK(station.bus.log[first + 1].at - station.bus.log[first].end >= ss::SETTLE_MS);
      }
    }
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!editPending(station.sim));
    CHECK(holdsProfile(station.sim, profile));
  }
}

// ============================================================================
// A line that has settled
// ============================================================================
// A run takes the first reply that comes to a request for that request's own, so it is to begin
// on a line that owes none. Its first step asks the bus how much longer the line is to be left
// alone (Bus::settleMs(): on the client, what is left of SETTLE_MS since the last request on the
// link ended, whoever made it). While that is not 0 the step makes no request, and the run asks
// its caller for a pause of that long, SETTLE_MS at most. The pause is part of the run's minute.
// A recovery, and a look that takes a run up again, begin the same way.
//
// Station::drive() checks the first step of every run of this suite, and a Station's bus tells
// what the client's port would: wherever a test starts a run or a look within SETTLE_MS of the
// request before it, that one begins with such a pause (gStartsHeld counts them, and those of the
// supervisor's turns on a Desk).

// Another talker's request ended `agoMs` before now on the station's line: the poll's, say.
static void talkedBefore(Station &station, uint32_t agoMs) {
  CHECK(station.sim.elapsedMs() >= agoMs);
  station.bus.otherTalked = true;
  station.bus.otherEndedAt = station.sim.elapsedMs() - agoMs;
}

static void testSettledLine() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  const Sequence quiet = quietRun();
  CHECK_EQ(ss::SETTLE_MS, 500);

  // A bus that says nothing of its line asks for no pause, and neither does the port of a link
  // that did not start: nothing it sends reaches a line.
  {
    ss::NoLinkPort none(1, MB_FC_READ_INPUT, 0);
    CHECK_EQ(none.settleMs(), 0);
    ss::Bus &bus = none;
    CHECK_EQ(bus.settleMs(), 0);
  }

  // The request before ended `ago` ms back. The first step makes no request and asks for what is
  // left of SETTLE_MS, to the millisecond. The run then goes as it does on a quiet line.
  {
    static const uint32_t kAgo[] = {0, 1, 137, 250, 498, 499};
    for (size_t k = 0; k < sizeof(kAgo) / sizeof(kAgo[0]); ++k) {
      const uint32_t ago = kAgo[k];
      const uint16_t left = (uint16_t)(ss::SETTLE_MS - ago);
      Station station;
      station.sim.advance(3000);
      talkedBefore(station, ago);
      station.programmer.start(profile, true);
      const uint64_t began = station.sim.elapsedMs();
      CHECK(!station.programmer.step(station.bus, 4));
      CHECK_MSG(station.bus.log.empty(), "%u ms after a request: the first step made %u requests", (unsigned)ago,
                (unsigned)station.bus.log.size());
      CHECK_EQ(station.programmer.pauseMs(), left);
      CHECK(!station.programmer.missed());
      CHECK(station.programmer.active());
      CHECK_EQ(station.programmer.awaiting(), ss::COMMIT_NONE);
      CHECK_EQ(station.bus.settleAsked, 1);
      station.sim.advance(station.programmer.pauseMs());
      CHECK(!station.programmer.step(station.bus, 4));
      CHECK_EQ(station.bus.log.size(), 4);
      CHECK(!station.bus.log.empty() && station.bus.log.front().at == began + left);
      CHECK(!station.bus.log.empty() && station.bus.log.front().at == station.bus.otherEndedAt + ss::SETTLE_MS);
      CHECK_EQ(station.programmer.pauseMs(), 0);
      station.sim.advance(station.gapMs);
      station.drive(false);
      CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
      CHECK_EQ(station.programmer.result().notes, ss::NOTE_SW1_OFF);
      checkSequence(station.bus, quiet);
      checkPauses(station);
      CHECK_EQ(station.bus.settleAsked, 1);  // once: at the first step
      CHECK(holdsProfile(station.sim, profile));
    }
  }

  // SETTLE_MS after it, later still, and on a line where nothing has talked: the first step
  // makes its requests at once.
  {
    static const long kAgo[] = {-1, 500, 501, 3000};  // -1: nothing has talked
    for (size_t k = 0; k < sizeof(kAgo) / sizeof(kAgo[0]); ++k) {
      Station station;
      station.sim.advance(3000);
      if (kAgo[k] >= 0) {
        talkedBefore(station, (uint32_t)kAgo[k]);
      }
      station.programmer.start(profile, true);
      const uint64_t began = station.sim.elapsedMs();
      CHECK(!station.programmer.step(station.bus, 4));
      CHECK_MSG(station.bus.log.size() == 4, "%ld ms after a request: the first step made %u requests", kAgo[k],
                (unsigned)station.bus.log.size());
      CHECK(!station.bus.log.empty() && station.bus.log.front().at == began);
      CHECK_EQ(station.bus.settleAsked, 1);
      CHECK_EQ(station.bus.settleTold, 0);
      station.sim.advance(station.gapMs);
      station.drive(false);
      CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
      checkSequence(station.bus, quiet);
      CHECK_EQ(station.bus.settleAsked, 1);
    }
  }

  // A bus that tells more than SETTLE_MS: the pause is SETTLE_MS, and since the run asks once, a
  // bus that goes on telling it holds no run back.
  {
    static const uint16_t kSays[] = {501, 5000, 65535};
    for (size_t k = 0; k < sizeof(kSays) / sizeof(kSays[0]); ++k) {
      Station station;
      station.bus.settleSays = kSays[k];
      station.programmer.start(profile, true);
      CHECK(!station.programmer.step(station.bus, 4));
      CHECK(station.bus.log.empty());
      CHECK_EQ(station.programmer.pauseMs(), ss::SETTLE_MS);
      station.sim.advance(ss::SETTLE_MS);
      CHECK(!station.programmer.step(station.bus, 4));
      CHECK_EQ(station.bus.log.size(), 4);
      station.sim.advance(station.gapMs);
      station.drive(false);
      CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
      checkSequence(station.bus, quiet);
      CHECK_EQ(station.bus.settleAsked, 1);
    }
    // The same through drive(), which holds every run of the suite to it.
    Station station;
    station.bus.settleSays = 5000;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.startsHeld, 1);
    checkSequence(station.bus, quiet);
    // And a second run on the station, right after the first: its own last request, which was
    // answered, ended just now.
    station.bus.settleSays = 0;
    const size_t had = station.bus.log.size();
    const uint64_t ended = station.bus.log.back().end;
    CHECK_EQ(station.sim.elapsedMs(), ended);
    const ss::ProgramResult &again = station.run();
    CHECK_EQ(again.outcome, ss::OUTCOME_UNCHANGED);
    CHECK_EQ(station.startsHeld, 2);
    CHECK_EQ(station.bus.settleTold, ss::SETTLE_MS);
    CHECK(station.bus.log.size() > had && station.bus.log[had].at == ended + ss::SETTLE_MS);
  }

  // The pause is part of the run's minute: the time limit runs from the first step, not from the
  // first request. A caller that comes back one millisecond before the cut finds a run that
  // reads. At the cut the run ends without a request: nothing has been sent.
  {
    const uint32_t cutMs = ss::runCutMs(1000, ss::modbusRequestLimitMs(1000));
    for (int atCut = 0; atCut < 2; ++atCut) {
      Station station;
      CHECK_EQ(station.master.responseTimeoutMs, 1000);
      station.sim.advance(3000);
      talkedBefore(station, 0);
      station.programmer.start(profile, true);
      CHECK(!station.programmer.step(station.bus, 4));
      CHECK(station.bus.log.empty());
      CHECK_EQ(station.programmer.pauseMs(), ss::SETTLE_MS);
      station.sim.advance(cutMs - 1 + (uint32_t)atCut);  // the pause, and far more
      const bool ended = station.programmer.step(station.bus, 1);
      CHECK_EQ(ended, atCut == 1);
      CHECK_EQ(station.bus.log.size(), atCut == 1 ? 0u : 1u);
      CHECK_EQ((station.programmer.result().notes & ss::NOTE_TIME_LIMIT) != 0, atCut == 1);
      if (atCut == 1) {
        CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_NO_LINK);
        checkNothingSent(station, fresh);
      }
    }
  }

  // A recovery begins the same way: it talks to a controller on the same line.
  for (int before = 0; before < 2; ++before) {
    Station station;
    station.sim.advance(3000);
    talkedBefore(station, 200);
    station.programmer.startRecovery(before == 1);
    const uint64_t began = station.sim.elapsedMs();
    CHECK(!station.programmer.step(station.bus, 4));
    CHECK(station.bus.log.empty());
    CHECK_EQ(station.programmer.pauseMs(), 300);
    CHECK_EQ(station.bus.settleAsked, 1);
    station.sim.advance(300);
    station.drive(false);
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(station.bus.log.size(), 3);
    CHECK(!station.bus.log.empty() && station.bus.log.front().at == began + 300);
    CHECK_EQ(station.bus.settleAsked, 1);
  }

  // And so does a look that takes a run up again, for which the bus is asked anew. The
  // controller is gone after the last restart command, and the run ends not knowing. Its last
  // request went unanswered, the line rested for the Modbus timeout of 300 ms after it, and
  // 100 ms later the look begins: 100 ms of SETTLE_MS are left.
  {
    Station station;
    station.master.responseTimeoutMs = 300;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.resetDownMs = 3600UL * 1000UL;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.bus.settleAsked, 1);
    CHECK_EQ(station.bus.log.back().status, ss::SSIO_NO_REPLY);
    station.sim.advance(100);
    CHECK_EQ(station.sim.elapsedMs() - station.bus.log.back().end, 400);
    const size_t had = station.bus.log.size();
    CHECK(station.programmer.resume());
    const uint64_t began = station.sim.elapsedMs();
    CHECK(!station.programmer.step(station.bus, 4));
    CHECK_EQ(station.bus.log.size(), had);
    CHECK_EQ(station.programmer.pauseMs(), 100);
    CHECK_EQ(station.bus.settleAsked, 2);
    station.sim.advance(100);
    station.drive(false);
    CHECK_EQ(station.bus.log.size() - had, ss::READ_ATTEMPTS);
    CHECK(station.bus.log.size() > had && station.bus.log[had].at == began + 100);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.bus.settleAsked, 2);
  }

  // What the pause is for. The poll's last request took a late reply for its own, so to the
  // port it was answered, and its own reply is still on its way: the battery voltage's word,
  // which comes 20 ms later, as a controller sends what it owes at once. The run waits out
  // SETTLE_MS, the reply comes while nothing waits and is dropped, and every read gets its own
  // word.
  //
  // On a bus that tells the run nothing, its first read takes that reply: the run holds the
  // battery voltage's word for the absorption voltage that the controller had, plans by it, and
  // nothing shows it. (The bus of this suite is in step again from the next read on. Through the
  // real Modbus library every read after it takes the reply to the read before it: the port's
  // suite, testRepliesThatComeLate().)
  for (int told = 1; told >= 0; --told) {
    Station station;
    station.sim.advance(3000);
    station.bus.lateBy = [](size_t, char, uint16_t) { return 0u; };  // no reply to the run is late
    const uint16_t word = 0x1234;
    CHECK(reg(fresh, A_EV_REG) != word);
    CHECK_EQ(quiet[0].second, A_EV_REG);
    const TestBus::Owed stale = {'r', 0x0008, word, ss::SSIO_OK, station.sim.elapsedMs() + 20, (size_t)-1};
    station.bus.owed.push_back(stale);
    if (told == 1) {
      talkedBefore(station, 0);
    }
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(station.startsHeld, told);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    const ss::PlanEntry *entry = entryFor(result, A_EV_REG);
    CHECK(entry != nullptr);
    if (entry == nullptr) {
      continue;
    }
    if (told == 1) {
      CHECK(station.bus.strayed.empty());
      CHECK_EQ(entry->before, reg(fresh, A_EV_REG));
      checkSequence(station.bus, quiet);
    } else {
      CHECK_EQ(station.bus.misread.size(), 1);
      CHECK(!station.bus.misread.empty() && station.bus.misread[0] == 0);
      CHECK_EQ(entry->before, word);  // and the run plans its writes by it
    }
  }
}

// ============================================================================
// Limits on the charge voltage that go up
// ============================================================================

// The controller of the sixth review: a regulation ceiling holds both banks' absorption voltage
// of 15.50 V down to 13.80 V under an HVD of 16.00 V, and the load current compensation is on
// under an LVD of 13.50 V. The run is to lower the HVD and raise the ceiling, both to 15.00 V,
// lower the absorption voltage to 14.60 V, switch the compensation off and lower the LVD to
// 13.10 V.
static const ss::Profile kRaiseProfile = {1460, 1350, 900, 1500, 1360, 1310, 1325};

static void holdDownByCeiling(SimSunSaver &sim) {
  sim.regs[A_EV_REG] = sim.setVolts(15.50);
  sim.regs[A_EV_REG2] = sim.setVolts(15.50);
  sim.regs[A_EV_HVD] = sim.setVolts(16.00);
  sim.regs[A_EVB_REF_LIM] = sim.setVolts(13.80);
  sim.regs[A_EV_LVD] = sim.setVolts(13.50);
  sim.regs[A_EV_LVR] = sim.setVolts(13.80);
  sim.regs[A_V_LVD] = sim.volts(13.50);
  sim.regs[A_ER_ICOMP] = 1037;  // 0.02 ohm
}

// The registers in the order of their first write.
static std::vector<uint16_t> writeOrder(const TestBus &bus) {
  std::vector<uint16_t> order;
  for (const Asked &asked : bus.log) {
    if (asked.kind == 'w' && std::find(order.begin(), order.end(), asked.addr) == order.end()) {
      order.push_back(asked.addr);
    }
  }
  return order;
}

static void testLimitsLast() {
  const ss::Profile profile = kRaiseProfile;
  CHECK_EQ(ss::validateProfile(profile), 0);
  SimSunSaver fresh;
  holdDownByCeiling(fresh);

  // The run goes well. The HVD (which comes down) is written before both banks, temperature
  // compensation after the charge voltages that come down, bank 1's absorption (which goes up) and
  // the ceiling (which goes up) after it, and the compensation of the LVD before the LVD.
  size_t length = 0;
  {
    Station station;
    holdDownByCeiling(station.sim);
    watchHarm(station, profile);
    const ss::ProgramResult &result = station.run(profile);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(station.sim, profile));
    CHECK_MSG(station.bus.harmful == 0, "%s", station.bus.firstHarm.c_str());
    const std::vector<uint16_t> want = {A_EV_EQ2,    A_EV_HVD,      A_EV_HVR,      A_EV_REG,      A_EV_FLOAT,
                                        A_ET_FLOAT,  A_ET_FLOATLB,  A_EV_REG2,     A_EV_FLOAT2,   A_ET_FLOAT2,
                                        A_ET_FLOATLB2, A_EV_TEMPCOMP, A_EVB_REF_LIM, A_ER_ICOMP,  A_EV_LVD,
                                        A_EV_LVR};
    CHECK(writeOrder(station.bus) == want);
    CHECK_EQ(station.bus.disorder, 0);
    checkPauses(station);
    length = station.bus.log.size();
  }

  // The case of the review: the absorption voltage does not take its word. The run stops there
  // and restarts the controller, and the ceiling, not yet raised, still holds the charger to
  // 13.80 V. Written first, it would let it charge to 15.00 V.
  {
    Station station;
    holdDownByCeiling(station.sim);
    watchHarm(station, profile);
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'w' && addr == A_EV_REG) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run(profile);
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_HVD), ss::ENTRY_WRITTEN);
    CHECK_EQ(statusOf(result, A_EV_REG), ss::ENTRY_NOT_TAKEN);
    CHECK_EQ(statusOf(result, A_EVB_REF_LIM), ss::ENTRY_PENDING);
    CHECK_EQ(reg(station.sim, A_EV_HVD), station.sim.setVolts(15.00));
    CHECK_EQ(reg(station.sim, A_EV_REG), station.sim.setVolts(15.50));
    CHECK_EQ(reg(station.sim, A_EVB_REF_LIM), station.sim.setVolts(13.80));
    CHECK(!editPending(station.sim));
    const Harm now = harmOf(station.sim.regs);
    CHECK(near(now.charge[0][0][harmTemp(25.0)][0], 13.80, 0.002));  // bank 1, absorption, at 25 C
    CHECK(harmBeyond(now, station.bus.harmBefore, station.bus.harmAfter).empty());
    CHECK_MSG(station.bus.harmful == 0, "%s", station.bus.firstHarm.c_str());
    checkLeftSafe(station, fresh, profile, "the absorption voltage not taken", 0);
  }

  // Every request lost twice in a row, and the controller's power lost for good from every
  // request on until the run has ended: at no moment does the battery get worse than before and
  // after, and the controller is left in order and not waiting.
  CHECK(length > 40);
  for (size_t at = 0; at < length; ++at) {
    Station station;
    holdDownByCeiling(station.sim);
    watchHarm(station, profile);
    failAt(station, at, SimSunSaver::FAULT_NO_REPLY, 2);
    station.run(profile);
    if (station.programmer.controllerUnknown()) {
      CHECK(station.programmer.resume());
      station.drive();
    }
    CHECK_MSG(station.bus.harmful == 0, "two lost requests at %u: %s", (unsigned)at, station.bus.firstHarm.c_str());
    CHECK_MSG(harmBeyond(harmOf(station.sim.regs), station.bus.harmBefore, station.bus.harmAfter).empty(),
              "two lost requests at %u: left worse", (unsigned)at);
    CHECK_MSG(!editPending(station.sim), "two lost requests at %u: the controller waits for a restart", (unsigned)at);
    checkLeftSafe(station, fresh, profile, "two lost requests, a limit raised", at);
  }
  for (size_t at = 0; at < length; ++at) {
    Station station;
    holdDownByCeiling(station.sim);
    watchHarm(station, profile);
    station.bus.before = [&station, at](size_t index, char, uint16_t) {
      if (index >= at) {
        station.sim.powered = false;
      }
    };
    station.run(profile);
    station.bus.before = nullptr;
    station.sim.powered = true;
    if (station.programmer.controllerUnknown()) {
      CHECK(station.programmer.resume());
      station.drive();
    }
    CHECK_MSG(station.bus.harmful == 0, "power lost at %u: %s", (unsigned)at, station.bus.firstHarm.c_str());
    CHECK_MSG(harmBeyond(harmOf(station.sim.regs), station.bus.harmBefore, station.bus.harmAfter).empty(),
              "power lost at %u: left worse", (unsigned)at);
    CHECK_MSG(!editPending(station.sim), "power lost at %u: the controller waits for a restart", (unsigned)at);
    checkLeftSafe(station, fresh, profile, "power lost, a limit raised", at);
  }
}

// ============================================================================
// Temperature compensation goes off between the charge voltages that come down and those that
// go up
// ============================================================================

// A profile whose absorption voltage is lower than the factory's: 13.80 V, with an HVD of 13.90 V.
static const ss::Profile kLowProfile = {1380, 1320, 600, 1390, 1320, 1000, 1010};

static void testCompensationOff() {
  // The case of the seventh review: a factory-default controller compensates its charge voltages
  // by 0.0305 V/C, and the recommended values lower bank 2's absorption from 14.40 V to 14.20 V.
  // The write of that voltage is lost twice, and the run stops there. Compensation, still on,
  // keeps bank 2 at 14.25 V at 30 C, as before. Switched off first, it would let bank 2 charge to
  // 14.40 V, above 14.25 V before and 14.20 V after.
  {
    const ss::Profile profile = ss::lifepo4Profile();
    const SimSunSaver fresh;
    Station station;
    watchHarm(station, profile);
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'w' && addr == A_EV_REG2) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run(profile);
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_FLOAT), ss::ENTRY_WRITTEN);
    CHECK_EQ(statusOf(result, A_EV_REG2), ss::ENTRY_NOT_TAKEN);
    CHECK_EQ(statusOf(result, A_EV_TEMPCOMP), ss::ENTRY_PENDING);
    CHECK_EQ(statusOf(result, A_EV_REG), ss::ENTRY_PENDING);
    CHECK_EQ(reg(station.sim, A_EV_TEMPCOMP), 20);
    CHECK_EQ(reg(station.sim, A_EV_REG2), station.sim.setVolts(14.40));
    CHECK(!editPending(station.sim));
    const Harm now = harmOf(station.sim.regs);
    CHECK(near(now.charge[1][0][harmTemp(30.0)][0], 14.247, 0.003));  // bank 2, absorption, at 30 C
    CHECK(near(station.bus.harmAfter.charge[1][0][harmTemp(30.0)][0], 14.20, 0.003));
    CHECK_MSG(station.bus.harmful == 0, "%s", station.bus.firstHarm.c_str());
    checkLeftSafe(station, fresh, profile, "bank 2's absorption not taken", 0);
  }

  // And on a cold battery, where compensation adds to the charge voltages: bank 1 absorbs at
  // 13.50 V and is to absorb at 13.80 V. The write of the compensation is lost twice, and the run
  // stops before bank 1's absorption goes up: at 20 C it charges to 13.65 V, as before. Raised
  // first, it would charge to 13.90 V, above 13.65 V before and 13.80 V after.
  {
    const ss::Profile profile = kLowProfile;
    CHECK_EQ(ss::validateProfile(profile), 0);
    SimSunSaver fresh;
    fresh.regs[A_EV_REG] = fresh.setVolts(13.50);
    fresh.regs[A_EV_FLOAT] = fresh.setVolts(13.20);
    Station station;
    station.sim.regs[A_EV_REG] = station.sim.setVolts(13.50);
    station.sim.regs[A_EV_FLOAT] = station.sim.setVolts(13.20);
    watchHarm(station, profile);
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'w' && addr == A_EV_TEMPCOMP) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run(profile);
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(statusOf(result, A_EV_REG2), ss::ENTRY_WRITTEN);
    CHECK_EQ(statusOf(result, A_EVB_REF_LIM), ss::ENTRY_WRITTEN);
    CHECK_EQ(statusOf(result, A_EV_TEMPCOMP), ss::ENTRY_NOT_TAKEN);
    CHECK_EQ(statusOf(result, A_EV_REG), ss::ENTRY_PENDING);
    CHECK_EQ(reg(station.sim, A_EV_REG), station.sim.setVolts(13.50));
    CHECK(!editPending(station.sim));
    const Harm now = harmOf(station.sim.regs);
    CHECK(near(now.charge[0][0][harmTemp(20.0)][0], 13.653, 0.003));  // bank 1, absorption, at 20 C
    CHECK(near(station.bus.harmAfter.charge[0][0][harmTemp(20.0)][0], 13.80, 0.003));
    CHECK_MSG(station.bus.harmful == 0, "%s", station.bus.firstHarm.c_str());
    checkLeftSafe(station, fresh, profile, "the compensation not taken", 0);

    // Every request lost twice, and the power lost for good from every request on.
    const size_t length = station.bus.log.size();
    CHECK(length > 40);
    for (int kind = 0; kind < 2; ++kind) {
      for (size_t at = 0; at < length; ++at) {
        Station again;
        again.sim.regs[A_EV_REG] = again.sim.setVolts(13.50);
        again.sim.regs[A_EV_FLOAT] = again.sim.setVolts(13.20);
        watchHarm(again, profile);
        if (kind == 0) {
          failAt(again, at, SimSunSaver::FAULT_NO_REPLY, 2);
        } else {
          again.bus.before = [&again, at](size_t index, char, uint16_t) {
            if (index >= at) {
              again.sim.powered = false;
            }
          };
        }
        again.run(profile);
        again.bus.before = nullptr;
        again.sim.powered = true;
        if (again.programmer.controllerUnknown()) {
          CHECK(again.programmer.resume());
          again.drive();
        }
        CHECK_MSG(!editPending(again.sim), "at %u: the controller waits for a restart", (unsigned)at);
        checkLeftSafe(again, fresh, profile, kind == 0 ? "two lost requests, a lower absorption" :
                                                         "power lost, a lower absorption", at);
      }
    }
  }
}

// ============================================================================
// A request in a config, and the client's journal
// ============================================================================

static const uint32_t kRequestId = 1795500000u;  // the server's clock when a person asked
static const double kClientNow = 1795500030.0;   // the client's clock half a minute later

static JsonDocument parsed(const std::string &json) {
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, json);
  CHECK_MSG(error == DeserializationError::Ok, "the test's JSON does not parse: %s", json.c_str());
  return doc;
}

// A journal as its file holds it.
static std::string journalText(const ss::Journal &journal) {
  JsonDocument doc;
  ss::encodeJournal(journal, doc.to<JsonObject>());
  std::string text;
  serializeJson(doc, text);
  return text;
}

// "solarCharger.program" as the config generator sends it for the recommended values, with one
// member replaced, or left out when `replacement` is null.
static std::string requestJson(const char *replaceKey = nullptr, const char *replacement = nullptr) {
  static const char *const kMembers[][2] = {{"absorbV", "14.2"}, {"floatV", "13.5"}, {"absorbMin", "15"},
                                            {"hvdV", "14.45"},   {"hvrV", "13.6"},   {"lvdV", "13.1"},
                                            {"lvrV", "13.25"},   {"loadOk", "true"}, {"req", "1795500000"}};
  std::string json = "{";
  for (size_t i = 0; i < sizeof(kMembers) / sizeof(kMembers[0]); ++i) {
    const char *value = kMembers[i][1];
    if (replaceKey != nullptr && strcmp(replaceKey, kMembers[i][0]) == 0) {
      if (replacement == nullptr) {
        continue;
      }
      value = replacement;
    }
    if (json.size() > 1) {
      json += ",";
    }
    json += std::string("\"") + kMembers[i][0] + "\":" + value;
  }
  return json + "}";
}

static uint16_t profileErrorsOf(const std::string &json, ss::Profile *profile = nullptr) {
  JsonDocument doc = parsed(json);
  ss::Profile read;
  memset(&read, 0x5A, sizeof(read));
  const uint16_t errors = ss::readProfile(doc.as<JsonObjectConst>(), &read);
  if (profile != nullptr) {
    *profile = read;
  }
  return errors;
}

static bool sameProfile(const ss::Profile &a, const ss::Profile &b) {
  for (uint8_t field = 0; field < ss::PROFILE_FIELDS; ++field) {
    if (ss::profileField(a, field) != ss::profileField(b, field)) {
      return false;
    }
  }
  return true;
}

static bool sameResult(const ss::ProgramResult &a, const ss::ProgramResult &b);

static void testRequestJson() {
  // The recommended values, as a browser writes them.
  {
    ss::Profile profile;
    CHECK_EQ(profileErrorsOf(requestJson(), &profile), 0);
    CHECK(sameProfile(profile, ss::lifepo4Profile()));
    JsonDocument doc = parsed(requestJson());
    CHECK(ss::readLoadAllowed(doc.as<JsonObjectConst>()));
    CHECK_EQ(ss::readRequestId(doc.as<JsonObjectConst>()), kRequestId);
  }

  // A value that is not there, or is no number: said as such, and as nothing else.
  static const char *const kValues[] = {"absorbV", "floatV", "absorbMin", "hvdV", "hvrV", "lvdV", "lvrV"};
  static const char *const kNoNumbers[] = {nullptr, "\"14.2\"", "true", "null", "[14.2]", "{\"v\":14.2}"};
  for (size_t v = 0; v < sizeof(kValues) / sizeof(kValues[0]); ++v) {
    for (size_t n = 0; n < sizeof(kNoNumbers) / sizeof(kNoNumbers[0]); ++n) {
      ss::Profile profile;
      CHECK_MSG(profileErrorsOf(requestJson(kValues[v], kNoNumbers[n]), &profile) == ss::PROFILE_MISSING, "%s as %s",
                kValues[v], kNoNumbers[n] != nullptr ? kNoNumbers[n] : "(left out)");
      CHECK_EQ(ss::profileField(profile, (uint8_t)v), 0);  // the members come in the order of the struct
    }
  }
  {
    // No object at all.
    ss::Profile profile;
    CHECK_EQ(profileErrorsOf("[1,2,3]", &profile), ss::PROFILE_MISSING);
    CHECK(sameProfile(profile, ss::Profile()));
    JsonDocument none;
    memset(&profile, 0x5A, sizeof(profile));
    CHECK_EQ(ss::readProfile(none.as<JsonObjectConst>(), &profile), ss::PROFILE_MISSING);
    CHECK(sameProfile(profile, ss::Profile()));
    CHECK(!ss::readLoadAllowed(none.as<JsonObjectConst>()));
    CHECK_EQ(ss::readRequestId(none.as<JsonObjectConst>()), 0);
  }
  // A value that is missing hides what else is wrong, except what reading alone finds.
  CHECK_EQ(profileErrorsOf(requestJson("lvdV", nullptr).replace(1, 14, "\"absorbV\":99.9")), ss::PROFILE_MISSING);
  CHECK_EQ(profileErrorsOf(requestJson("lvdV", nullptr).replace(1, 14, "\"absorbV\":14.204")),
           ss::PROFILE_MISSING | ss::PROFILE_GRID);

  // A voltage, read through the LVD. With an LVR of 13.25 V it may be 10.00 to 13.15 V.
  {
    const struct {
      const char *text;
      uint16_t centivolts;
      uint16_t errors;
    } cases[] = {{"13.1", 1310, 0},
                 {"13.10", 1310, 0},
                 {"1.31e1", 1310, 0},
                 {"13", 1300, 0},
                 {"10", 1000, 0},
                 {"10.0", 1000, 0},
                 {"13.15", 1315, 0},
                 {"13.100001", 1310, 0},  // nearer to two decimals than a person can type
                 {"13.104", 1310, ss::PROFILE_GRID},
                 {"13.096", 1310, ss::PROFILE_GRID},
                 {"13.1049", 1310, ss::PROFILE_GRID},
                 {"13.1005", 1310, ss::PROFILE_GRID},  // half a hundredth is more than two decimals
                 {"13.10005", 1310, 0},                // a twentieth of one is within the margin for floats
                 {"13.12", 1312, ss::PROFILE_GRID},
                 {"9.95", 995, ss::PROFILE_LVD},
                 {"13.2", 1320, ss::PROFILE_LVR},
                 {"13.35", 1335, ss::PROFILE_LVD | ss::PROFILE_LVR},
                 {"0", 0, ss::PROFILE_LVD},
                 {"0.0", 0, ss::PROFILE_LVD},
                 {"-13.1", 0, ss::PROFILE_LVD},
                 {"-0.001", 0, ss::PROFILE_LVD},
                 {"655.3", 65530, ss::PROFILE_LVD | ss::PROFILE_LVR},
                 {"655.34", 65534, ss::PROFILE_LVD | ss::PROFILE_LVR | ss::PROFILE_GRID},
                 {"655.354", 65535, ss::PROFILE_LVD | ss::PROFILE_LVR | ss::PROFILE_GRID},
                 {"655.35", 65535, ss::PROFILE_LVD | ss::PROFILE_LVR},
                 {"655.36", 65535, ss::PROFILE_LVD | ss::PROFILE_LVR},
                 {"1e9", 65535, ss::PROFILE_LVD | ss::PROFILE_LVR},
                 {"1e300", 65535, ss::PROFILE_LVD | ss::PROFILE_LVR}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      ss::Profile profile;
      const uint16_t errors = profileErrorsOf(requestJson("lvdV", cases[i].text), &profile);
      CHECK_MSG(errors == cases[i].errors, "an LVD of %s gives the errors 0x%X", cases[i].text, (unsigned)errors);
      CHECK_MSG(profile.lvdCv == cases[i].centivolts, "an LVD of %s reads as %u", cases[i].text, (unsigned)profile.lvdCv);
      CHECK_EQ(profile.absorbCv, 1420);  // the others are read as they are
      CHECK_EQ(profile.lvrCv, 1325);
    }
  }
  // Every voltage is read from its own member.
  {
    static const char *const kVolts[] = {"absorbV", "floatV", "hvdV", "hvrV", "lvdV", "lvrV"};
    static const uint8_t kField[] = {0, 1, 3, 4, 5, 6};
    for (size_t v = 0; v < 6; ++v) {
      ss::Profile profile;
      profileErrorsOf(requestJson(kVolts[v], "12.34"), &profile);
      for (uint8_t field = 0; field < ss::PROFILE_FIELDS; ++field) {
        const uint16_t want = field == kField[v] ? (uint16_t)1234 : ss::profileField(ss::lifepo4Profile(), field);
        CHECK_MSG(ss::profileField(profile, field) == want, "%s set, and field %u reads %u", kVolts[v], (unsigned)field,
                  (unsigned)ss::profileField(profile, field));
      }
    }
  }

  // The time: whole minutes.
  {
    const struct {
      const char *text;
      uint16_t seconds;
      uint16_t errors;
    } cases[] = {{"15", 900, 0},        {"15.0", 900, 0},       {"1.5e1", 900, 0},
                 {"1", 60, 0},          {"240", 14400, 0},      {"241", 14460, ss::PROFILE_TIME},
                 {"0", 0, ss::PROFILE_TIME},    {"-15", 0, ss::PROFILE_TIME},  {"15.5", 0, ss::PROFILE_TIME},
                 {"0.999", 0, ss::PROFILE_TIME}, {"1000", 60000, ss::PROFILE_TIME}, {"1001", 0, ss::PROFILE_TIME},
                 {"1e12", 0, ss::PROFILE_TIME}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      ss::Profile profile;
      const uint16_t errors = profileErrorsOf(requestJson("absorbMin", cases[i].text), &profile);
      CHECK_MSG(errors == cases[i].errors, "%s minutes give the errors 0x%X", cases[i].text, (unsigned)errors);
      CHECK_MSG(profile.absorbSeconds == cases[i].seconds, "%s minutes read as %u s", cases[i].text,
                (unsigned)profile.absorbSeconds);
    }
  }

  // "Current may flow from the LOAD terminals" is true and nothing else.
  {
    static const char *const kNotTrue[] = {nullptr, "false", "1", "\"true\"", "\"yes\"", "null", "[true]"};
    for (size_t i = 0; i < sizeof(kNotTrue) / sizeof(kNotTrue[0]); ++i) {
      JsonDocument doc = parsed(requestJson("loadOk", kNotTrue[i]));
      CHECK_MSG(!ss::readLoadAllowed(doc.as<JsonObjectConst>()), "loadOk as %s", kNotTrue[i] != nullptr ? kNotTrue[i] : "(left out)");
    }
  }
  // The id of a request is a whole number that fits 32 bits. Anything else asks for nothing.
  {
    const struct {
      const char *text;
      uint32_t id;
    } cases[] = {{nullptr, 0},          {"1795500000", 1795500000u}, {"1", 1},        {"0", 0},
                 {"-5", 0},             {"1.5", 0},                  {"true", 0},     {"\"1795500000\"", 0},
                 {"4294967295", 4294967295u}, {"4294967296", 0},     {"null", 0},     {"[1795500000]", 0}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      JsonDocument doc = parsed(requestJson("req", cases[i].text));
      CHECK_MSG(ss::readRequestId(doc.as<JsonObjectConst>()) == cases[i].id, "req as %s", cases[i].text != nullptr ? cases[i].text : "(left out)");
      // When it was asked for reads the same way, and 0 stands for a request whose id is that time.
      // It does not change the id.
      const std::string withAt =
          std::string("{\"req\":1795500000") + (cases[i].text != nullptr ? std::string(",\"at\":") + cases[i].text : "") + "}";
      JsonDocument at = parsed(withAt);
      CHECK_MSG(ss::readRequestAt(at.as<JsonObjectConst>()) == cases[i].id, "at as %s", cases[i].text != nullptr ? cases[i].text : "(left out)");
      CHECK_EQ(ss::readRequestId(at.as<JsonObjectConst>()), 1795500000u);
    }
  }

  // How old a request may be.
  CHECK(ss::requestIsFresh(kRequestId, kClientNow));
  CHECK(ss::requestIsFresh(kRequestId, (double)kRequestId));
  CHECK(ss::requestIsFresh(kRequestId, (double)kRequestId + 86400.0));
  CHECK(!ss::requestIsFresh(kRequestId, (double)kRequestId + 86401.0));
  CHECK(ss::requestIsFresh(kRequestId, (double)kRequestId - 3600.0));
  CHECK(!ss::requestIsFresh(kRequestId, (double)kRequestId - 3601.0));
  CHECK(!ss::requestIsFresh(kRequestId, 0.0));
  CHECK(!ss::requestIsFresh(1, 0.0));
  CHECK(!ss::requestIsFresh(0, 0.0));
  CHECK(!ss::requestIsFresh(1599999999u, 1599999999.0));  // a clock that was never set judges nothing
  CHECK(ss::requestIsFresh(1600000000u, 1600000000.0));
  CHECK(!ss::requestIsFresh(kRequestId, std::numeric_limits<double>::quiet_NaN()));
  CHECK(ss::CLOCK_SET_EPOCH == ss::REPORT_EARLIEST_EPOCH);
  CHECK_EQ(ss::REQUEST_WAIT_MS, 3600000u);
  CHECK_EQ(ss::DUTY_RETRY_MS, 600000u);
  CHECK_EQ(ss::DUTY_SLOW_RETRY_MS, 86400000u);
  // A controller that answers right after a restart command is asked ten times more, half a
  // second apart, before its answers count (the documents say so).
  CHECK_EQ(ss::QUIET_PROBES, 10u);
  CHECK_EQ(ss::PROBE_GAP_MS, 500u);

  // The journal.
  {
    const ss::Journal empty = ss::emptyJournal();
    CHECK(empty.requestId == 0 && empty.phase == ss::JOURNAL_IDLE && empty.controller == 0 && empty.answeredId == 0 &&
          empty.waitingId == 0 && !empty.reportDue);
    CHECK_EQ(ss::JOURNAL_IDLE, 0);
    CHECK_EQ(ss::JOURNAL_RESTARTING, 1);
    CHECK_EQ(ss::JOURNAL_WRITING, 2);
    CHECK_EQ(ss::JOURNAL_PHASE_LAST, ss::JOURNAL_WRITING);
    const ss::Journal cautious = ss::cautiousJournal();
    CHECK(cautious.phase == ss::JOURNAL_WRITING && cautious.requestId == 0 && cautious.controller == 0 &&
          cautious.answeredId == 0 && cautious.waitingId == 0 && !cautious.reportDue);

    CHECK(empty.readFunction == 0 && cautious.readFunction == 0);
    ss::Journal journal = ss::emptyJournal();
    journal.requestId = kRequestId;
    journal.phase = ss::JOURNAL_WRITING;
    journal.controller = 1;
    journal.readFunction = 4;
    journal.answeredId = kRequestId + 5;
    JsonDocument doc;
    ss::encodeJournal(journal, doc.to<JsonObject>());
    std::string wire;
    serializeJson(doc, wire);
    CHECK_TEXT(wire, std::string("{\"req\":1795500000,\"ph\":2,\"ctl\":1,\"fc\":4,\"ans\":1795500005}"));
    // A read function that is none of the two, or a journal of a firmware that kept none: not known.
    static const char *const kFunctions[][2] = {{"3", "3"}, {"4", "4"}, {"0", "0"},   {"1", "0"},  {"2", "0"},
                                                {"5", "0"}, {"255", "0"}, {"-4", "0"}, {"4.5", "0"}, {"\"4\"", "0"},
                                                {"null", "0"}, {"", "0"}};
    for (size_t i = 0; i < sizeof(kFunctions) / sizeof(kFunctions[0]); ++i) {
      const std::string member = kFunctions[i][0][0] == '\0' ? std::string() : std::string(",\"fc\":") + kFunctions[i][0];
      JsonDocument file = parsed("{\"req\":5,\"ph\":2,\"ctl\":7" + member + "}");
      const ss::Journal in = ss::decodeJournal(file.as<JsonObjectConst>());
      CHECK_MSG(in.phase == ss::JOURNAL_WRITING && in.requestId == 5 && in.controller == 7 &&
                    in.readFunction == (uint8_t)atoi(kFunctions[i][1]),
                "a journal with fc %s reads as function %u", kFunctions[i][0], (unsigned)in.readFunction);
    }

    // Every member, through the file and back.
    ss::ProgramResult refused;
    ss::refusedResult(ss::lifepo4Profile(), ss::PROFILE_LVD, ss::REFUSE_PROFILE, &refused);
    for (uint8_t phase = 0; phase <= ss::JOURNAL_PHASE_LAST; ++phase) {
      for (int due = 0; due < 2; ++due) {
        ss::Journal out = ss::emptyJournal();
        out.requestId = kRequestId + phase;
        out.phase = phase;
        out.controller = (uint8_t)(phase == 2 ? 247 : phase);
        out.readFunction = (uint8_t)(phase == 0 ? 0 : 2 + phase);  // 0, 3 and 4
        out.answeredId = kRequestId + 100 + phase;
        out.waitingId = due == 1 ? kRequestId + 200 : 0u;
        out.reportDue = due == 1;
        if (out.reportDue) {
          out.reportId = kRequestId + 300;
          out.reportEpoch = phase == 1 ? 0u : (uint32_t)kClientNow;
          out.reportOut = phase == 0 ? 0u : (uint32_t)kClientNow + 1 + phase;  // gone out or not
          out.report = refused;
        }
        // A look that waits, and the times the last results went out with, in every mix.
        out.lookDue = phase != 1;
        if (out.lookDue) {
          out.lookEpoch = phase == 0 ? 0u : (uint32_t)kClientNow + 7;
          out.lookOut = phase == 2 ? 0u : (uint32_t)kClientNow + 9 + phase;
          ss::interruptedResult(&out.look);
          out.look.restart = ss::RESTART_DONE;
          out.look.notes = ss::NOTE_WAS_PENDING;
        }
        if (due == 1 || phase == 2) {
          out.sentId = kRequestId + 400 + phase;
          out.sentEpoch = (uint32_t)kClientNow - 60;
        }
        out.lookSentEpoch = phase == 1 ? 0u : (uint32_t)kClientNow - 30 - phase;
        out.keptTaken = due == 1 ? 0u : 0x9E3779B9u + phase;
        out.historyFrom = phase == 0 ? 0u : phase == 1 ? ss::HISTORY_FROM_UNKNOWN : (uint32_t)kClientNow - 3600u + due;
        JsonDocument file;
        ss::encodeJournal(out, file.to<JsonObject>());
        std::string text;
        serializeJson(file, text);
        CHECK_EQ(text.find("wait") != std::string::npos, due == 1);  // left out when nothing waits
        CHECK_EQ(text.find("rep") != std::string::npos, due == 1);   // and when nothing is due
        CHECK_EQ(text.find("look") != std::string::npos, out.lookDue);
        CHECK_EQ(text.find("sep") != std::string::npos, out.sentEpoch != 0);
        CHECK_EQ(text.find("lep") != std::string::npos, out.lookSentEpoch != 0);
        CHECK_EQ(text.find("\"kt\"") != std::string::npos, out.keptTaken != 0);
        CHECK_EQ(text.find("\"hf\"") != std::string::npos, out.historyFrom != 0);
        // The time a result went out with, left out while it has not gone out.
        CHECK_EQ(text.find("\"out\"") != std::string::npos,
                 (out.reportDue && out.reportOut != 0) || (out.lookDue && out.lookOut != 0));
        CHECK_EQ(!file.as<JsonObjectConst>()["rep"]["out"].isNull(), out.reportDue && out.reportOut != 0);
        CHECK_EQ(!file.as<JsonObjectConst>()["look"]["out"].isNull(), out.lookDue && out.lookOut != 0);
        JsonDocument back = parsed(text);
        const ss::Journal in = ss::decodeJournal(back.as<JsonObjectConst>());
        CHECK_MSG(in.requestId == out.requestId && in.phase == out.phase && in.controller == out.controller &&
                      in.readFunction == out.readFunction && in.answeredId == out.answeredId &&
                      in.waitingId == out.waitingId && in.reportDue == out.reportDue,
                  "the journal changed on its way: %s", text.c_str());
        if (due == 1) {
          CHECK_EQ(in.reportId, out.reportId);
          CHECK_EQ(in.reportEpoch, out.reportEpoch);
          CHECK_EQ(in.reportOut, out.reportOut);
          CHECK(sameResult(in.report, refused));
        } else {
          CHECK_EQ(in.reportOut, 0u);
        }
        CHECK_EQ(in.lookDue, out.lookDue);
        if (out.lookDue) {
          CHECK_EQ(in.lookEpoch, out.lookEpoch);
          CHECK_EQ(in.lookOut, out.lookOut);
          CHECK(sameResult(in.look, out.look));
        } else {
          CHECK_EQ(in.lookOut, 0u);
        }
        CHECK_EQ(in.sentId, out.sentId);
        CHECK_EQ(in.sentEpoch, out.sentEpoch);
        CHECK_EQ(in.lookSentEpoch, out.lookSentEpoch);
        CHECK_EQ(in.keptTaken, out.keptTaken);
        CHECK_EQ(in.historyFrom, out.historyFrom);
      }
    }
    // A look whose result this code cannot read is left out, and the rest still holds; times that
    // are not whole numbers read as none.
    {
      JsonDocument file = parsed("{\"req\":5,\"ph\":0,\"ans\":9,\"look\":{\"ep\":7,\"out\":8,\"v\":99},"
                                 "\"srq\":9,\"sep\":-3,\"lep\":\"8\",\"kt\":-1}");
      const ss::Journal in = ss::decodeJournal(file.as<JsonObjectConst>());
      CHECK(!in.lookDue && in.answeredId == 9 && in.phase == ss::JOURNAL_IDLE);
      CHECK_EQ(in.lookOut, 0u);
      CHECK(in.sentId == 0 && in.sentEpoch == 0 && in.lookSentEpoch == 0);
      CHECK_EQ(in.keptTaken, 0u);
      // A result and a look that read, with a time they went out with that does not: they are
      // due as if they had not gone out.
      for (const char *bad : {"1.5", "\"7\"", "4294967296", "-1", "true", "null", "[8]"}) {
        ss::Journal due = ss::emptyJournal();
        due.reportDue = true;
        due.reportId = kRequestId;
        due.reportEpoch = (uint32_t)kClientNow;
        ss::refusedResult(ss::lifepo4Profile(), ss::PROFILE_LVD, ss::REFUSE_PROFILE, &due.report);
        due.lookDue = true;
        due.lookEpoch = (uint32_t)kClientNow;
        ss::interruptedResult(&due.look);
        JsonDocument doc;
        ss::encodeJournal(due, doc.to<JsonObject>());
        doc["rep"]["out"] = serialized(bad);
        doc["look"]["out"] = serialized(bad);
        std::string text;
        serializeJson(doc, text);
        JsonDocument back = parsed(text);
        const ss::Journal read = ss::decodeJournal(back.as<JsonObjectConst>());
        CHECK_MSG(read.reportDue && read.lookDue && read.reportOut == 0u && read.lookOut == 0u, "out %s: %s", bad,
                  text.c_str());
      }
      for (const char *kt : {"1.5", "\"7\"", "4294967296", "true"}) {
        JsonDocument other = parsed((std::string("{\"req\":5,\"ph\":0,\"kt\":") + kt + "}").c_str());
        CHECK_MSG(ss::decodeJournal(other.as<JsonObjectConst>()).keptTaken == 0u, "kt %s", kt);
      }
      // A time from which the record is whole that does not read: the record is lost, as of the
      // start that reads it.
      for (const char *hf : {"1.5", "\"7\"", "4294967296", "-1", "true", "null"}) {
        JsonDocument other = parsed((std::string("{\"req\":5,\"ph\":0,\"ans\":9,\"hf\":") + hf + "}").c_str());
        CHECK_MSG(ss::decodeJournal(other.as<JsonObjectConst>()).historyFrom ==
                      (strcmp(hf, "null") == 0 ? 0u : ss::HISTORY_FROM_UNKNOWN),
                  "hf %s", hf);
      }
    }

    // The longest journal there can be fits the client's buffer.
    {
      ss::Journal longest;
      longest.requestId = 0xFFFFFFFFu;
      longest.phase = ss::JOURNAL_WRITING;
      longest.controller = 247;
      longest.readFunction = 4;
      longest.answeredId = 0xFFFFFFFFu;
      longest.waitingId = 0xFFFFFFFFu;
      longest.reportDue = true;
      longest.reportId = 0xFFFFFFFFu;
      longest.reportEpoch = 0xFFFFFFFFu;
      ss::ProgramResult &result = longest.report;
      ss::clearResult(&result);
      result.outcome = ss::OUTCOME_LAST;
      result.restart = ss::RESTART_STATUS_LAST;
      result.followUp = true;
      result.wroteAny = true;
      result.scale = ss::SCALE_96667;
      result.liveScale = ss::SCALE_96667;
      result.refusals = 0xFFFFFFFFul;
      result.profileErrors = 0xFFFF;
      result.notes = 0xFFFF;
      result.probes = 0xFF;
      const ss::Profile widest = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
      result.profile = widest;
      result.seen = 0xFF;
      result.loadStateBefore = 0xFF;
      result.loadStateEdit = 0xFF;
      result.loadStateAfter = 0xFF;
      const SimSunSaver fresh;
      ss::buildPlan(snapshotOf(fresh), ss::lifepo4Profile(), ss::SCALE_100, result.entries);
      result.planned = ss::PLAN_ENTRIES;
      for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
        result.entries[i].status = ss::ENTRY_STATUS_LAST;
      }
      // A look holds no plan (a recovery builds none), but the bound does not count on that.
      longest.lookDue = true;
      longest.lookEpoch = 0xFFFFFFFFu;
      longest.look = result;
      longest.reportOut = 0xFFFFFFFFu;
      longest.lookOut = 0xFFFFFFFFu;
      longest.sentId = 0xFFFFFFFFu;
      longest.sentEpoch = 0xFFFFFFFFu;
      longest.lookSentEpoch = 0xFFFFFFFFu;
      longest.keptTaken = 0xFFFFFFFFu;
      longest.historyFrom = 0xFFFFFFFFu;
      JsonDocument file;
      ss::encodeJournal(longest, file.to<JsonObject>());
      CHECK(!file.overflowed());
      const size_t length = measureJson(file);
      CHECK_MSG(length <= ss::JOURNAL_JSON_MAX, "the longest journal is %zu characters", length);
      CHECK_MSG(length + 64 > ss::JOURNAL_JSON_MAX, "the longest journal is %zu characters: the bound is loose", length);
    }

    // A file that is no journal: the client may owe the controller a restart. It holds no journal
    // (holdsJournal()), so the client owes that look to the controller its config names, beside a
    // journal kept aside too (its loadChargerJournal()).
    static const char *const kNoJournals[] = {"{}",
                                              "{\"req\":5}",
                                              "{\"ph\":1}",
                                              "{\"req\":\"5\",\"ph\":1}",
                                              "{\"req\":5,\"ph\":\"1\"}",
                                              "{\"req\":5,\"ph\":3}",
                                              "{\"req\":5,\"ph\":-1}",
                                              "{\"req\":5,\"ph\":1.5}",
                                              "{\"req\":-5,\"ph\":1}",
                                              "{\"req\":4294967296,\"ph\":0}",
                                              "[5,1]",
                                              "null",
                                              "\"journal\""};
    for (size_t i = 0; i < sizeof(kNoJournals) / sizeof(kNoJournals[0]); ++i) {
      JsonDocument file = parsed(kNoJournals[i]);
      const ss::Journal in = ss::decodeJournal(file.as<JsonObjectConst>());
      CHECK_MSG(in.phase == ss::JOURNAL_WRITING && in.requestId == 0, "%s reads as phase %u of request %u", kNoJournals[i],
                (unsigned)in.phase, (unsigned)in.requestId);
      CHECK_MSG(!ss::holdsJournal(file.as<JsonObjectConst>()), "%s holds a journal", kNoJournals[i]);
      CHECK_MSG(journalText(in) == journalText(ss::cautiousJournal()), "%s reads as more than the cautious journal",
                kNoJournals[i]);
    }
    CHECK(!ss::holdsJournal(JsonObjectConst()));
    JsonDocument idle = parsed("{\"req\":0,\"ph\":0,\"more\":true}");
    CHECK_EQ(ss::decodeJournal(idle.as<JsonObjectConst>()).phase, ss::JOURNAL_IDLE);
    CHECK(ss::holdsJournal(idle.as<JsonObjectConst>()));
    // Every journal that encodeJournal() writes holds one, the cautious journal among them: the
    // client's keepUnreadChargerJournal() writes that one for a journal it kept aside, and it names
    // no controller, so that the kept one's look takes its place once that one reads.
    {
      ss::Journal busy = ss::emptyJournal();
      busy.requestId = kRequestId;
      busy.phase = ss::JOURNAL_RESTARTING;
      busy.controller = 7;
      const ss::Journal kinds[] = {ss::emptyJournal(), ss::cautiousJournal(), busy};
      for (const ss::Journal &kind : kinds) {
        const std::string text = journalText(kind);
        JsonDocument file = parsed(text);
        CHECK_MSG(ss::holdsJournal(file.as<JsonObjectConst>()), "%s holds no journal", text.c_str());
        CHECK_MSG(journalText(ss::decodeJournal(file.as<JsonObjectConst>())) == text, "%s reads as another journal",
                  text.c_str());
      }
      for (uint32_t phase = 0; phase <= ss::JOURNAL_PHASE_LAST + 1u; ++phase) {
        JsonDocument file = parsed("{\"req\":5,\"ph\":" + std::to_string(phase) + "}");
        CHECK_EQ(ss::holdsJournal(file.as<JsonObjectConst>()), phase <= ss::JOURNAL_PHASE_LAST);
      }
    }
  }

  // The values as a person reads them.
  {
    const ss::Profile profile = ss::lifepo4Profile();
    static const char *const kWant[ss::PROFILE_FIELDS][2] = {
        {"Absorption voltage", "14.20 V"},      {"Float voltage", "13.50 V"},
        {"Absorption time", "15 min"},          {"High voltage disconnect", "14.45 V"},
        {"High voltage reconnect", "13.60 V"},  {"Low voltage disconnect (LVD)", "13.10 V"},
        {"Low voltage reconnect (LVR)", "13.25 V"}};
    for (uint8_t field = 0; field < ss::PROFILE_FIELDS; ++field) {
      CHECK_TEXT(std::string(ss::profileFieldLabel(field)), std::string(kWant[field][0]));
      CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeProfileField(profile, field, t); }), std::string(kWant[field][1]));
      CHECK(plainAscii(ss::profileFieldLabel(field)));
    }
    CHECK_TEXT(std::string(ss::profileFieldLabel(ss::PROFILE_FIELDS)), std::string("?"));
    CHECK_EQ(ss::profileField(profile, ss::PROFILE_FIELDS), 0);
    ss::Profile odd = profile;
    odd.absorbSeconds = 901;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeProfileField(odd, 2, t); }), std::string("901 s"));
    odd.absorbSeconds = 60;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeProfileField(odd, 2, t); }), std::string("1 min"));
    odd.absorbSeconds = 0;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeProfileField(odd, 2, t); }), std::string("0 min"));
    odd.lvdCv = 5;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeProfileField(odd, 5, t); }), std::string("0.05 V"));
  }
}

// ============================================================================
// The result of a run as JSON
// ============================================================================

static bool sameResult(const ss::ProgramResult &a, const ss::ProgramResult &b) {
  if (a.outcome != b.outcome || a.restart != b.restart || a.scale != b.scale || a.liveScale != b.liveScale ||
      a.planned != b.planned || a.seen != b.seen || a.loadStateBefore != b.loadStateBefore ||
      a.loadStateEdit != b.loadStateEdit || a.loadStateAfter != b.loadStateAfter || a.probes != b.probes ||
      a.wroteAny != b.wroteAny || a.followUp != b.followUp || a.profileErrors != b.profileErrors || a.notes != b.notes ||
      a.refusals != b.refusals || !sameProfile(a.profile, b.profile) || a.batteryRaw != b.batteryRaw ||
      a.loadCurrentRaw != b.loadCurrentRaw || a.dip != b.dip || a.arrayFault != b.arrayFault || a.loadFault != b.loadFault) {
    return false;
  }
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    const ss::PlanEntry &x = a.entries[i];
    const ss::PlanEntry &y = b.entries[i];
    if (x.item != y.item || x.status != y.status || x.before != y.before || x.target != y.target || x.found != y.found) {
      return false;
    }
  }
  return true;
}

static std::string wireOf(const ss::ProgramResult &result) {
  JsonDocument doc;
  ss::encodeProgramResult(result, doc.to<JsonObject>());
  CHECK(!doc.overflowed());
  std::string wire;
  serializeJson(doc, wire);
  return wire;
}

static bool decodes(const std::string &wire, ss::ProgramResult *result) {
  JsonDocument doc = parsed(wire);
  return ss::decodeProgramResult(doc.as<JsonObjectConst>(), result);
}

// The way of a result: from the client in a note, into the server's file, and out of it again.
static void checkRoundTrip(const ss::ProgramResult &result, const char *what) {
  const std::string wire = wireOf(result);
  CHECK_MSG(plainAscii(wire.c_str()), "%s", what);
  ss::ProgramResult decoded;
  memset(&decoded, 0x5A, sizeof(decoded));
  CHECK_MSG(decodes(wire, &decoded), "%s: its own result does not decode: %s", what, wire.c_str());
  CHECK_MSG(sameResult(decoded, result), "%s: the result changed on its way: %s", what, wire.c_str());
  CHECK_MSG(wireOf(decoded) == wire, "%s: encoded again it reads differently", what);
}

template <typename Change>
static std::string changed(const std::string &wire, Change change) {
  JsonDocument doc = parsed(wire);
  change(doc.as<JsonObject>());
  std::string out;
  serializeJson(doc, out);
  return out;
}

static void checkUnreadable(const std::string &wire, const char *what) {
  ss::ProgramResult decoded;
  memset(&decoded, 0x5A, sizeof(decoded));
  CHECK_MSG(!decodes(wire, &decoded), "%s: read as a result", what);
  ss::ProgramResult cleared;
  ss::clearResult(&cleared);
  CHECK_MSG(sameResult(decoded, cleared), "%s: not read, and something of it was left behind", what);
}

static std::string describedAs(const ss::ProgramResult &result, JsonDocument *page) {
  ss::describeProgramResult(result, page->to<JsonObject>());
  CHECK(!page->overflowed());
  std::string shown;
  serializeJson(*page, shown);
  CHECK(plainAscii(shown.c_str()));
  return shown;
}

static void testResultJson() {
  Station quiet;
  const ss::ProgramResult programmed = quiet.run();
  CHECK_EQ(programmed.outcome, ss::OUTCOME_PROGRAMMED);

  // The note a client sends.
  {
    JsonDocument note;
    JsonObject body = note.to<JsonObject>();
    body["c"] = "dev:860322068012345";
    body["st"] = "chg-prog";
    body["epoch"] = 1795500042u;
    body["req"] = kRequestId;
    ss::encodeProgramResult(programmed, body);
    body["_sv"] = 1;
    body["fv"] = "2.2.16";
    CHECK(!note.overflowed());
    std::string wire;
    serializeJson(note, wire);
    // The client's note buffer is 2048 bytes.
    CHECK_MSG(wire.size() < 640, "the note is %zu bytes", wire.size());
    CHECK(plainAscii(wire.c_str()));
    CHECK(body["c"] == "dev:860322068012345");  // what was there stays
    CHECK(body["st"] == "chg-prog");
    CHECK_HAS(wire, "\"play\":1,\"o\":1,\"rs\":1,\"w\":true,\"sc\":[1,1],\"rf\":0,\"pe\":0,\"nt\":1,\"pb\":");
    CHECK_HAS(wire, "\"p\":[1420,1350,900,1445,1360,1310,1325]");
    CHECK_HAS(wire, "\"sn\":15,\"m\":\"");
    CHECK_HAS(wire, "\"ld\":[1,1,1]");
    CHECK_HASNT(wire, "\"fu\"");
    const char *plan = body["en"].as<const char *>();
    CHECK(plan != nullptr && strlen(plan) == (size_t)ss::PLAN_ENTRIES * ss::PROGRAM_ENTRY_HEX_CHARS);
    // EV_eq comes first and was 0 already: item, status "already set", and three times 0.
    char first[17];
    snprintf(first, sizeof(first), "%02X%02X000000000000", (unsigned)ss::I_EV_EQ, (unsigned)ss::ENTRY_UNCHANGED);
    CHECK(plan != nullptr && strncmp(plan, first, 16) == 0);
    const char *readings = body["m"].as<const char *>();
    CHECK(readings != nullptr && strlen(readings) == 20);

    JsonDocument received = parsed(wire);
    ss::ProgramResult decoded;
    CHECK(ss::decodeProgramResult(received.as<JsonObjectConst>(), &decoded));
    CHECK(sameResult(decoded, programmed));
    CHECK_EQ(received["req"].as<uint32_t>(), kRequestId);
  }
  CHECK_EQ(ss::PROGRAM_LAYOUT, 1);

  // Every kind of result makes the round trip.
  checkRoundTrip(programmed, "programmed");
  {
    const ss::ProgramResult unchanged = quiet.run();
    CHECK_EQ(unchanged.outcome, ss::OUTCOME_UNCHANGED);
    checkRoundTrip(unchanged, "unchanged");
    CHECK_HASNT(wireOf(unchanged), "\"w\"");
  }
  {
    Station station;
    station.sim.regs[0x0008] = station.sim.volts(12.80);
    const ss::ProgramResult refused = station.run(ss::lifepo4Profile(), false);
    CHECK_EQ(refused.refusals, ss::REFUSE_BATTERY_LOW | ss::REFUSE_LOAD_CURRENT);
    checkRoundTrip(refused, "refused by the run");
    CHECK_HASNT(wireOf(refused), "\"en\"");  // it made no plan
  }
  {
    ss::ProgramResult result;
    ss::refusedResult(ss::lifepo4Profile(), ss::PROFILE_LVD | ss::PROFILE_GRID, ss::REFUSE_PROFILE | ss::REFUSE_NOT_BUILT, &result);
    checkRoundTrip(result, "refused by the client");
    ss::interruptedResult(&result);
    checkRoundTrip(result, "interrupted");
  }
  {
    // A recovery that found the controller waiting.
    Station station;
    station.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    station.programmer.startRecovery(true);
    station.drive();
    checkRoundTrip(station.programmer.result(), "a recovery");
  }
  {
    // A run whose restart found no answer: the client owes the controller another look. (A short
    // timeout, so that BACK_PROBES ends the wait and not the time limit.)
    Station station;
    station.master.responseTimeoutMs = 300;
    station.bus.before = [&station](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('w') > 0) {
        station.sim.powered = false;
      }
    };
    const ss::ProgramResult open = station.run();
    CHECK(open.followUp);
    CHECK_EQ(open.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(open.probes, ss::BACK_PROBES);
    checkRoundTrip(open, "restart not confirmed");
    CHECK_HAS(wireOf(open), "\"fu\":true");
    CHECK_HAS(wireOf(open), "\"pb\":20");
  }
  // Every value a field can take.
  for (uint8_t outcome = 1; outcome <= ss::OUTCOME_LAST; ++outcome) {
    for (uint8_t restart = 0; restart <= ss::RESTART_STATUS_LAST; ++restart) {
      ss::ProgramResult result = programmed;
      result.outcome = outcome;
      result.restart = restart;
      result.followUp = (outcome + restart) % 2 == 0;
      result.wroteAny = outcome % 2 == 0;
      result.scale = (uint8_t)(outcome % 3);
      result.liveScale = (uint8_t)(restart % 3);
      checkRoundTrip(result, "an outcome with a restart status");
    }
  }
  for (uint8_t status = 0; status <= ss::ENTRY_STATUS_LAST; ++status) {
    ss::ProgramResult result = programmed;
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      result.entries[i].status = (uint8_t)((status + i) % (ss::ENTRY_STATUS_LAST + 1));
      result.entries[i].found = (uint16_t)(0xFFFF - i * 257u);
      result.entries[i].before = (uint16_t)(i * 4099u);
    }
    checkRoundTrip(result, "entries of every status");
  }
  {
    ss::ProgramResult result = programmed;
    result.refusals = 0xFFFFFFFFul;
    result.notes = 0xFFFF;
    result.profileErrors = 0xFFFF;
    result.seen = ss::SEEN_BATTERY | ss::SEEN_LOAD_CURRENT | ss::SEEN_DIP | ss::SEEN_FAULTS;
    result.probes = 0xFF;
    result.loadStateBefore = 0;
    result.loadStateEdit = ss::LOAD_STATE_OTHER;
    result.loadStateAfter = ss::LOAD_STATE_NOT_READ;
    const ss::Profile top = {0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF, 0xFFFF};
    result.profile = top;
    result.batteryRaw = 0xFFFF;
    result.loadCurrentRaw = 0x8000;
    result.dip = 0x00FF;
    result.arrayFault = 0xABCD;
    result.loadFault = 0x0123;
    checkRoundTrip(result, "the highest values");
    ss::ProgramResult low;
    ss::clearResult(&low);
    low.outcome = ss::OUTCOME_NO_LINK;
    checkRoundTrip(low, "nothing but an outcome");
    // Each reading keeps its place.
    for (uint8_t word = 0; word < 5; ++word) {
      ss::ProgramResult one = low;
      one.seen = (uint8_t)(1u << (word < 3 ? word : 3));
      (word == 0 ? one.batteryRaw : word == 1 ? one.loadCurrentRaw : word == 2 ? one.dip : word == 3 ? one.arrayFault : one.loadFault) =
          (uint16_t)(0x1111u * (word + 1u));
      checkRoundTrip(one, "one reading");
    }
    for (uint8_t field = 0; field < ss::PROFILE_FIELDS; ++field) {
      ss::ProgramResult one = low;
      uint16_t *fields[ss::PROFILE_FIELDS] = {&one.profile.absorbCv, &one.profile.floatCv, &one.profile.absorbSeconds,
                                              &one.profile.hvdCv,    &one.profile.hvrCv,   &one.profile.lvdCv,
                                              &one.profile.lvrCv};
      *fields[field] = (uint16_t)(1000u + field);
      checkRoundTrip(one, "one value of the request");
      CHECK_EQ(ss::profileField(one.profile, field), 1000u + field);
    }
  }

  // What is no result is not read as one, and leaves nothing behind.
  const std::string wire = wireOf(programmed);
  {
    JsonDocument none;
    ss::ProgramResult decoded;
    memset(&decoded, 0x5A, sizeof(decoded));
    CHECK(!ss::decodeProgramResult(none.as<JsonObjectConst>(), &decoded));
    CHECK_EQ(decoded.outcome, ss::OUTCOME_NONE);
    CHECK_EQ(decoded.loadStateEdit, ss::LOAD_STATE_NOT_READ);
  }
  checkUnreadable("{}", "an empty object");
  checkUnreadable("[1,2]", "an array");
  checkUnreadable(changed(wire, [](JsonObject o) { o.remove("play"); }), "no layout");
  checkUnreadable(changed(wire, [](JsonObject o) { o["play"] = 2; }), "a newer layout");
  checkUnreadable(changed(wire, [](JsonObject o) { o["play"] = 0; }), "layout 0");
  checkUnreadable(changed(wire, [](JsonObject o) { o["play"] = "1"; }), "the layout as text");
  checkUnreadable(changed(wire, [](JsonObject o) { o.remove("o"); }), "no outcome");
  checkUnreadable(changed(wire, [](JsonObject o) { o["o"] = 0; }), "the outcome of no run");
  checkUnreadable(changed(wire, [](JsonObject o) { o["o"] = ss::OUTCOME_LAST + 1; }), "an outcome of a newer client");
  checkUnreadable(changed(wire, [](JsonObject o) { o["o"] = -1; }), "a negative outcome");
  checkUnreadable(changed(wire, [](JsonObject o) { o["o"] = "1"; }), "the outcome as text");
  checkUnreadable(changed(wire, [](JsonObject o) { o.remove("rs"); }), "no restart status");
  checkUnreadable(changed(wire, [](JsonObject o) { o["rs"] = ss::RESTART_STATUS_LAST + 1; }), "a restart status of a newer client");
  checkUnreadable(changed(wire, [](JsonObject o) { o.remove("p"); }), "no values");
  checkUnreadable(changed(wire, [](JsonObject o) { o["p"].remove(6); }), "six values");
  checkUnreadable(changed(wire, [](JsonObject o) { o["p"].add(1); }), "eight values");
  checkUnreadable(changed(wire, [](JsonObject o) { o["p"][3] = "1445"; }), "a value as text");
  checkUnreadable(changed(wire, [](JsonObject o) { o["p"][3] = 65536; }), "a value above a word");
  checkUnreadable(changed(wire, [](JsonObject o) { o["p"][3] = -1; }), "a negative value");
  checkUnreadable(changed(wire, [](JsonObject o) { o["p"][3] = 14.45; }), "a value with a fraction");
  checkUnreadable(changed(wire, [](JsonObject o) { o["m"] = "0123456789ABCDEF012"; }), "readings one digit short");
  checkUnreadable(changed(wire, [](JsonObject o) { o["m"] = "0123456789ABCDEF01234"; }), "readings one digit long");
  checkUnreadable(changed(wire, [](JsonObject o) { o["m"] = "0123456789ABCDEF012G"; }), "readings with a letter that is no digit");
  checkUnreadable(changed(wire, [](JsonObject o) { o["m"] = ""; }), "empty readings");
  for (size_t at = 0; at < (size_t)ss::PLAN_ENTRIES * ss::PROGRAM_ENTRY_HEX_CHARS; at += 7) {
    checkUnreadable(changed(wire, [at](JsonObject o) {
                      std::string plan = o["en"].as<std::string>();
                      plan[at] = 'x';
                      o["en"] = plan;
                    }),
                    "a plan with a letter that is no digit");
  }
  checkUnreadable(changed(wire, [](JsonObject o) { o["en"] = o["en"].as<std::string>().substr(1); }), "a plan one digit short");
  checkUnreadable(changed(wire, [](JsonObject o) { o["en"] = o["en"].as<std::string>() + "0"; }), "a plan one digit long");
  checkUnreadable(changed(wire, [](JsonObject o) { o["en"] = o["en"].as<std::string>().substr(16); }), "a plan one register short");
  checkUnreadable(changed(wire, [](JsonObject o) { o["en"] = ""; }), "an empty plan");
  {
    // A register the plan does not name, one this code does not know, and a status it has no name for.
    char pair[3];
    snprintf(pair, sizeof(pair), "%02X", (unsigned)ss::I_ADC_VB_F);
    const std::string notPlanned = pair;
    for (size_t entry = 0; entry < ss::PLAN_ENTRIES; entry += 4) {
      const size_t at = entry * ss::PROGRAM_ENTRY_HEX_CHARS;
      checkUnreadable(changed(wire, [at, &notPlanned](JsonObject o) {
                        std::string plan = o["en"].as<std::string>();
                        plan.replace(at, 2, notPlanned);
                        o["en"] = plan;
                      }),
                      "a plan with a register it does not name");
      checkUnreadable(changed(wire, [at](JsonObject o) {
                        std::string plan = o["en"].as<std::string>();
                        plan.replace(at, 2, "FF");
                        o["en"] = plan;
                      }),
                      "a plan with a register this code does not know");
      checkUnreadable(changed(wire, [at](JsonObject o) {
                        char unknown[3];
                        snprintf(unknown, sizeof(unknown), "%02X", (unsigned)(ss::ENTRY_STATUS_LAST + 1));
                        std::string plan = o["en"].as<std::string>();
                        plan.replace(at + 2, 2, unknown);
                        o["en"] = plan;
                      }),
                      "a plan with a status this code has no name for");
    }
  }

  // What a result leaves out, or says in a way this code does not know, reads as "not known".
  {
    ss::ProgramResult decoded;
    CHECK(decodes(changed(wire, [](JsonObject o) { o.remove("sc"); }), &decoded));
    CHECK_EQ(decoded.scale, ss::SCALE_UNKNOWN);
    CHECK_EQ(decoded.liveScale, ss::SCALE_UNKNOWN);
    CHECK_EQ(decoded.planned, ss::PLAN_ENTRIES);  // the rest is read
    CHECK(decodes(changed(wire, [](JsonObject o) { o["sc"].add(1); }), &decoded));
    CHECK_EQ(decoded.scale, ss::SCALE_UNKNOWN);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["sc"][0] = 3; o["sc"][1] = "1"; }), &decoded));
    CHECK_EQ(decoded.scale, ss::SCALE_UNKNOWN);
    CHECK_EQ(decoded.liveScale, ss::SCALE_UNKNOWN);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["sc"][0] = 2; o["sc"][1] = 1; }), &decoded));
    CHECK_EQ(decoded.scale, ss::SCALE_96667);
    CHECK_EQ(decoded.liveScale, ss::SCALE_100);

    CHECK(decodes(changed(wire, [](JsonObject o) { o.remove("m"); }), &decoded));
    CHECK_EQ(decoded.seen, 0);  // without the words nothing was seen, whatever "sn" says
    CHECK_EQ(decoded.batteryRaw, 0);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["sn"] = 0xF5; }), &decoded));
    CHECK_EQ(decoded.seen, 0x05);
    CHECK_EQ(decoded.batteryRaw, programmed.batteryRaw);
    CHECK(decodes(changed(wire, [](JsonObject o) { o.remove("sn"); }), &decoded));
    CHECK_EQ(decoded.seen, 0);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["sn"] = "15"; }), &decoded));
    CHECK_EQ(decoded.seen, 0);

    CHECK(decodes(changed(wire, [](JsonObject o) { o.remove("ld"); }), &decoded));
    CHECK_EQ(decoded.loadStateBefore, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(decoded.loadStateAfter, ss::LOAD_STATE_NOT_READ);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["ld"][1] = 256; o["ld"][2] = "1"; }), &decoded));
    CHECK_EQ(decoded.loadStateBefore, 1);
    CHECK_EQ(decoded.loadStateEdit, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(decoded.loadStateAfter, ss::LOAD_STATE_NOT_READ);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["ld"].add(1); }), &decoded));
    CHECK_EQ(decoded.loadStateBefore, ss::LOAD_STATE_NOT_READ);

    CHECK(decodes(changed(wire, [](JsonObject o) { o.remove("rf"); o.remove("pe"); o.remove("nt"); o.remove("pb"); }), &decoded));
    CHECK_EQ(decoded.refusals, 0);
    CHECK_EQ(decoded.profileErrors, 0);
    CHECK_EQ(decoded.notes, 0);
    CHECK_EQ(decoded.probes, 0);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["rf"] = "1"; o["pe"] = 65536; o["nt"] = -1; o["pb"] = 256; }), &decoded));
    CHECK_EQ(decoded.refusals, 0);
    CHECK_EQ(decoded.profileErrors, 0);
    CHECK_EQ(decoded.notes, 0);
    CHECK_EQ(decoded.probes, 0);
    // Bits of a newer client are kept, and shown as "no text for".
    CHECK(decodes(changed(wire, [](JsonObject o) { o["rf"] = 0x80000001ul; o["pe"] = 0x8001; o["nt"] = 0x8001; }), &decoded));
    CHECK_EQ(decoded.refusals, 0x80000001ul);
    CHECK_EQ(decoded.profileErrors, 0x8001);
    CHECK_EQ(decoded.notes, 0x8001);

    CHECK(decodes(changed(wire, [](JsonObject o) { o["fu"] = 1; o["w"] = "true"; }), &decoded));
    CHECK(!decoded.followUp);
    CHECK(!decoded.wroteAny);
    CHECK(decodes(changed(wire, [](JsonObject o) { o["fu"] = true; o.remove("w"); }), &decoded));
    CHECK(decoded.followUp);
    CHECK(!decoded.wroteAny);
    CHECK(decodes(changed(wire, [](JsonObject o) { o.remove("en"); }), &decoded));
    CHECK_EQ(decoded.planned, 0);
    CHECK_EQ(decoded.entries[3].target, 0);
    // Members this code does not know are ignored.
    CHECK(decodes(changed(wire, [](JsonObject o) { o["zz"] = "new"; o["c"] = "dev:1"; }), &decoded));
    CHECK(sameResult(decoded, programmed));
  }

  // Which result a server keeps for a client. Without the times the results came with (a file
  // written before the server kept them), by the times the server took. The latest time as sent
  // that ordered (`o`) says nothing without the time the new one came with.
  for (const uint32_t o : {0u, 1u, 1700000000u, 0xFFFFFFFFu}) {
    CHECK(ss::programResultReplaces(false, 0, o, 0.0, 0, 0, 0.0, 0));
    CHECK(ss::programResultReplaces(false, 500, o, 9.0e9, 0, 1, 0.0, 0));
    CHECK(ss::programResultReplaces(true, 500, o, 1700000000.0, 0, 501, 1600000000.0, 0));  // a newer request, whatever the times
    CHECK(ss::programResultReplaces(true, 500, o, 1700000000.0, 0, 501, 0.0, 0));
    CHECK(!ss::programResultReplaces(true, 500, o, 1700000000.0, 0, 499, 1800000000.0, 0));  // an older one, whatever the times
    CHECK(!ss::programResultReplaces(true, 500, o, 0.0, 0, 499, 1800000000.0, 0));
    CHECK(ss::programResultReplaces(true, 500, o, 1700000000.0, 0, 500, 1700000600.0, 0));  // the second report of a request
    CHECK(ss::programResultReplaces(true, 500, o, 1700000000.0, 0, 500, 1700000000.0, 0));  // the same report again
    CHECK(!ss::programResultReplaces(true, 500, o, 1700000600.0, 0, 500, 1700000000.0, 0)); // its first report, arriving late
    CHECK(!ss::programResultReplaces(true, 500, o, 1700000600.0, 0, 500, 0.0, 0));          // one without a time
    CHECK(ss::programResultReplaces(true, 500, o, 0.0, 0, 500, 0.0, 0));
    CHECK(ss::programResultReplaces(true, 0xFFFFFFFEu, o, 0.0, 0, 0xFFFFFFFFu, 0.0, 0));
    CHECK(!ss::programResultReplaces(true, 0xFFFFFFFFu, o, 0.0, 0, 0, 9.0e9, 0));
  }
  // With them. The client sends each later result of a request with a later time than the last,
  // and that time orders them, whatever time the server takes either one for.
  {
    const double t = 1700000000.0;
    const uint32_t ut = 1700000000u;
    // None ordered yet, an earlier result of the request ordered, or the one kept orders.
    for (const uint32_t o : {0u, ut - 100, ut}) {
      // The second result comes with a time the server does not take (reportCheckTime() gives 0:
      // its clock went back by more than a day, say), and is the later one all the same.
      CHECK(ss::programResultReplaces(true, 500, o, t, ut, 500, 0.0, ut + 1));
      CHECK(ss::programResultReplaces(true, 500, o, 0.0, ut, 500, 0.0, ut + 1));
      CHECK(ss::resultFollows(o, t, ut, 0.0, ut + 1));
      CHECK(ss::resultFollows(o, t, ut, 0.0, ut));      // the same result again
      CHECK(!ss::resultFollows(o, t, ut, 0.0, ut - 1)); // an earlier one, arriving late
      CHECK(!ss::programResultReplaces(true, 500, o, t, ut, 500, t - 1.0, ut - 1));
      CHECK(!ss::programResultReplaces(true, 500, o, t, ut, 500, 9.0e9, ut - 1));  // whatever the server takes its time for
      CHECK(ss::programResultReplaces(true, 500, o, t, ut, 500, t + 600.0, ut + 600));
      // A newer request, an older one: by the request, whatever the times.
      CHECK(ss::programResultReplaces(true, 500, o, t, ut, 501, 0.0, 1));
      CHECK(!ss::programResultReplaces(true, 500, o, t, ut, 499, t + 600.0, ut + 600));
      // Either time missing: the times the server took.
      CHECK(!ss::resultFollows(o, t, 0, 0.0, ut + 1));
      CHECK(!ss::resultFollows(o, t, ut, 0.0, 0));
      CHECK(ss::resultFollows(o, t, 0, t, 0));
      CHECK(ss::resultFollows(o, t, ut, t + 1.0, 0));  // a later one by the server's times, sent without a whole second
      CHECK(!ss::resultFollows(o, t, ut, t - 1.0, 0));
    }
    // The thirty-second review's cases. A result sent before the latest time that ordered does
    // not take the place of the one kept, though the server takes the time of neither now (its
    // clock went back by more than a day), or takes the old one's and not the kept one's (a
    // follow-up that came with a time the server did not take, after a result whose time it took).
    CHECK(!ss::resultFollows(ut, 0.0, ut, 0.0, ut - 1));      // the clock went back
    CHECK(!ss::resultFollows(ut, 0.0, ut + 1, t, ut));        // the follow-up's time not taken: the first one sent again
    CHECK(!ss::resultFollows(ut, 0.0, ut + 1, t, ut - 1));    // or one before it
    CHECK(!ss::programResultReplaces(true, 500, ut, 0.0, ut + 1, 500, t, ut));
    CHECK(ss::programResultReplaces(true, 500, 0, 0.0, ut + 1, 500, t, ut));  // nothing ordered: the times decide
    CHECK(!ss::resultFollows(ut, 0.0, 0, t, ut - 1));         // also after one kept without a time as it came
    CHECK(!ss::resultFollows(ut, 9.0e9, 0, 9.0e9, ut - 1));
    CHECK(ss::resultFollows(ut, 0.0, 0, t, ut));              // not before it: the times decide
    CHECK(ss::resultFollows(ut, t, 0, t, 0));                 // nor does it say anything without the new one's
    // The one kept did not order, and the server does not take its time: one far ahead that a
    // client's clock gave, which holds nothing back. A result the server takes the time of puts
    // it right, though it was sent with an earlier time, when it was sent after the latest time
    // that ordered. One whose time it does not take does not: an older result sent again, of a
    // client whose clock was ahead all along.
    for (const uint32_t o : {0u, ut - 1}) {
      CHECK(ss::resultFollows(o, 0.0, 0xF0000000u, t, ut));
      CHECK(ss::programResultReplaces(true, 500, o, 0.0, 0xF0000000u, 500, t, ut));
      CHECK(ss::programResultReplaces(true, 500, o, 0.0, 0xF0000000u, 500, 0.0, 0xF0000001u));
      CHECK(!ss::resultFollows(o, 0.0, 0xF0000001u, 0.0, 0xF0000000u));
    }
    CHECK(!ss::resultFollows(ut, 0.0, 0xF0000000u, t, ut));      // the one that ordered, sent again
    CHECK(!ss::resultFollows(ut, 0.0, 0xF0000000u, t, ut - 1));  // one before it
    CHECK(ss::resultFollows(ut, 0.0, 0xF0000000u, t, ut + 1));   // one after it puts the far one right
    CHECK(!ss::resultFollows(0xF0000000u, 0.0, 0xF0000000u, t, ut));  // one that ordered is never put right
    // The one kept did not order, and the server takes its time now (one that came while its
    // clock was not set): sent earlier, a result does not take its place.
    CHECK(!ss::resultFollows(0, t, ut, t - 1.0, ut - 1));
    CHECK(!ss::resultFollows(0, t, ut, 0.0, ut - 1));

    // The latest time as sent that orders the results that follow.
    const double now = t + 60.0;
    CHECK_EQ(ss::resultOrderedSent(0, t, ut, now), ut);            // taken while the server's clock was set
    CHECK_EQ(ss::resultOrderedSent(ut - 9, t, ut, now), ut);
    CHECK_EQ(ss::resultOrderedSent(ut, t, ut, now), ut);            // the same one again
    CHECK_EQ(ss::resultOrderedSent(ut + 9, t, ut, now), ut + 9);    // never earlier than one before
    CHECK_EQ(ss::resultOrderedSent(0, t, ut, 0.0), 0);              // taken while it was not: it may be any time ahead
    CHECK_EQ(ss::resultOrderedSent(ut - 9, t, ut, 0.0), ut - 9);
    CHECK_EQ(ss::resultOrderedSent(0, t, ut, ss::REPORT_EARLIEST_EPOCH - 1.0), 0);
    CHECK_EQ(ss::resultOrderedSent(0, t, ut, ss::REPORT_EARLIEST_EPOCH), ut);
    CHECK_EQ(ss::resultOrderedSent(0, 0.0, ut, now), 0);            // not taken
    CHECK_EQ(ss::resultOrderedSent(ut - 9, 0.0, ut, now), ut - 9);  // a follow-up not taken: the one before still orders
    CHECK_EQ(ss::resultOrderedSent(ut - 9, 0.0, ut, 0.0), ut - 9);  // whatever the server's clock does
    CHECK_EQ(ss::resultOrderedSent(0, t, 0, now), 0);               // without a time as it came: orders nothing
    CHECK_EQ(ss::resultOrderedSent(ut, t, 0, now), ut);
    // For a request: the times of the results kept before it count only for one of the same request.
    CHECK_EQ(ss::programResultOrderedSent(true, 500, ut, 500, 0.0, ut + 1, now), ut);
    CHECK_EQ(ss::programResultOrderedSent(true, 500, ut, 501, 0.0, ut + 1, now), 0);
    CHECK_EQ(ss::programResultOrderedSent(true, 500, ut, 501, t, ut + 1, now), ut + 1);
    CHECK_EQ(ss::programResultOrderedSent(true, 500, ut, 501, t, ut - 5, now), ut - 5);  // a newer request's, sent earlier
    CHECK_EQ(ss::programResultOrderedSent(false, 500, ut, 500, 0.0, ut + 1, now), 0);
    CHECK_EQ(ss::programResultOrderedSent(false, 500, 0, 500, t, ut, now), ut);
    CHECK_EQ(ss::programResultOrderedSent(true, 500, 0, 500, 0.0, ut + 1, now), 0);

    // As the server keeps them (handleChargerProgramResult()): results of one request, each with
    // the time it came with, judged by the server's clock as it comes, and the one kept judged
    // again by the clock then.
    struct Kept {
      bool valid;
      double epoch;
      uint32_t sent;
      uint32_t orderedSent;
      int which;
    };
    auto arrive = [](Kept &kept, int which, uint32_t epoch, double serverNow) {
      const double madeAt = ss::reportCheckTime(epoch, serverNow);
      if (kept.valid &&
          !ss::resultFollows(kept.orderedSent, ss::reportCheckTime(kept.epoch, serverNow), kept.sent, madeAt, epoch)) {
        return false;
      }
      kept.orderedSent = ss::resultOrderedSent(kept.valid ? kept.orderedSent : 0u, madeAt, epoch, serverNow);
      kept = Kept{true, madeAt, epoch, kept.orderedSent, which};
      return true;
    };
    const uint32_t T = 1795600000u;
    const uint32_t day = 86400u;
    {
      // The server's clock goes back by more than a day: the first result sent again stays behind
      // the second. Before the review, it took its place.
      Kept kept = {};
      CHECK(arrive(kept, 1, T - 600, T));
      CHECK(arrive(kept, 2, T - 60, T));
      CHECK(!arrive(kept, 1, T - 600, T - 3.0 * day));
      CHECK(arrive(kept, 2, T - 60, T - 3.0 * day));  // the same one again
      CHECK(!arrive(kept, 1, T - 600, T - 3.0 * day));
      CHECK(!arrive(kept, 1, T - 600, 0.0));  // or the clock was lost
      CHECK(!arrive(kept, 1, T - 600, T));    // or is right again
      CHECK(arrive(kept, 3, T + 60, T - 3.0 * day));  // a later one comes after it all the same
      CHECK(!arrive(kept, 2, T - 60, T - 3.0 * day));
      CHECK(!arrive(kept, 2, T - 60, T));
      CHECK_EQ(kept.which, 3);
    }
    {
      // A follow-up the server does not take the time of (the client's clock two days ahead), after
      // a result whose time it took: the first result sent again stays behind it. Before the review,
      // it took its place ("Not proven" over "Programmed").
      Kept kept = {};
      CHECK(arrive(kept, 1, T - 60, T));
      CHECK(arrive(kept, 2, T + 2 * day, T));
      CHECK(kept.epoch == 0.0);  // shown as not known
      CHECK(!arrive(kept, 1, T - 60, T));
      CHECK(!arrive(kept, 1, T - 60, T + 3.0 * day));  // whatever the clock does
      CHECK(!arrive(kept, 1, T - 60, T - 3.0 * day));
      CHECK(arrive(kept, 2, T + 2 * day, T));
      // A later result that a client sends with its clock right again, and a time it had to
      // start again (a journal it could not read), puts the follow-up's time right: it was sent
      // after the result whose time ordered.
      CHECK(arrive(kept, 3, T + 60, T + 120.0));
      CHECK_EQ(kept.which, 3);
      CHECK(!arrive(kept, 1, T - 60, T + 120.0));
      CHECK(!arrive(kept, 1, T - 60, T - 3.0 * day));
      CHECK(arrive(kept, 4, T + 600, T - 3.0 * day));  // and a later one follows it
      CHECK_EQ(kept.which, 4);
    }
    {
      // A result sent while the server's clock was not set, a month ahead: a later one sent with a
      // time the server takes puts it right once the clock is set, and then orders.
      Kept kept = {};
      CHECK(arrive(kept, 1, T + 30 * day, 0.0));
      CHECK(kept.epoch == (double)(T + 30 * day) && kept.orderedSent == 0);  // nothing to judge it by
      CHECK(arrive(kept, 2, T - 60, T));
      CHECK_EQ(kept.orderedSent, T - 60);
      CHECK(!arrive(kept, 3, T - 600, T));
      CHECK(!arrive(kept, 3, T - 600, T - 3.0 * day));
      // The same when the clock was set and the first one more than a day ahead of it.
      kept = Kept{};
      CHECK(arrive(kept, 1, T + 30 * day, T));
      CHECK(kept.epoch == 0.0 && kept.orderedSent == 0);
      CHECK(arrive(kept, 2, T - 60, T));
      CHECK(!arrive(kept, 3, T - 600, T - 3.0 * day));
      CHECK_EQ(kept.which, 2);
    }
  }

  // For a person: a run that went well.
  {
    JsonDocument page;
    const std::string shown = describedAs(programmed, &page);
    CHECK_MSG(shown.size() < 3200, "the readable result is %zu bytes", shown.size());
    CHECK_EQ(page["o"].as<int>(), ss::OUTCOME_PROGRAMMED);
    CHECK(page["outcome"] == "programmed");
    CHECK(page["good"] == true);
    CHECK(page["text"] == "Programmed: the charger holds the settings and has restarted.");
    CHECK(page["summary"] == "programmed: 15 of 17 registers written, 2 already set");
    CHECK(page["restart"] == "The charger restarted.");
    CHECK(page["followUp"].isNull());
    CHECK(page["battery"] == "13.68 V");
    CHECK(page["load"] == "LOAD output: LOAD_ON before the run, LOAD_ON while the charger waited for its restart, LOAD_ON at the end.");
    CHECK_EQ(page["reasons"].size(), 0);
    CHECK(page["reasons"].is<JsonArrayConst>());  // an empty list, not a missing one
    CHECK_EQ(page["notes"].size(), 1);
    CHECK(has(page["notes"][0].as<const char *>(), "DIP switch 1 is OFF"));
    JsonArrayConst asked = page["asked"];
    CHECK_EQ(asked.size(), ss::PROFILE_FIELDS);
    CHECK_HAS(shown, "\"asked\":[[\"Absorption voltage\",\"14.20 V\"],[\"Float voltage\",\"13.50 V\"],[\"Absorption time\",\"15 min\"],");
    CHECK_HAS(shown, "[\"Low voltage disconnect (LVD)\",\"13.10 V\"],[\"Low voltage reconnect (LVR)\",\"13.25 V\"]]");
    JsonArrayConst registers = page["registers"];
    CHECK_EQ(registers.size(), ss::PLAN_ENTRIES);
    for (size_t i = 0; i < registers.size(); ++i) {
      CHECK_EQ(registers[i].size(), 5);
      CHECK(registers[i][0] == ss::item(programmed.entries[i].item).name);
      CHECK(registers[i][1] == ss::item(programmed.entries[i].item).label);
    }
    CHECK_HAS(shown, "[\"EV_eq\",\"Equalize voltage at 25 C\",\"0 (off)\",\"0 (off)\",\"already set\"]");
    const std::string lvdRow = "[\"EV_lvd\",\"" + std::string(ss::item(ss::I_EV_LVD).label) + "\",\"11.50 V\",\"13.10 V\",\"written\"]";
    CHECK_HAS(shown, lvdRow.c_str());
    CHECK_HAS(shown, "\"900 s (15 min)\",\"written\"]");
  }
  // One that was refused, with the figures behind the reasons.
  {
    Station station;
    station.sim.regs[0x0008] = station.sim.volts(12.80);
    const ss::ProgramResult refused = station.run(ss::lifepo4Profile(), false);
    JsonDocument page;
    const std::string shown = describedAs(refused, &page);
    CHECK(page["outcome"] == "refused");
    CHECK(page["good"] == false);
    CHECK(page["summary"] == "refused");
    CHECK(page["restart"].isNull());
    CHECK(page["battery"] == "12.80 V");
    CHECK_EQ(page["reasons"].size(), 2);
    CHECK(has(page["reasons"][0].as<const char *>(), "(battery 12.80 V, new LVR 13.25 V)"));
    CHECK(has(page["reasons"][1].as<const char *>(), "(0.14 A)"));
    CHECK_EQ(page["registers"].size(), 0);
    CHECK(page["registers"].is<JsonArrayConst>());
    CHECK_EQ(page["asked"].size(), ss::PROFILE_FIELDS);
    CHECK(page["load"] == "LOAD output: LOAD_ON before the run.");
  }
  // Values that are outside the limits: the reason, then what is wrong with each.
  {
    ss::ProgramResult result;
    ss::Profile wanted = ss::lifepo4Profile();
    wanted.lvdCv = 900;
    wanted.absorbSeconds = 30;
    ss::refusedResult(wanted, ss::PROFILE_LVD | ss::PROFILE_TIME, ss::REFUSE_PROFILE, &result);
    JsonDocument page;
    const std::string shown = describedAs(result, &page);
    CHECK_EQ(page["reasons"].size(), 3);
    CHECK(page["reasons"][0] == ss::refusalText(ss::REFUSE_PROFILE));
    CHECK(page["reasons"][1] == ss::profileErrorText(ss::PROFILE_TIME));
    CHECK(page["reasons"][2] == ss::profileErrorText(ss::PROFILE_LVD));
    CHECK(page["battery"].isNull());
    CHECK(page["load"].isNull());
    CHECK_HAS(shown, "[\"Absorption time\",\"30 s\"]");
    CHECK_HAS(shown, "[\"Low voltage disconnect (LVD)\",\"9.00 V\"]");
    CHECK_EQ(page["notes"].size(), 0);
  }
  // A client that restarted: it holds no values, and says what it knows.
  {
    ss::ProgramResult result;
    ss::interruptedResult(&result);
    JsonDocument page;
    describedAs(result, &page);
    CHECK(page["outcome"] == "interrupted");
    CHECK(page["asked"].isNull());
    CHECK_EQ(page["notes"].size(), 1);
    CHECK(page["notes"][0] == "Nothing had been written.");
    CHECK_EQ(page["registers"].size(), 0);
    CHECK(page["restart"].isNull());
  }
  // A look after a run that was cut short, which the charger did not answer: the run may have
  // written, and nothing on the page says that nothing was. A run that could not begin says so.
  {
    Station looking;
    looking.sim.powered = false;
    looking.programmer.startRecovery(false);
    looking.drive();
    JsonDocument page;
    const std::string shown = describedAs(looking.programmer.result(), &page);
    CHECK(page["outcome"] == "interrupted");
    CHECK(page["followUp"] == true);
    CHECK_EQ(page["notes"].size(), 1);
    CHECK(page["notes"][0] == ss::noteText(ss::NOTE_NOT_ANSWERED));
    CHECK(has(page["notes"][0].as<const char *>(), "waits for a restart"));
    CHECK(!has(shown.c_str(), "othing was written") && !has(shown.c_str(), "othing had been written"));
    Station gone;
    gone.sim.powered = false;
    JsonDocument before;
    describedAs(gone.run(), &before);
    CHECK(before["outcome"] == "no link");
    CHECK(has(before["text"].as<const char *>(), "Nothing was written."));
    CHECK(before["followUp"].isNull());
  }
  // The restart is not confirmed, a register lost its word, another was altered, and the
  // battery reading has no proven scale.
  {
    ss::ProgramResult result = programmed;
    result.outcome = ss::OUTCOME_RESTART_FAILED;
    result.restart = ss::RESTART_NO_ANSWER;
    result.followUp = true;
    result.liveScale = ss::SCALE_UNKNOWN;
    result.notes = ss::NOTE_VERIFY_INCOMPLETE | ss::NOTE_SW3_ON;
    result.entries[16].status = ss::ENTRY_LOST;  // EV_lvd
    result.entries[16].found = result.entries[16].before;
    result.entries[15].status = ss::ENTRY_ALTERED;  // EV_lvr
    result.entries[15].found = quiet.sim.setVolts(12.00);
    JsonDocument page;
    const std::string shown = describedAs(result, &page);
    CHECK(page["followUp"] == true);
    CHECK(page["good"] == false);
    CHECK(page["restart"] == "The charger has not answered since the restart command.");
    CHECK_TEXT(page["battery"].as<std::string>(), std::string("13.23 V or 13.68 V: how this charger encodes its live readings is not proven"));
    CHECK_EQ(page["notes"].size(), 2);
    CHECK(has(page["notes"][0].as<const char *>(), "DIP switch 3 is ON"));
    CHECK(has(page["notes"][1].as<const char *>(), "Not every register could be read again"));
    CHECK_HAS(shown, "\"11.50 V\",\"13.10 V\",\"lost after the restart: it holds 11.50 V\"]");
    CHECK_HAS(shown, "\"12.60 V\",\"13.25 V\",\"altered by the charger: read back as 12.00 V, and not read again\"]");
    CHECK(!has(shown.c_str(), "altered by the charger: it holds"));
    CHECK(page["summary"] == "restart failed: 13 of 17 registers written, 2 already set");
  }
  // Bits a newer client set are shown, as what they are.
  {
    ss::ProgramResult result = programmed;
    result.outcome = ss::OUTCOME_REFUSED;
    result.refusals = 0x80000000ul | ss::REFUSE_FAULT;
    result.profileErrors = 0x8000;
    result.notes = 0x8000;
    result.arrayFault = 0x0001;
    result.loadFault = 0x0002;
    JsonDocument page;
    describedAs(result, &page);
    CHECK_EQ(page["reasons"].size(), 3);
    CHECK(has(page["reasons"][0].as<const char *>(), "(array faults 0x0001, load faults 0x0002)"));
    CHECK(has(page["reasons"][1].as<const char *>(), "no text for"));
    CHECK(has(page["reasons"][2].as<const char *>(), "no text for"));
    CHECK_EQ(page["notes"].size(), 1);
    CHECK(has(page["notes"][0].as<const char *>(), "no text for"));
  }
  // The longest result there can be still fits its line buffer and a page.
  {
    ss::ProgramResult result = programmed;
    result.outcome = ss::OUTCOME_STOPPED;
    result.refusals = 0xFFFFFFFFul;
    result.notes = 0xFFFF;
    result.profileErrors = 0xFFFF;
    result.liveScale = ss::SCALE_UNKNOWN;
    result.scale = ss::SCALE_UNKNOWN;
    result.followUp = true;
    result.restart = ss::RESTART_UNCONFIRMED;
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      result.entries[i].status = ss::ENTRY_ALTERED;
      result.entries[i].found = 0xFFFF;
      result.entries[i].before = 0xFFFE;
    }
    JsonDocument page;
    const std::string shown = describedAs(result, &page);
    CHECK_MSG(shown.size() < 12000, "the longest readable result is %zu bytes", shown.size());
    CHECK_EQ(page["reasons"].size(), 32 + 16);
    CHECK_EQ(page["notes"].size(), 16);
    // No sentence was cut short: each ends as its text does.
    const std::string low = textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_BATTERY_LOW, result, t); });
    CHECK(page["reasons"][5] == low.c_str());
    CHECK_HAS(low, "at the lower of its two possible readings, new LVR 13.25 V)");
    for (size_t i = 0; i < page["registers"].size(); ++i) {
      const std::string last = page["registers"][i][4].as<std::string>();
      CHECK_MSG(last.size() > 20 && last.size() < 300, "row %u ends with %zu characters", (unsigned)i, last.size());
    }
  }
}

// ============================================================================
// Requests, the journal, and a client that restarts in the middle of a run
// ============================================================================

// Thrown by a Desk to cut the client off in the middle of whatever it is doing.
struct PowerLoss {};

static const size_t kNever = (size_t)-1;
static const uint32_t kNoPoll = 0xFFFFFFFFu;  // see Desk::polledAgoMs
static const uint64_t kNoTime = (uint64_t)-1;  // a moment that has not come
static const uint64_t kSimIdleMs = 5000;  // see Desk: longer than the longest Modbus timeout

struct Report {
  uint32_t requestId;
  uint32_t atMs;
  uint32_t epoch;  // Supervisor::reportEpoch()
  uint32_t sent;   // the time it went out with: Supervisor::sendEpoch(), as the client works it out
  ss::ProgramResult result;
};

// A client as the Supervisor sees it: the controller on its line, a flash that holds the
// journal, a clock, and a loop that calls service() and sends what is due.
//
// The client has its own clock. The simulator's moves with it while a run waits on the line or
// for a reply, and by a few seconds at most while the client does other things: its clock
// refuses to pass a simulated day, and these tests wait for days. Every gap the simulator sees
// is still at least as long as the client waited, up to those few seconds.
static bool sameJournal(const ss::Journal &a, uint32_t requestId, uint8_t phase) {
  return a.requestId == requestId && a.phase == phase;
}

// The journal holds `requestId` as the request that waits: taken on, its run not yet at a
// commit point.
static bool holdsWaiting(const ss::Journal &a, uint32_t requestId) { return requestId != 0 && a.waitingId == requestId; }

// The journal of a client that has answered `requestId` and owes nothing more: no request
// waits, no result is due, and the controller waits for nothing from it.
static bool settledOn(const ss::Journal &a, uint32_t requestId) {
  return a.answeredId == requestId && a.phase == ss::JOURNAL_IDLE && a.waitingId == 0 && !a.reportDue;
}

// A journal as a client wrote it: the last run that reached a commit point and how far it came.
static ss::Journal journalOf(uint32_t requestId, uint8_t phase) {
  ss::Journal journal = ss::emptyJournal();
  journal.requestId = requestId;
  journal.phase = phase;
  journal.controller = 1;
  journal.readFunction = MB_FC_READ_INPUT;  // what a Desk reads with, unless a test says otherwise
  journal.answeredId = requestId;
  return journal;
}

// How the supervisor has a port read (Supervisor::readFunctionChoice()): {the function it knows,
// 0 while it is to be found out; the one it asks first}.
static std::pair<int, int> givenFunction(const ss::Supervisor &supervisor, uint8_t configured, uint8_t pollFunction) {
  const ss::FunctionChoice choice = supervisor.readFunctionChoice(configured, pollFunction);
  return std::make_pair((int)choice.function(), (int)choice.firstAsked());
}

struct Desk : ss::Port, ss::JournalStore, ss::FunctionReader {
  SimSunSaver sim;
  ModbusMaster master;
  TestBus bus;

  ss::Journal flash;                // what the client's flash holds
  std::vector<ss::Journal> saves;   // every journal the supervisor wanted written, in order
  std::vector<size_t> saveAt;       // and how many requests had gone out by then
  unsigned failSaves;               // this many of the next writes fail: flash keeps what it holds
  size_t failSave;                  // or the write with this index does
  size_t failFrom;                  // or every write from this index on
  size_t dieAtRequest;              // the client loses power as it is about to make this request
  size_t dieAtSave;                 // or to write this journal
  bool dieAfterSave;                // or just after flash took it
  std::function<void()> onDeath;    // what else happens at that moment
  uint32_t saveMs;                  // how long flash takes to write one journal: the client waits for it
  std::vector<uint32_t> slowSaves;  // or this long for each of the next writes in turn, and saveMs after them
  // The client's watchdog, for a test that lets one run (watch()): it restarts the client once
  // nobody has fed it for its time. As ChargerProgramPort, a desk feeds it before each request
  // and while it rests, and nowhere else: nobody feeds it while flash writes a journal.
  uint32_t watchdogMs;              // its time: 0 while none runs
  uint64_t fedAt;                   // clockMs when it was last fed
  uint64_t firstFedAt;              // when a request or a rest first fed it since watch() (kNoTime: none did),
  uint64_t lastFedAt;               // and when one last did
  bool bitten;                      // it restarted the client, at the moment clockMs has read since

  uint64_t clockMs;                 // the client's clock: milliseconds since the test began
  uint64_t bootedAt;                // clockMs when the client started
  uint32_t millisAtBoot;            // what millis() reads at that moment: to cross its wrap
  bool clockSet;
  double epochBase;                 // the wall clock when the simulator's clock read 0
  bool ready;                       // the controller the config names answered its last poll
  bool polling;                     // the client polls: the charger is on in its config
  bool linkFails;                   // and when it does not, the link it starts for a duty does not start
                                    // (SolarManager::startModbusLink())
  bool held;                        // a firmware update is being staged: nobody talks to the charger
  uint32_t polledAgoMs;             // the poll that answered ended this long before each pass: on a client a
                                    // run or a look has the pass after that poll, so its turn begins with a
                                    // pause for what is left of SETTLE_MS (kNoPoll: nothing is said of the
                                    // poll's requests, and a test may say when one ended: bus.otherEndedAt)
  int configured;                   // the Modbus id the config names: -1 for the one this desk talks to
  uint8_t pollFunction;             // the read function the poll found for that controller, 0 for none
  ss::FunctionChoice choice;        // what this pass reads with (ChargerProgramPort): set by pass()
  bool notecardDown;                // the Notecard takes no result: they wait
  bool floorFirst;                  // the time goes into the journal before a result goes out (reportSending()),
                                    // as the client does; most tests count the supervisor's own writes
  std::vector<Report> reports;

  Desk()
      : master(sim),
        bus(sim, master),
        failSaves(0),
        failSave(kNever),
        failFrom(kNever),
        dieAtRequest(kNever),
        dieAtSave(kNever),
        dieAfterSave(false),
        saveMs(0),
        watchdogMs(0),
        fedAt(0),
        firstFedAt(kNoTime),
        lastFedAt(kNoTime),
        bitten(false),
        clockMs(0),
        bootedAt(0),
        millisAtBoot(0),
        clockSet(true),
        epochBase(kClientNow),
        ready(true),
        polling(true),
        linkFails(false),
        held(false),
        polledAgoMs(100),
        configured(-1),
        pollFunction(MB_FC_READ_INPUT),
        choice(MB_FC_READ_INPUT),
        notecardDown(false),
        floorFirst(false) {
    sim.configure(9600, MB_8N2);
    flash = ss::emptyJournal();
  }

  // The client's port reads with the function it was given, or finds one (ss::FunctionChoice).
  ss::IoStatus readRegister(uint16_t addr, uint16_t *raw) override { return choice.read(*this, addr, raw); }
  uint8_t readFunction() const override { return choice.function(); }
  // The client waits for each reply, or for its timeout: that time is the client's too.
  ss::IoStatus readWith(uint8_t function, uint16_t addr, uint16_t *raw) override {
    cut();
    feed();
    const uint64_t began = sim.elapsedMs();
    bus.function = function;
    const ss::IoStatus status = bus.readRegister(addr, raw);
    clockMs += sim.elapsedMs() - began;
    return status;
  }
  ss::IoStatus writeRegister(uint16_t addr, uint16_t raw) override {
    cut();
    feed();
    const uint64_t began = sim.elapsedMs();
    const ss::IoStatus status = bus.writeRegister(addr, raw);
    clockMs += sim.elapsedMs() - began;
    return status;
  }
  ss::IoStatus writeCoil(uint16_t addr) override {
    cut();
    feed();
    const uint64_t began = sim.elapsedMs();
    const ss::IoStatus status = bus.writeCoil(addr);
    clockMs += sim.elapsedMs() - began;
    return status;
  }
  uint8_t controller() const override { return bus.slave; }
  uint16_t timeoutMs() const override { return (uint16_t)master.responseTimeoutMs; }
  // As ChargerProgramPort: a read that looks for the function may ask twice.
  uint32_t requestLimitMs() const override { return choice.readLimitMs(bus.requestLimitMs()); }
  // And what is left of SETTLE_MS since the last request on the link ended. The simulator's clock
  // stands still once nothing has been asked for kSimIdleMs, which is longer: within SETTLE_MS of
  // a request it runs with the client's.
  uint16_t settleMs() override { return bus.settleMs(); }
  bool saveJournal(const ss::Journal &journal) override {
    const size_t index = saves.size();
    if (index == dieAtSave && !dieAfterSave) {
      die();
    }
    uint32_t takes = saveMs;
    if (!slowSaves.empty()) {
      takes = slowSaves.front();
      slowSaves.erase(slowSaves.begin());
    }
    if (watchdogMs != 0 && clockMs + takes - fedAt >= watchdogMs) {
      // Nobody feeds the watchdog during the write: it restarts the client, and flash keeps the
      // journal it held (the new one is written beside it, and put in its place last).
      const uint64_t left = fedAt + watchdogMs > clockMs ? fedAt + watchdogMs - clockMs : 0;
      sim.advance((uint32_t)left);
      clockMs += left;
      bitten = true;
      die();
    }
    if (takes > 0) {
      sim.advance(takes);  // the write holds the client, and the controller's time goes on too
      clockMs += takes;
    }
    saves.push_back(journal);
    saveAt.push_back(bus.log.size());
    if (failSaves > 0 || index == failSave || (failFrom != kNever && index >= failFrom)) {
      failSaves -= failSaves > 0 ? 1 : 0;
      return false;
    }
    flash = journal;
    if (index == dieAtSave) {
      die();
    }
    return true;
  }
  void rest(uint16_t ms, bool afterMiss) override {
    uint32_t wait = ms > 20 ? ms : 20;
    if (afterMiss && wait < master.responseTimeoutMs) {
      wait = master.responseTimeoutMs;
    }
    feed();  // every 100 ms of a rest at least, so no rest is too long for the watchdog
    sim.advance(wait);
    clockMs += wait;
    feed();
  }
  uint32_t millisNow() override { return millisAtBoot + (uint32_t)(clockMs - bootedAt); }

  // Time passes while the client does other things.
  void advance(uint64_t ms) {
    clockMs += ms;
    const uint64_t last = bus.log.empty() ? 0 : bus.log.back().end;
    const uint64_t since = sim.elapsedMs() - last;
    if (since < kSimIdleMs) {
      const uint64_t step = ms < kSimIdleMs - since ? ms : kSimIdleMs - since;
      sim.advance((uint32_t)step);
    }
  }

  double clock() const { return clockSet ? epochBase + (double)clockMs / 1000.0 : 0.0; }

  // The client's watchdog runs with the time `ms`, and the client fed it just now: as it let a
  // run start, at the latest. 0 for none.
  void watch(uint32_t ms) {
    watchdogMs = ms;
    fedAt = clockMs;
    firstFedAt = kNoTime;
    lastFedAt = kNoTime;
    bitten = false;
  }

  // Every result that waits goes out, as the client sends it (sendDueChargerProgramReport()): the
  // one that came about first first, with the time it came about, worked out from millis() when
  // the clock was not set then, and later than the last of the same request (sendEpoch()). A look
  // and the result of a request can both wait.
  void collect(ss::Supervisor &supervisor) {
    if (notecardDown) {
      return;
    }
    for (int taken = 0; supervisor.reportDue() && taken < 2; ++taken) {
      uint32_t epoch = supervisor.reportEpoch();
      if (epoch == 0 && clockSet) {
        const double at = clock() - (double)(uint32_t)(millisNow() - supervisor.reportMillis()) / 1000.0;
        epoch = at >= 1.0 ? (uint32_t)at : 1u;
      }
      const uint32_t sent = supervisor.sendEpoch(epoch);
      if (floorFirst) {
        supervisor.reportSending(sent, millisNow());
      }
      const Report report = {supervisor.reportRequestId(), supervisor.reportMillis(), supervisor.reportEpoch(), sent,
                             supervisor.report()};
      reports.push_back(report);
      supervisor.reportTaken(sent, millisNow());
    }
    CHECK(!supervisor.reportDue());
  }

  // The client's line rest: nothing is sent for one Modbus timeout after a request that got no
  // reply (SolarManager::lineResting()), and the client tells service() that the line is not free.
  bool lineResting() const {
    if (bus.log.empty() || bus.log.back().status != ss::SSIO_NO_REPLY) {
      return false;
    }
    return sim.elapsedMs() - bus.log.back().end < master.responseTimeoutMs;
  }

  // What the client knows of the line in this pass (SolarManager::serviceChargerProgramming()).
  ss::Line line() const {
    ss::Line line;
    line.free = !held && !lineResting();
    line.polling = polling;
    line.pollAnswered = polling && ready;
    line.configured = configured >= 0 ? (uint8_t)configured : bus.slave;
    return line;
  }

  // One pass of the client's loop. True when a run or a look had its turn, as
  // SolarManager::serviceChargerProgramming() tells its caller: it talked to the controller, or,
  // on a link that did not start (linkFails), to nobody.
  //
  // The client lets programming have a pass that a poll would take when wantsLine() says yes, and
  // starts the link for a duty while no poll runs when mayTalk() and wantsLine() say yes. So where
  // it may talk, wantsLine() must say yes exactly where service() talks to the controller. Every
  // test checks that here, in every pass.
  //
  // And a turn begins on a line that has settled: its first request goes out SETTLE_MS at least
  // after the request before it on the link ended, the poll's as a rule (polledAgoMs), unless the
  // client restarted in between.
  bool pass(ss::Supervisor &supervisor) {
    if (polledAgoMs != kNoPoll && polling && ready && !held) {
      const uint64_t simNow = sim.elapsedMs();
      bus.otherTalked = true;
      bus.otherEndedAt = simNow >= polledAgoMs ? simNow - polledAgoMs : 0;
    }
    const size_t turnFrom = bus.log.size();
    const bool wanted = supervisor.wantsLine(clock(), millisNow());
    const ss::Line now = line();
    // The port of this pass, as SolarManager::serviceChargerProgramming() makes it.
    choice = supervisor.readFunctionChoice(now.configured, now.pollAnswered ? pollFunction : 0);
    const bool mayTalk = supervisor.mayTalk(*this, now);
    const bool passWanted = supervisor.wantsPass(clock(), millisNow(), now);
    bool ran = false;
    if (linkFails && !now.polling && wanted && mayTalk) {
      // The link this pass starts for the duty does not start: the duty's turn is taken on a port
      // that reaches no controller, and nothing goes on the line.
      const size_t asked = bus.log.size();
      ss::NoLinkPort none(controller(), choice.function(), millisNow());
      ran = supervisor.service(none, clock(), true);
      CHECK_EQ(bus.log.size(), asked);
    } else {
      ran = supervisor.service(*this, clock(), now);
    }
    CHECK_MSG(ran == (wanted && mayTalk), "wantsLine() said %s, mayTalk() said %s, and service() %s",
              wanted ? "yes" : "no", mayTalk ? "yes" : "no", ran ? "ran" : "did not run");
    // And the pass it asks a poll to leave it (wantsPass()) is one it talks in, when the line is
    // free then.
    if (now.free) {
      CHECK_MSG(ran == passWanted, "wantsPass() said %s, and service() %s", passWanted ? "yes" : "no",
                ran ? "ran" : "did not run");
    }
    bus.checkSettledAt(turnFrom);
    collect(supervisor);
    return ran;
  }

  // The loop for `ms`, a pass every `everyMs`. Returns how many passes had a turn (pass()).
  unsigned loopFor(ss::Supervisor &supervisor, uint64_t ms, uint32_t everyMs = 1000) {
    unsigned ran = 0;
    const uint64_t until = clockMs + ms;
    while (clockMs < until) {
      ran += pass(supervisor) ? 1u : 0u;
      if (clockMs >= until) {
        break;  // a run takes its time
      }
      const uint64_t left = until - clockMs;
      advance(left < everyMs ? left : everyMs);
    }
    return ran;
  }

  // What Supervisor::request() returns: false for a request it ignores.
  bool ask(ss::Supervisor &supervisor, uint32_t requestId, const ss::Profile &profile = ss::lifepo4Profile(),
           uint16_t profileErrors = 0, uint32_t clientRefusals = 0, bool loadCurrentAllowed = true) {
    const bool taken = supervisor.request(requestId, profile, profileErrors, clientRefusals, loadCurrentAllowed, clock(),
                                          millisNow());
    collect(supervisor);
    return taken;
  }

  // The client starts: its millis() begins at 0 again, and it knows what its flash holds. Its
  // port knows of no request on the link.
  void boot(ss::Supervisor &supervisor) {
    dieAtRequest = kNever;
    dieAtSave = kNever;
    bootedAt = clockMs;
    bus.settleFrom = bus.log.size();
    bus.otherTalked = false;
    supervisor.begin(flash, this, millisNow());
    collect(supervisor);
  }

 private:
  void feed() {
    fedAt = clockMs;
    if (firstFedAt == kNoTime) {
      firstFedAt = clockMs;
    }
    lastFedAt = clockMs;
  }
  void cut() {
    if (bus.log.size() == dieAtRequest) {
      die();
    }
  }
  void die() {
    if (onDeath) {
      onDeath();
    }
    throw PowerLoss();
  }
};

// The controller loses its power and starts again. That does what its restart command does: it
// clears the "EEPROM setting edit" faults and takes the LVD from its EEPROM (see sim_sunsaver.h).
static void powerCycle(SimSunSaver &sim) {
  sim.regs[A_ARRAY_FAULT] = (uint16_t)(sim.regs[A_ARRAY_FAULT] & ~EDIT_ARRAY);
  sim.regs[A_LOAD_FAULT] = (uint16_t)(sim.regs[A_LOAD_FAULT] & ~EDIT_LOAD);
  sim.regs[A_V_LVD] = sim.volts((double)sim.regs[A_EV_LVD] * sim.settingsNumerator / 32768.0);
}

// A run and a look through the supervisor begin on a line that has settled as well: the port
// tells the run (Desk::settleMs(), as ChargerProgramPort), and the pause is a rest of that port.
// Desk::pass() holds the first request of every turn in this suite to it, and has a poll end
// 100 ms before every pass unless a test says otherwise: so nearly every turn of the suite begins
// with such a pause.
static void testSettledLineSupervised() {
  const ss::Profile profile = ss::lifepo4Profile();
  const Sequence quiet = quietRun();

  // A request, in a pass that begins `ago` ms after the poll's last request ended: the run's
  // first request goes out when SETTLE_MS are over, and the call takes that much longer than on a
  // line of which the port knows no request.
  {
    static const uint32_t kAgo[] = {kNoPoll, 0, 100, 200, 499, 500, 3000};
    uint64_t tookQuiet = 0;
    for (size_t k = 0; k < sizeof(kAgo) / sizeof(kAgo[0]); ++k) {
      const uint32_t ago = kAgo[k];
      const uint32_t left = ago < ss::SETTLE_MS ? ss::SETTLE_MS - ago : 0;
      const uint32_t rests = left != 0 && left < 20 ? 20 : left;  // a Desk rests for 20 ms at least
      Desk desk;
      desk.polledAgoMs = ago;
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      desk.advance(5000);
      CHECK(desk.ask(supervisor, kRequestId));
      const uint64_t began = desk.clockMs;
      const uint64_t simBegan = desk.sim.elapsedMs();
      CHECK(desk.pass(supervisor));
      const uint64_t took = desk.clockMs - began;
      CHECK_EQ(desk.bus.settleAsked, 1);
      CHECK_EQ(desk.bus.settleTold, left);
      CHECK_MSG(!desk.bus.log.empty() && desk.bus.log.front().at == simBegan + rests,
                "%u ms after the poll: the run's first request went out %lld ms into the pass", (unsigned)ago,
                desk.bus.log.empty() ? -1ll : (long long)(desk.bus.log.front().at - simBegan));
      if (ago == kNoPoll) {
        tookQuiet = took;
      } else {
        CHECK_MSG(took == tookQuiet + rests, "%u ms after the poll: the call took %llu ms, and %llu ms without one",
                  (unsigned)ago, (unsigned long long)took, (unsigned long long)tookQuiet);
      }
      CHECK_EQ(desk.reports.size(), 1);
      CHECK(desk.reports.size() == 1 && desk.reports[0].result.outcome == ss::OUTCOME_PROGRAMMED);
      checkSequence(desk.bus, quiet);
      checkPausesIn(desk.bus.log, desk.master.responseTimeoutMs);
      CHECK(holdsProfile(desk.sim, profile));
    }
  }

  // A look that the journal owes after a restart of the client, in the pass after the poll that
  // showed the link: its first request goes out 400 ms into the pass.
  {
    Desk desk;
    CHECK_EQ(desk.polledAgoMs, 100);  // a Desk's own
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.advance(5000);
    CHECK(supervisor.dutyOwed());
    const uint64_t simBegan = desk.sim.elapsedMs();
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.bus.settleAsked, 1);
    CHECK_EQ(desk.bus.settleTold, 400);
    CHECK(!desk.bus.log.empty() && desk.bus.log.front().at == simBegan + 400);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(desk.reports.size() == 1 && desk.reports[0].result.restart == ss::RESTART_DONE);
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
  }

  // The client restarts just after a request of a run. Its port knows of no request then, and
  // nothing is said of a poll here: the look that the journal owes begins at once. (A client
  // takes seconds to start.)
  {
    Desk desk;
    desk.polledAgoMs = kNoPoll;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.dieAtRequest = ss::ITEM_COUNT + 6;  // among the writes
    CHECK(desk.ask(supervisor, kRequestId));
    bool died = false;
    try {
      desk.pass(supervisor);
    } catch (const PowerLoss &) {
      died = true;
    }
    CHECK(died);
    const size_t had = desk.bus.log.size();
    CHECK_EQ(had, ss::ITEM_COUNT + 6);
    ss::Supervisor after;
    desk.boot(after);
    const uint64_t simBegan = desk.sim.elapsedMs();
    CHECK(desk.sim.elapsedMs() - desk.bus.log.back().end < ss::SETTLE_MS);
    CHECK(desk.pass(after));
    CHECK_EQ(desk.bus.settleTold, 0);
    CHECK(desk.bus.log.size() > had && desk.bus.log[had].at == simBegan);
    CHECK(!editPending(desk.sim));
  }
}

static void testSupervisor() {
  const ss::Profile profile = ss::lifepo4Profile();
  const Sequence quiet = quietRun();
  const size_t firstRestart = ss::ITEM_COUNT;    // the request index of the first restart command
  const size_t firstWrite = ss::ITEM_COUNT + 4;  // and of the first write

  // Nothing asked: nothing done.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(!supervisor.reportDue());
    CHECK(!supervisor.requestWaiting());
    CHECK(!supervisor.dutyOwed());
    CHECK_EQ(desk.loopFor(supervisor, 3 * 86400000ull, 600000), 0);
    CHECK(desk.bus.log.empty());
    CHECK(desk.saves.empty());
    CHECK(desk.reports.empty());
  }

  // A request on a client where nothing stands in its way.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.advance(5000);
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(supervisor.requestWaiting());
    CHECK(desk.reports.empty());
    // The request is in flash before the client acknowledges the config that carries it.
    CHECK_EQ(desk.saves.size(), 1);
    CHECK(holdsWaiting(desk.flash, kRequestId) && sameJournal(desk.flash, 0, ss::JOURNAL_IDLE));
    CHECK_EQ(desk.flash.answeredId, kRequestId);
    const uint64_t began = desk.clockMs;
    CHECK(desk.pass(supervisor));
    const uint64_t took = desk.clockMs - began;
    // 12.6 s on a Desk, which rests longer between two requests than the client's port does:
    // 0.4 s of it the pause at the start, a poll having ended 100 ms before the pass.
    CHECK_MSG(took > 11500 && took < 13500, "the run took %llu ms", (unsigned long long)took);
    CHECK(!supervisor.requestWaiting());
    CHECK(!supervisor.dutyOwed());
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      const Report &report = desk.reports[0];
      CHECK_EQ(report.requestId, kRequestId);
      CHECK_EQ(report.result.outcome, ss::OUTCOME_PROGRAMMED);
      CHECK(!report.result.followUp);
      CHECK_EQ(ss::countEntries(report.result, ss::ENTRY_WRITTEN), 15);
      CHECK_EQ(report.atMs, desk.millisNow());  // when the run ended, not when it began
      const double end = desk.clock();
      CHECK_MSG(report.epoch + 1.0 >= end && report.epoch <= end, "the result is dated %u, the run ended at %.3f",
                (unsigned)report.epoch, end);
    }
    checkSequence(desk.bus, quiet);
    checkPausesIn(desk.bus.log, desk.master.responseTimeoutMs);
    CHECK_EQ(desk.bus.disorder, 0);
    CHECK(holdsProfile(desk.sim, profile));
    CHECK(!editPending(desk.sim));
    // The journal says each thing before it is done, and keeps the result until it has gone out.
    CHECK_EQ(desk.saves.size(), 5);
    if (desk.saves.size() == 5) {
      CHECK(holdsWaiting(desk.saves[0], kRequestId) && sameJournal(desk.saves[0], 0, ss::JOURNAL_IDLE));
      CHECK(sameJournal(desk.saves[1], kRequestId, ss::JOURNAL_RESTARTING));
      CHECK(sameJournal(desk.saves[2], kRequestId, ss::JOURNAL_WRITING));
      CHECK(sameJournal(desk.saves[3], kRequestId, ss::JOURNAL_IDLE) && desk.saves[3].reportDue);
      CHECK_EQ(desk.saves[3].reportId, kRequestId);
      CHECK_EQ(desk.saves[3].report.outcome, ss::OUTCOME_PROGRAMMED);
      CHECK_EQ(desk.saves[3].reportEpoch, desk.reports[0].epoch);
      CHECK(sameJournal(desk.saves[4], kRequestId, ss::JOURNAL_IDLE) && !desk.saves[4].reportDue);
      for (size_t i = 0; i < desk.saves.size(); ++i) {
        CHECK_EQ(desk.saves[i].answeredId, kRequestId);
        CHECK_EQ(desk.saves[i].waitingId, i == 0 ? kRequestId : 0u);
        CHECK_EQ(desk.saves[i].controller, i == 0 ? 0 : 1);  // the controller the run talked to
        CHECK_EQ(desk.saves[i].readFunction, i == 0 ? 0 : MB_FC_READ_INPUT);  // and how it read it
      }
      CHECK_EQ(desk.saveAt[0], 0);
      CHECK_EQ(desk.saveAt[1], firstRestart);
      CHECK_EQ(desk.saveAt[2], firstWrite);
      CHECK_EQ(desk.saveAt[3], quiet.size());
      CHECK_EQ(desk.saveAt[4], quiet.size());
      CHECK_EQ(quiet[firstRestart].first, 'c');
      CHECK_EQ(quiet[firstWrite].first, 'w');
    }
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
    CHECK(settledOn(supervisor.journal(), kRequestId) && sameJournal(supervisor.journal(), kRequestId, ss::JOURNAL_IDLE));

    // The same config again, and an older one: nothing.
    CHECK(!desk.ask(supervisor, kRequestId));
    CHECK(!desk.ask(supervisor, kRequestId - 1));
    CHECK(!desk.ask(supervisor, 0));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.loopFor(supervisor, 7200000, 60000), 0);
    CHECK_EQ(desk.bus.log.size(), quiet.size());
    CHECK_EQ(desk.saves.size(), 5);
    CHECK_EQ(desk.reports.size(), 1);

    // A new request for the same values, two hours later: a run that finds nothing to do. It
    // comes to no commit point, so the journal still names the run before it.
    CHECK(desk.ask(supervisor, kRequestId + 7200));
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 7200);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_UNCHANGED);
    CHECK_EQ(desk.bus.log.size(), quiet.size() + ss::ITEM_COUNT);
    CHECK_EQ(desk.saves.size(), 8);
    if (desk.saves.size() == 8) {
      CHECK(holdsWaiting(desk.saves[5], kRequestId + 7200) && sameJournal(desk.saves[5], kRequestId, ss::JOURNAL_IDLE));
      CHECK(desk.saves[6].reportDue && desk.saves[6].reportId == kRequestId + 7200 && desk.saves[6].waitingId == 0);
      CHECK(settledOn(desk.saves[7], kRequestId + 7200) && sameJournal(desk.saves[7], kRequestId, ss::JOURNAL_IDLE));
    }
    CHECK_EQ(desk.sim.resets, 2);  // and no third restart
  }
  // The request says whether current may flow from the LOAD terminals.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ask(supervisor, kRequestId, profile, 0, 0, false);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_LOAD_CURRENT);
    CHECK_EQ(desk.bus.count('c') + desk.bus.count('w'), 0);
    CHECK_EQ(desk.saves.size(), 3);  // taken on, answered, and sent: the run never came to a commit point
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, 0, ss::JOURNAL_IDLE));
    // And which values it wants.
    ss::Profile wanted = profile;
    wanted.lvdCv = 1250;
    desk.ask(supervisor, kRequestId + 1, wanted);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(desk.reports.back().result.profile.lvdCv, 1250);
    CHECK(holdsProfile(desk.sim, wanted));
  }

  // Refused as it arrives: the values, or what the client knows about itself. Nothing is sent to
  // the controller. Flash keeps the request's id, and its result until that has gone out.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    ss::Profile wanted = profile;
    wanted.lvdCv = 900;
    CHECK(desk.ask(supervisor, kRequestId, wanted, ss::PROFILE_LVD));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      CHECK_EQ(desk.reports[0].requestId, kRequestId);
      CHECK_EQ(desk.reports[0].result.outcome, ss::OUTCOME_REFUSED);
      CHECK_EQ(desk.reports[0].result.refusals, ss::REFUSE_PROFILE);
      CHECK_EQ(desk.reports[0].result.profileErrors, ss::PROFILE_LVD);
      CHECK_EQ(desk.reports[0].result.profile.lvdCv, 900);
      CHECK_EQ(desk.reports[0].atMs, desk.millisNow());
    }
    CHECK(!desk.ask(supervisor, kRequestId, wanted, ss::PROFILE_LVD));  // the config again: no second answer
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(desk.ask(supervisor, kRequestId + 1, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NOT_LIFEPO4);
    CHECK_EQ(desk.reports.back().result.profileErrors, 0);
    desk.ask(supervisor, kRequestId + 2, wanted, ss::PROFILE_LVD | ss::PROFILE_GRID, ss::REFUSE_NOT_BUILT | ss::REFUSE_NO_CHARGER);
    CHECK_EQ(desk.reports.size(), 3);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_PROFILE | ss::REFUSE_NOT_BUILT | ss::REFUSE_NO_CHARGER);
    CHECK_EQ(desk.reports.back().result.profileErrors, ss::PROFILE_LVD | ss::PROFILE_GRID);
    CHECK_EQ(desk.loopFor(supervisor, 7200000, 60000), 0);
    CHECK(desk.bus.log.empty());
    CHECK_EQ(desk.saves.size(), 3 * 2);  // each with its result, then without it once it went out
    if (desk.saves.size() == 6) {
      CHECK(desk.saves[0].reportDue && desk.saves[0].reportId == kRequestId && desk.saves[0].answeredId == kRequestId);
      CHECK(settledOn(desk.saves[1], kRequestId));
    }
    CHECK_EQ(desk.reports.size(), 3);
    CHECK(sameJournal(supervisor.journal(), 0, ss::JOURNAL_IDLE));
    CHECK(settledOn(desk.flash, kRequestId + 2));
    // A request that was refused does not stand in the way of the next one.
    desk.ask(supervisor, kRequestId + 3);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
  }

  // The client's clock is not set: the request waits for it, an hour at most.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.clockSet = false;
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.loopFor(supervisor, 1800000), 0);
    CHECK(supervisor.requestWaiting());
    CHECK_EQ(desk.saves.size(), 1);  // written once, not at every pass
    CHECK(holdsWaiting(desk.flash, kRequestId));
    CHECK(desk.reports.empty());
    desk.clockSet = true;  // half an hour later it knows the time
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
  }
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.clockSet = false;
    desk.advance(777);
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.loopFor(supervisor, ss::REQUEST_WAIT_MS - 1), 0);
    CHECK(supervisor.requestWaiting());
    CHECK(desk.reports.empty());
    desk.advance(1);
    CHECK(!desk.pass(supervisor));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_STALE);
    CHECK(sameProfile(desk.reports.back().result.profile, profile));
    CHECK_EQ(desk.reports.back().epoch, 0u);  // the client never knew the time
    CHECK_EQ(desk.saves.size(), 3);
    CHECK(settledOn(desk.flash, kRequestId));
    CHECK(desk.bus.log.empty());
    // The clock comes right after all: that request is over, and the config again changes nothing.
    desk.clockSet = true;
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.loopFor(supervisor, 60000), 0);
    CHECK_EQ(desk.reports.size(), 1);
  }

  {
    // A clock that runs but was never set: the request waits for the right time as it does for
    // a clock that does not run, and is not refused as too old.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.epochBase = 86400.0;  // 1970-01-02
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.loopFor(supervisor, 600000), 0);
    CHECK(supervisor.requestWaiting());
    CHECK(desk.reports.empty());
    CHECK_EQ(desk.saves.size(), 1);
    desk.epochBase = kClientNow - (double)desk.clockMs / 1000.0;
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
  }

  // A request that is too old, or from a time the client has not reached.
  {
    const struct {
      double age;  // seconds between the request and the client's clock
      bool runs;
    } cases[] = {{0.0, true}, {86400.0, true}, {86401.0, false}, {-3600.0, true}, {-3601.0, false}, {40.0 * 86400.0, false}};
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
      Desk desk;
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      desk.epochBase = (double)kRequestId + cases[i].age - (double)desk.clockMs / 1000.0;
      desk.ask(supervisor, kRequestId);
      CHECK_EQ(desk.pass(supervisor), cases[i].runs);
      CHECK_EQ(desk.reports.size(), 1);
      if (desk.reports.size() == 1) {
        CHECK_MSG((desk.reports[0].result.outcome == ss::OUTCOME_PROGRAMMED) == cases[i].runs, "a request %.0f s old", cases[i].age);
        CHECK_EQ(desk.reports[0].result.refusals, cases[i].runs ? 0u : (uint32_t)ss::REFUSE_STALE);
      }
      // Taken on, at its two commit points, answered and sent; or taken on, refused and sent.
      CHECK_EQ(desk.saves.size(), cases[i].runs ? 5u : 3u);
      CHECK(settledOn(desk.flash, kRequestId));
      CHECK_EQ(desk.bus.log.empty(), !cases[i].runs);
      if (!cases[i].runs) {
        // It is not asked about twice, and it does not stand in the way of a newer request that is
        // in time. (The server's ids only grow: one that is older than an answered one is ignored.)
        CHECK(!desk.ask(supervisor, kRequestId));
        CHECK(!supervisor.requestWaiting());
        const uint32_t inTime = (uint32_t)desk.clock();
        if (inTime > kRequestId) {
          CHECK(desk.ask(supervisor, inTime));
          CHECK(supervisor.requestWaiting());
          CHECK(desk.pass(supervisor));
          CHECK_EQ(desk.reports.back().requestId, inTime);
          CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
        } else {
          CHECK(!desk.ask(supervisor, inTime));
          CHECK(!supervisor.requestWaiting());
        }
      }
    }
  }

  // The charger cannot be talked to: the request is taken on and waits, an hour at most.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    desk.ask(supervisor, kRequestId);
    CHECK(!desk.pass(supervisor));
    CHECK(supervisor.requestWaiting());
    CHECK_EQ(desk.saves.size(), 1);
    CHECK(holdsWaiting(desk.flash, kRequestId));
    CHECK_EQ(desk.loopFor(supervisor, 1800000), 0);
    CHECK_EQ(desk.saves.size(), 1);  // written once, not at every pass
    CHECK(desk.reports.empty());
    desk.ready = true;
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
  }
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    desk.advance(123456);
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.loopFor(supervisor, ss::REQUEST_WAIT_MS - 1), 0);
    CHECK(supervisor.requestWaiting());
    CHECK(desk.reports.empty());
    desk.advance(1);
    desk.ready = true;  // too late, even though it would answer now
    desk.sim.powered = true;
    desk.ready = false;
    CHECK(!desk.pass(supervisor));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NO_CHARGER);
    CHECK(desk.bus.log.empty());
    // The journal no longer says that the request waits.
    CHECK(settledOn(supervisor.journal(), kRequestId));
    desk.ready = true;
    CHECK(!desk.pass(supervisor));
    CHECK_EQ(desk.saves.size(), 3);
    CHECK(settledOn(desk.flash, kRequestId));
    CHECK(!desk.ask(supervisor, kRequestId));  // the config again: it has had its answer
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.loopFor(supervisor, 60000), 0);
    CHECK_EQ(desk.reports.size(), 1);
  }

  // A newer request takes the place of one that waits. The older one gets no answer.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    desk.ask(supervisor, kRequestId);
    CHECK(!desk.pass(supervisor));
    desk.advance(1800000);
    ss::Profile wanted = profile;
    wanted.lvdCv = 1200;
    CHECK(desk.ask(supervisor, kRequestId + 1800, wanted));
    CHECK(!desk.ask(supervisor, kRequestId));         // the older config, delivered late: ignored
    CHECK(!desk.ask(supervisor, kRequestId + 1800));  // and the new one again
    CHECK(supervisor.requestWaiting());
    // The newer one has its own hour.
    CHECK_EQ(desk.loopFor(supervisor, ss::REQUEST_WAIT_MS - 1), 0);
    CHECK(supervisor.requestWaiting());
    CHECK(desk.reports.empty());
    desk.ready = true;
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 1800);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(desk.sim, wanted));
    CHECK(sameJournal(desk.flash, kRequestId + 1800, ss::JOURNAL_IDLE));
  }
  {
    // A newer request that is refused as it arrives still ends the one that waited.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    desk.ask(supervisor, kRequestId);
    CHECK(!desk.pass(supervisor));
    CHECK(holdsWaiting(desk.flash, kRequestId));
    desk.ask(supervisor, kRequestId + 5, profile, ss::PROFILE_HVD);
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 5);
    desk.ready = true;
    CHECK_EQ(desk.loopFor(supervisor, 7200000, 60000), 0);
    CHECK(desk.bus.log.empty());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(settledOn(desk.flash, kRequestId + 5));
  }

  // Flash does not take the journal.
  {
    // As the request is taken on: refused at once, before the config is acknowledged, and the
    // controller is not touched.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSaves = 1;
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(!supervisor.requestWaiting());
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_JOURNAL);
    CHECK(!desk.pass(supervisor));
    CHECK(desk.bus.log.empty());
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, 0, ss::JOURNAL_IDLE));
    CHECK(sameJournal(supervisor.journal(), 0, ss::JOURNAL_IDLE));
    CHECK(!desk.ask(supervisor, kRequestId));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.loopFor(supervisor, 60000), 0);
    CHECK_EQ(desk.saves.size(), 3);  // the request, which flash refused; its refusal; and that it went out
  }
  {
    // Before the first restart command: refused, and no command goes out.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSave = 1;
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_JOURNAL);
    CHECK_EQ(desk.bus.log.size(), ss::ITEM_COUNT);
    CHECK_EQ(desk.bus.count('c') + desk.bus.count('w'), 0);
    CHECK_EQ(desk.sim.resets, 0);
    CHECK_EQ(desk.saves.size(), 4);
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, 0, ss::JOURNAL_IDLE));
    CHECK(!supervisor.dutyOwed());
  }
  {
    // Before the first write: refused after the controller's first restart, and nothing written.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSave = 2;
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_JOURNAL);
    CHECK_EQ(desk.reports.back().result.restart, ss::RESTART_DONE);
    CHECK(!desk.reports.back().result.wroteAny);
    CHECK_EQ(desk.bus.log.size(), firstWrite);
    CHECK_EQ(desk.bus.count('w'), 0);
    CHECK_EQ(desk.sim.resets, 1);
    CHECK_EQ(desk.saves.size(), 5);
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
    CHECK(!supervisor.dutyOwed());
  }
  {
    // At the end of a run: the journal in flash still says "writing", both when the result is
    // due and once it has gone out. It is written again ten minutes later, and until then the
    // client itself knows better.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failFrom = 3;
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    desk.failFrom = kNever;
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(desk.saves.size(), 5);
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_WRITING));
    CHECK(settledOn(supervisor.journal(), kRequestId) && sameJournal(supervisor.journal(), kRequestId, ss::JOURNAL_IDLE));
    CHECK(!supervisor.dutyOwed());
    CHECK_EQ(desk.loopFor(supervisor, ss::JOURNAL_RETRY_MS - 1), 0);
    CHECK_EQ(desk.saves.size(), 5);
    desk.advance(1);
    CHECK(!desk.pass(supervisor));
    CHECK_EQ(desk.saves.size(), 6);
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
    CHECK_EQ(desk.loopFor(supervisor, 7200000, 60000), 0);
    CHECK_EQ(desk.saves.size(), 6);
    CHECK_EQ(desk.bus.log.size(), quiet.size());
  }
  {
    // A write that flash refuses is made good by the next one that it takes: here the one that
    // says the result has gone out.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSave = 3;
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.saves.size(), 5);
    CHECK(settledOn(desk.flash, kRequestId));
    CHECK_EQ(desk.loopFor(supervisor, 2 * ss::JOURNAL_RETRY_MS, 60000), 0);
    CHECK_EQ(desk.saves.size(), 5);
  }
  {
    // And when flash keeps refusing: a try every ten minutes, no more.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ask(supervisor, kRequestId);
    desk.failFrom = 3;
    CHECK(desk.pass(supervisor));
    desk.loopFor(supervisor, 6 * ss::JOURNAL_RETRY_MS + 1000);
    desk.failFrom = kNever;
    CHECK_EQ(desk.saves.size(), 5 + 6);
    // A client that restarts in that state looks at the controller, finds nothing to do, and says so.
    desk.failSaves = 0;
    ss::Supervisor restarted;
    desk.boot(restarted);
    CHECK(restarted.dutyOwed());
    CHECK(desk.pass(restarted));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.restart, ss::RESTART_NOT_NEEDED);
    CHECK_EQ(desk.bus.count('w'), 15);
    CHECK_EQ(desk.sim.resets, 2);
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
  }

  // What a client finds in its flash when it starts.
  {
    // Nothing under way. The id of the last request is remembered across the restart.
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_IDLE);
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.reports.empty());
    CHECK(!supervisor.dutyOwed());
    desk.ask(supervisor, kRequestId);
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.loopFor(supervisor, 60000), 0);
    CHECK(desk.saves.empty());
    desk.ask(supervisor, kRequestId + 1);
    CHECK(supervisor.requestWaiting());
  }
  for (int owed = 0; owed < 2; ++owed) {
    // A request it had taken on and not begun, waiting for the clock, the charger or a duty: it
    // says so, and that is the end of that request. A duty that was owed stays owed.
    Desk desk;
    desk.flash = journalOf(kRequestId - 50, owed == 1 ? ss::JOURNAL_WRITING : ss::JOURNAL_IDLE);
    desk.flash.waitingId = kRequestId;
    desk.flash.answeredId = kRequestId;
    desk.advance(4000);
    ss::Supervisor supervisor;
    desk.ready = false;
    desk.boot(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      CHECK_EQ(desk.reports[0].requestId, kRequestId);
      CHECK_EQ(desk.reports[0].result.outcome, ss::OUTCOME_INTERRUPTED);
      CHECK_EQ(desk.reports[0].result.notes, ss::NOTE_NOTHING_WRITTEN);
      CHECK(!desk.reports[0].result.followUp);
      CHECK_EQ(desk.reports[0].atMs, 0);
      CHECK_EQ(desk.reports[0].epoch, 0u);  // the client's clock is not set yet when it starts
    }
    CHECK_EQ(supervisor.dutyOwed(), owed == 1);
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.saves.size(), 2);  // the answer, and that it went out
    CHECK(desk.flash.waitingId == 0 && desk.flash.answeredId == kRequestId && !desk.flash.reportDue);
    CHECK(sameJournal(desk.flash, kRequestId - 50, owed == 1 ? ss::JOURNAL_WRITING : ss::JOURNAL_IDLE));
    desk.ready = true;
    CHECK_EQ(desk.loopFor(supervisor, 7200000, 60000), owed == 1 ? 1u : 0u);
    CHECK_EQ(desk.bus.log.empty(), owed == 0);
    CHECK_EQ(desk.reports.size(), owed == 1 ? 2u : 1u);
    CHECK_EQ(desk.reports.back().requestId, owed == 1 ? kRequestId - 50 : kRequestId);
    CHECK(!supervisor.dutyOwed());
    CHECK(settledOn(desk.flash, kRequestId));
    CHECK(!desk.ask(supervisor, kRequestId));
    CHECK(!supervisor.requestWaiting());
  }
  for (int which = 0; which < 4; ++which) {
    // A run that had come to its first restart command, or to its writes: the client asks the
    // controller whether it waits for a restart, as soon as it can be talked to.
    Desk desk;
    ss::Journal journal = which == 3 ? ss::cautiousJournal() : ss::emptyJournal();
    if (which < 3) {
      journal.requestId = which < 2 ? kRequestId : kRequestId + 9;
      journal.phase = which == 0 ? (uint8_t)ss::JOURNAL_RESTARTING : (which == 1 ? (uint8_t)ss::JOURNAL_WRITING : (uint8_t)9);
    }
    desk.flash = journal;
    if (which == 1) {
      desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    }
    ss::Supervisor supervisor;
    desk.ready = false;
    desk.boot(supervisor);
    CHECK(supervisor.dutyOwed());
    CHECK(desk.reports.empty());
    CHECK_EQ(desk.loopFor(supervisor, 1800000), 0);
    CHECK(desk.bus.log.empty());
    desk.ready = true;
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      const ss::ProgramResult &result = desk.reports[0].result;
      CHECK_EQ(desk.reports[0].requestId, journal.requestId);
      CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
      CHECK(!result.followUp);
      CHECK_EQ(result.notes, which == 0 ? (ss::NOTE_NOTHING_WRITTEN | ss::NOTE_AT_FIRST_RESTART)
                                        : (which == 1 ? (uint16_t)ss::NOTE_WAS_PENDING : (uint16_t)0));
      CHECK_EQ(result.restart, which == 1 ? ss::RESTART_DONE : ss::RESTART_NOT_NEEDED);
      CHECK_EQ(result.planned, 0);
    }
    CHECK_EQ(desk.bus.count('w'), 0);
    CHECK_EQ(desk.bus.count('c'), which == 1 ? 1 : 0);
    CHECK(!editPending(desk.sim));
    CHECK(!supervisor.dutyOwed());
    // The result, and that it went out; and for the cautious journal, the start as a time once the
    // clock had one (see testHistoryLost()).
    CHECK_EQ(desk.saves.size(), which == 3 ? 3u : 2u);
    CHECK(sameJournal(desk.flash, journal.requestId, ss::JOURNAL_IDLE));
    CHECK(settledOn(desk.flash, journal.requestId));
    CHECK_EQ(desk.loopFor(supervisor, 2 * 86400000ull, 600000), 0);
    CHECK_EQ(desk.reports.size(), 1);
  }

  // A run whose last restart command found no answer. The client says what it knows, keeps the
  // journal open, and takes the run up again: after 10 and 20 minutes, then once a day.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    const uint64_t firstTry = desk.clockMs;
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      CHECK_EQ(desk.reports[0].result.outcome, ss::OUTCOME_RESTART_FAILED);
      CHECK_EQ(desk.reports[0].result.restart, ss::RESTART_NO_ANSWER);
      CHECK(desk.reports[0].result.followUp);
      CHECK(desk.reports[0].result.wroteAny);
    }
    CHECK(supervisor.dutyOwed());
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_WRITING));
    CHECK_EQ(desk.saves.size(), 5);  // the request, the two commit points, the result and that it went out
    CHECK(editPending(desk.sim));
    desk.bus.before = nullptr;

    // Not before its time, and not while the charger cannot be talked to.
    size_t asked = desk.bus.log.size();
    CHECK_EQ(desk.loopFor(supervisor, firstTry + ss::DUTY_RETRY_MS - 1 - desk.clockMs), 0);
    CHECK_EQ(desk.bus.log.size(), asked);
    desk.advance(1);
    desk.ready = false;
    CHECK(!desk.pass(supervisor));
    desk.ready = true;
    CHECK(desk.pass(supervisor));  // the second try: still no answer
    const uint64_t secondTry = desk.clockMs;
    CHECK_EQ(desk.bus.log.size(), asked + ss::READ_ATTEMPTS);
    CHECK_EQ(desk.reports.size(), 2);
    CHECK(desk.reports.back().result.followUp);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(desk.saves.size(), 7);  // the result of the try, and that it went out: the phase stays
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_WRITING));

    CHECK_EQ(desk.loopFor(supervisor, secondTry + ss::DUTY_RETRY_MS - 1 - desk.clockMs), 0);
    desk.advance(1);
    CHECK(desk.pass(supervisor));  // the third
    const uint64_t thirdTry = desk.clockMs;
    CHECK_EQ(desk.reports.size(), 3);
    // From here on once a day.
    asked = desk.bus.log.size();
    CHECK_EQ(desk.loopFor(supervisor, thirdTry + ss::DUTY_SLOW_RETRY_MS - 1 - desk.clockMs, 60000), 0);
    CHECK_EQ(desk.bus.log.size(), asked);
    desk.advance(1);
    CHECK(desk.pass(supervisor));
    const uint64_t fourthTry = desk.clockMs;
    CHECK_EQ(desk.reports.size(), 4);
    CHECK_EQ(desk.loopFor(supervisor, fourthTry + ss::DUTY_SLOW_RETRY_MS - 1 - desk.clockMs, 60000), 0);

    // A request arrives: the duty comes first, and is tried at once. The charger still does not
    // answer, so the request waits, and after its hour it is refused. The duty stays.
    desk.ask(supervisor, kRequestId + 200000);
    CHECK(supervisor.requestWaiting());
    asked = desk.bus.log.size();
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.bus.log.size(), asked + ss::READ_ATTEMPTS);
    CHECK_EQ(desk.reports.size(), 5);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);  // the duty's report, not the new request's
    CHECK(supervisor.requestWaiting());
    CHECK(!desk.ask(supervisor, kRequestId + 200000));  // the config again does not force another try
    asked = desk.bus.log.size();
    CHECK_EQ(desk.loopFor(supervisor, ss::REQUEST_WAIT_MS + 60000, 30000), 0);
    CHECK_EQ(desk.bus.log.size(), asked);
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.size(), 6);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 200000);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NO_CHARGER);
    CHECK(supervisor.dutyOwed());
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_WRITING));
    CHECK(sameJournal(supervisor.journal(), kRequestId, ss::JOURNAL_WRITING));

    // The controller is back. At its next turn the run is taken up again and ends as it would have.
    desk.sim.powered = true;
    unsigned ran = desk.loopFor(supervisor, ss::DUTY_SLOW_RETRY_MS, 60000);
    CHECK_EQ(ran, 1);
    CHECK_EQ(desk.reports.size(), 7);
    if (desk.reports.size() == 7) {
      const ss::ProgramResult &result = desk.reports.back().result;
      CHECK_EQ(desk.reports.back().requestId, kRequestId);
      CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
      CHECK_EQ(result.restart, ss::RESTART_DONE);
      CHECK(!result.followUp);
      CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
      CHECK(sameProfile(result.profile, profile));
    }
    CHECK(!editPending(desk.sim));
    CHECK(holdsProfile(desk.sim, profile));
    CHECK(!supervisor.dutyOwed());
    CHECK(settledOn(desk.flash, kRequestId + 200000) && sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
    CHECK_EQ(desk.bus.count('w'), 15);  // nothing was written a second time
    CHECK_EQ(desk.bus.disorder, 0);
    checkPausesIn(desk.bus.log, desk.master.responseTimeoutMs);
    CHECK_EQ(desk.loopFor(supervisor, 3 * 86400000ull, 600000), 0);
    CHECK_EQ(desk.reports.size(), 7);

    // A later run whose restart finds no answer starts again with tries 10 minutes apart.
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 15) {
        desk.sim.powered = false;
      }
    };
    ss::Profile wanted = profile;
    wanted.lvdCv = 1200;
    desk.ask(supervisor, (uint32_t)desk.clock(), wanted);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 8);
    CHECK(desk.reports.back().result.followUp);
    const uint64_t again = desk.clockMs;
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    CHECK_EQ(desk.loopFor(supervisor, again + ss::DUTY_RETRY_MS - 1 - desk.clockMs), 0);
    desk.advance(1);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 9);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(holdsProfile(desk.sim, wanted));
    CHECK(!editPending(desk.sim));
  }
  {
    // begin() forgets the run a supervisor held: a duty after it is settled by a recovery, as
    // after a restart of the client.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK(supervisor.dutyOwed());
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    desk.advance(20000);
    desk.boot(supervisor);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.restart, ss::RESTART_DONE);
    CHECK(!editPending(desk.sim));
  }
  {
    // A request that arrives while a duty is owed, on a controller that answers again: the duty
    // is done at once, and the request runs in the pass after it.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    CHECK(supervisor.dutyOwed());
    desk.advance(60000);
    CHECK(!desk.pass(supervisor));  // not its turn yet
    ss::Profile wanted = profile;
    wanted.lvdCv = 1200;
    desk.ask(supervisor, kRequestId + 60, wanted);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(supervisor.requestWaiting());
    CHECK(!supervisor.dutyOwed());
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 3);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 60);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(ss::countEntries(desk.reports.back().result, ss::ENTRY_WRITTEN), 1);
    CHECK(holdsProfile(desk.sim, wanted));
    CHECK(settledOn(desk.flash, kRequestId + 60) && sameJournal(desk.flash, kRequestId + 60, ss::JOURNAL_IDLE));
    CHECK(!desk.pass(supervisor));
  }
  {
    // The client restarts while such a duty is owed: the run is gone with its memory, and a
    // recovery does what is left to do.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    CHECK(editPending(desk.sim));
    ss::Supervisor restarted;
    desk.advance(30000);
    desk.boot(restarted);
    CHECK(restarted.dutyOwed());
    CHECK(desk.pass(restarted));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.restart, ss::RESTART_DONE);
    CHECK_EQ(desk.reports.back().result.notes, ss::NOTE_WAS_PENDING);
    CHECK(!editPending(desk.sim));
    CHECK(holdsProfile(desk.sim, profile));
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
  }

  // A recovery that cannot reach the controller is owed again, on the same timetable.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.powered = false;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK((desk.reports.back().result.notes & ss::NOTE_NOT_ANSWERED) != 0);
    CHECK(desk.reports.back().result.followUp);
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(desk.saves.size(), 2);
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_WRITING));
    const uint64_t firstTry = desk.clockMs;
    CHECK_EQ(desk.loopFor(supervisor, firstTry + ss::DUTY_RETRY_MS - 1 - desk.clockMs), 0);
    desk.sim.powered = true;
    desk.advance(1);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.restart, ss::RESTART_DONE);
    CHECK(!desk.reports.back().result.followUp);
    CHECK(!editPending(desk.sim));
    CHECK(!supervisor.dutyOwed());
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
  }

  // The timers work across the wrap of millis().
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.millisAtBoot = 0xFFFFFFFFu - 1800000u;  // half an hour before the wrap
    desk.boot(supervisor);
    desk.ready = false;
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.loopFor(supervisor, ss::REQUEST_WAIT_MS - 1), 0);
    CHECK(supervisor.requestWaiting());
    CHECK(desk.millisNow() < 1800000u);  // it has wrapped
    desk.advance(1);
    CHECK(!desk.pass(supervisor));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NO_CHARGER);
  }
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.millisAtBoot = 0xFFFFFFFFu - 300000u;  // the run ends five minutes before the wrap, or so
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    desk.bus.before = nullptr;
    const uint64_t firstTry = desk.clockMs;
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(desk.loopFor(supervisor, firstTry + ss::DUTY_RETRY_MS - 1 - desk.clockMs), 0);
    CHECK(desk.millisNow() < 600000u);
    desk.sim.powered = true;
    desk.advance(1);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
  }

  // The step limit, which no run reaches: a run is given up where it stands, and what it may
  // have left behind is settled by a recovery.
  {
    // During the first reading: nothing was sent, nothing is owed.
    Desk desk;
    ss::Supervisor supervisor(30);
    desk.boot(supervisor);
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.bus.log.size(), 29);  // and the step that waited for the line to settle
    CHECK(desk.bus.settleTold != 0);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_STOPPED);
    CHECK(!desk.reports.back().result.followUp);
    CHECK(!supervisor.dutyOwed());
    CHECK(settledOn(desk.flash, kRequestId) && sameJournal(desk.flash, 0, ss::JOURNAL_IDLE));
    CHECK_EQ(desk.loopFor(supervisor, 2 * 86400000ull, 600000), 0);
  }
  {
    // In the middle of the writes: the controller waits for a restart, and gets it at the duty's turn.
    Desk desk;
    ss::Supervisor supervisor(70);
    desk.boot(supervisor);
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK(desk.bus.count('w') > 3 && desk.bus.count('w') < 15);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_STOPPED);
    CHECK(desk.reports.back().result.followUp);
    CHECK(supervisor.dutyOwed());
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_WRITING));
    CHECK(editPending(desk.sim));
    const uint64_t stopped = desk.clockMs;
    const size_t wrote = desk.bus.count('w');
    CHECK_EQ(desk.loopFor(supervisor, stopped + ss::DUTY_RETRY_MS - 1 - desk.clockMs), 0);
    desk.advance(1);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.restart, ss::RESTART_DONE);
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.bus.count('w'), wrote);
    CHECK_EQ(desk.bus.disorder, 0);
    CHECK(!supervisor.dutyOwed());
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
  }
  CHECK(ss::RUN_STEP_LIMIT >= 5 * quiet.size());
}

// What must hold once a client that lost its power in the middle of a request is back and has
// had a few passes of its loop.
static void checkAfterRestart(Desk &desk, const SimSunSaver &fresh, const ss::Profile &profile, const char *what, size_t at,
                              bool controllerRestarted) {
  const ss::Journal held = desk.flash;  // what flash held when the power went
  const size_t wrote = desk.bus.count('w');
  const bool waited = editPending(desk.sim);
  const size_t reported = desk.reports.size();
  desk.advance(20000);
  ss::Supervisor supervisor;
  desk.boot(supervisor);
  desk.loopFor(supervisor, 5000);

  CHECK_MSG(!editPending(desk.sim), "%s %u: the controller still waits for a restart", what, (unsigned)at);
  CHECK_MSG(!supervisor.dutyOwed() && desk.flash.phase == ss::JOURNAL_IDLE, "%s %u: the journal is left at phase %u", what,
            (unsigned)at, (unsigned)desk.flash.phase);
  CHECK_MSG(desk.bus.count('w') == wrote, "%s %u: the restarted client wrote", what, (unsigned)at);
  CHECK_MSG(desk.bus.disorder == 0, "%s %u: the settings were out of order at some moment", what, (unsigned)at);
  CHECK_MSG(onlyPlanChanged(desk.sim, fresh) && beforeOrTarget(desk.sim, fresh, profile), "%s %u: a register holds what nobody asked for",
            what, (unsigned)at);
  // What the restarted client says depends on what its journal held, and on nothing else.
  const size_t said = desk.reports.size() - reported;
  if (held.reportDue) {
    // A result that had not gone out, or had and flash did not know it yet, goes out now.
    CHECK_MSG(said == 1, "%s %u: %u reports after a restart with a result due", what, (unsigned)at, (unsigned)said);
    if (said == 1) {
      CHECK_EQ(desk.reports.back().requestId, held.reportId);
      CHECK_EQ(desk.reports.back().epoch, held.reportEpoch);
      CHECK_MSG(sameResult(desk.reports.back().result, held.report), "%s %u: the result changed across the restart", what,
                (unsigned)at);
      CHECK_MSG(ss::outcomeIsGood(held.report.outcome), "%s %u: a run that ended reported %s", what, (unsigned)at,
                ss::outcomeName(held.report.outcome));
    }
  } else if (held.phase == ss::JOURNAL_IDLE && held.waitingId == 0) {
    CHECK_MSG(said == 0, "%s %u: %u reports after a restart with nothing under way", what, (unsigned)at, (unsigned)said);
  } else {
    CHECK_MSG(said == 1, "%s %u: %u reports after the restart", what, (unsigned)at, (unsigned)said);
    if (said == 1) {
      const ss::ProgramResult &result = desk.reports.back().result;
      CHECK_EQ(desk.reports.back().requestId, kRequestId);
      CHECK_MSG(result.outcome == ss::OUTCOME_INTERRUPTED && !result.followUp, "%s %u: reported as %s", what, (unsigned)at,
                ss::outcomeName(result.outcome));
      CHECK_MSG(((result.notes & ss::NOTE_NOTHING_WRITTEN) != 0) == (held.phase != ss::JOURNAL_WRITING), "%s %u: notes 0x%X",
                what, (unsigned)at, (unsigned)result.notes);
      CHECK_MSG((result.restart == ss::RESTART_DONE) == (waited && !controllerRestarted), "%s %u: restart status %u", what,
                (unsigned)at, (unsigned)result.restart);
      if (held.phase != ss::JOURNAL_WRITING) {
        CHECK_MSG(wrote == 0, "%s %u: the journal says nothing was written, and %u writes went out", what, (unsigned)at,
                  (unsigned)wrote);
      }
    }
  }

  // The server sends the config again: a request this client had taken on is not run twice.
  const size_t asked = desk.bus.log.size();
  desk.ask(supervisor, kRequestId);
  desk.loopFor(supervisor, 3000);
  if (held.answeredId == kRequestId) {
    CHECK_MSG(desk.bus.log.size() == asked && desk.reports.size() == reported + said, "%s %u: the request ran a second time", what,
              (unsigned)at);
  } else {
    CHECK_MSG(desk.reports.size() == reported + 1 && desk.reports.back().result.outcome == ss::OUTCOME_PROGRAMMED,
              "%s %u: the request was lost with the power and did not run when it came again", what, (unsigned)at);
  }
  // And a new request finishes the job, whatever state the first one left.
  desk.ask(supervisor, kRequestId + 600);
  desk.loopFor(supervisor, 3000);
  CHECK_MSG(ss::outcomeIsGood(desk.reports.back().result.outcome) && desk.reports.back().requestId == kRequestId + 600,
            "%s %u: the next request ended as %s", what, (unsigned)at, ss::outcomeName(desk.reports.back().result.outcome));
  CHECK_MSG(holdsProfile(desk.sim, profile) && !editPending(desk.sim), "%s %u: the controller does not hold the profile", what,
            (unsigned)at);
  CHECK_MSG(desk.bus.disorder == 0, "%s %u: out of order after the next request", what, (unsigned)at);
  CHECK(settledOn(desk.flash, kRequestId + 600));
}

// The time a result goes out with is in flash before it goes out (Supervisor::reportSending()).
// The Notecard takes a result whose run its recovery could not settle, and the client restarts
// before the journal says so. The client's clock is then an hour back: the result goes out
// again with the time it went out with, and the recovery that settles the run after it, later.
// A look for no request the same way.
static void testSendTimeFirst() {
  for (int look = 0; look < 2; ++look) {
    Desk desk;
    desk.flash = look == 1 ? ss::cautiousJournal() : journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.powered = false;
    desk.notecardDown = true;  // nothing goes out by itself: this test sends
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.pass(supervisor));
    CHECK(supervisor.reportDue() && supervisor.report().followUp);
    CHECK_EQ(supervisor.reportRequestId(), look == 1 ? 0u : kRequestId);
    const uint32_t first = supervisor.sendEpoch(supervisor.reportEpoch());
    CHECK(first != 0);
    // Flash does not take it: the client is told so, and the result is still due.
    desk.failSaves = 1;
    size_t saves = desk.saves.size();
    CHECK(!supervisor.reportSending(first, desk.millisNow()));
    CHECK_EQ(desk.saves.size(), saves + 1);
    CHECK(supervisor.journalUnsaved());
    CHECK(look == 1 ? desk.flash.lookSentEpoch == 0 : desk.flash.sentEpoch == 0);
    // It takes it the next time.
    saves = desk.saves.size();
    CHECK(supervisor.reportSending(first, desk.millisNow()));
    CHECK_EQ(desk.saves.size(), saves + 1);
    CHECK(!supervisor.journalUnsaved());
    if (look == 1) {
      CHECK_EQ(desk.flash.lookSentEpoch, first);
      CHECK(desk.flash.lookDue);
    } else {
      CHECK_EQ(desk.flash.sentId, kRequestId);
      CHECK_EQ(desk.flash.sentEpoch, first);
      CHECK(desk.flash.reportDue);  // due until the Notecard has it
    }
    CHECK(supervisor.reportDue());
    // Once in flash, it is not written again.
    CHECK(supervisor.reportSending(first, desk.millisNow()));
    CHECK_EQ(desk.saves.size(), saves + 1);
    // Nothing is due: nothing is written.
    {
      Desk idle;
      ss::Supervisor none;
      idle.boot(none);
      CHECK(none.reportSending(first, idle.millisNow()));
      CHECK(idle.saves.empty());
    }
    // A later try of the recovery, with the clock an hour back, takes the place of that result
    // before it goes out, and goes out later than it.
    desk.epochBase -= 3600.0;
    desk.advance(ss::DUTY_RETRY_MS);
    CHECK(desk.pass(supervisor));
    CHECK(supervisor.reportDue() && supervisor.report().followUp);
    CHECK(supervisor.reportEpoch() != 0 && supervisor.reportEpoch() < first);
    const uint32_t second = supervisor.sendEpoch(supervisor.reportEpoch());
    CHECK_EQ(second, first + 1);
    CHECK(supervisor.reportSending(second, desk.millisNow()));
    // The Notecard takes it, and the client restarts before the journal says so: the journal
    // still holds it as due, and the time it went out with.
    CHECK(look == 1 ? desk.flash.lookSentEpoch == second : desk.flash.sentEpoch == second);
    desk.epochBase -= 3600.0;
    desk.sim.powered = true;
    desk.advance(20000);
    desk.notecardDown = false;
    desk.floorFirst = true;
    ss::Supervisor restarted;
    desk.boot(restarted);
    CHECK_EQ(desk.reports.size(), 1);  // that result again, with the time it went out with before
    CHECK(desk.reports[0].result.followUp);
    CHECK_EQ(desk.reports[0].sent, second);
    CHECK(desk.pass(restarted));  // the recovery that settles the run
    CHECK_EQ(desk.reports.size(), 2);
    CHECK(!desk.reports[1].result.followUp);
    CHECK_EQ(desk.reports[1].requestId, look == 1 ? 0u : kRequestId);
    CHECK(desk.reports[1].epoch != 0 && desk.reports[1].epoch < first);  // by the client's clock
    CHECK_EQ(desk.reports[1].sent, second + 1);
    CHECK(look == 1 ? desk.flash.lookSentEpoch == second + 1 : desk.flash.sentEpoch == second + 1);
    // The server keeps it, though its clock went back more than a day since it took the one before,
    // and takes the time of neither now.
    CHECK(ss::resultFollows(second, (double)second, second, 0.0, desk.reports[1].sent));
    CHECK(ss::resultFollows(second, 0.0, second, 0.0, desk.reports[1].sent));
    CHECK(!restarted.dutyOwed());
  }
}

// A result that came about while the client's clock was not set takes the time it first goes out
// with as its own, in the journal with it (Supervisor::reportSending()). The Notecard does not
// take it. The recovery that settles the run follows and reaches the Notecard while flash takes
// nothing, and the client restarts an hour later. The first result comes back from flash and
// goes out again with the time it went out with, not with the time of the restart: the server
// keeps the recovery. The client looks again, as its flash says it owes, and that result is the
// latest. A look for no request the same way.
//
// With the client's clock set back an hour before the recovery, the recovery goes out a second
// after the first result (sendEpoch()), and the first result, sent again, keeps its own time: a
// second later, it would go out with the recovery's time, and the server would take it back in
// the recovery's place (the twentieth review). The client restarts a minute later then, its clock
// still behind: the look it owes goes out with the recovery's time, and takes the place of either.
static void testReplayKeepsItsTime() {
  for (int rollback = 0; rollback < 2; ++rollback) {
    for (int look = 0; look < 2; ++look) {
      Desk desk;
      desk.flash = look == 1 ? ss::cautiousJournal() : journalOf(kRequestId, ss::JOURNAL_WRITING);
      desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
      desk.sim.powered = false;
      desk.notecardDown = true;  // nothing goes out by itself: this test sends
      desk.clockSet = false;
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      CHECK(desk.pass(supervisor));  // the look: the controller does not answer
      CHECK(supervisor.reportDue() && supervisor.report().followUp);
      CHECK_EQ(supervisor.reportRequestId(), look == 1 ? 0u : kRequestId);
      CHECK_EQ(supervisor.reportEpoch(), 0u);
      // The clock comes. The result goes out with the time worked out from millis(), as the client
      // works it out (sendDueChargerProgramReport()), and the Notecard does not take it.
      desk.advance(60000);
      desk.clockSet = true;
      const double at = desk.clock() - (double)(uint32_t)(desk.millisNow() - supervisor.reportMillis()) / 1000.0;
      const uint32_t first = supervisor.sendEpoch(at >= 1.0 ? (uint32_t)at : 1u);
      CHECK(supervisor.reportSending(first, desk.millisNow()));
      CHECK_EQ(supervisor.reportEpoch(), first);
      CHECK_EQ(look == 1 ? desk.flash.lookEpoch : desk.flash.reportEpoch, first);
      CHECK_EQ(look == 1 ? desk.flash.lookOut : desk.flash.reportOut, first);
      CHECK_EQ(supervisor.sendEpoch(first + 50), first);  // from now on its own time
      // Once in flash, it is not written again.
      size_t saves = desk.saves.size();
      CHECK(supervisor.reportSending(first, desk.millisNow()));
      CHECK_EQ(desk.saves.size(), saves);
      // The controller answers again, and flash takes nothing from here: the recovery settles the
      // run, and its result reaches the Notecard.
      desk.sim.powered = true;
      desk.failFrom = desk.saves.size();
      if (rollback == 1) {
        desk.epochBase -= 3600.0;
      }
      desk.advance(ss::DUTY_RETRY_MS);
      CHECK(desk.pass(supervisor));
      CHECK(supervisor.reportDue() && !supervisor.report().followUp);
      const uint32_t settled = supervisor.sendEpoch(supervisor.reportEpoch());
      if (rollback == 1) {
        CHECK(supervisor.reportEpoch() < first);
        CHECK_EQ(settled, first + 1);
      } else {
        CHECK(settled > first + 1);
      }
      CHECK(!supervisor.reportSending(settled, desk.millisNow()));
      CHECK_EQ(look == 1 ? supervisor.journal().lookOut : supervisor.journal().reportOut, settled);
      supervisor.reportTaken(settled, desk.millisNow());
      CHECK(!supervisor.reportDue());
      CHECK(supervisor.journal().reportOut == 0u && supervisor.journal().lookOut == 0u);  // none waits
      // Flash holds the first result, due, with its time, and the duty.
      CHECK(look == 1 ? desk.flash.lookDue && desk.flash.lookEpoch == first && desk.flash.lookOut == first
                      : desk.flash.reportDue && desk.flash.reportEpoch == first && desk.flash.reportOut == first &&
                            desk.flash.sentEpoch == first);
      CHECK(desk.flash.phase == ss::JOURNAL_WRITING);
      // The client restarts an hour later, or a minute later with its clock still an hour back.
      desk.failFrom = kNever;
      desk.advance(rollback == 1 ? 60000 : 3600000);
      desk.notecardDown = false;
      desk.floorFirst = true;
      ss::Supervisor restarted;
      desk.boot(restarted);
      CHECK_EQ(desk.reports.size(), 1);
      CHECK(desk.reports[0].result.followUp);
      CHECK_EQ(desk.reports[0].sent, first);
      CHECK(!restarted.reportDue());  // the Notecard took it
      CHECK(restarted.journal().reportOut == 0u && restarted.journal().lookOut == 0u);
      CHECK(!ss::resultFollows(settled, (double)settled, settled, (double)desk.reports[0].sent, desk.reports[0].sent));
      CHECK(look == 1 || !ss::programResultReplaces(true, kRequestId, settled, (double)settled, settled, kRequestId,
                                                    (double)desk.reports[0].sent, desk.reports[0].sent));
      // The look the journal says is owed: the controller restarted already, and it settles again,
      // no earlier than either.
      desk.advance(ss::DUTY_RETRY_MS);
      desk.loopFor(restarted, 2 * ss::DUTY_RETRY_MS);
      CHECK(!restarted.dutyOwed());
      CHECK(desk.reports.size() >= 2);
      CHECK(!desk.reports.back().result.followUp);
      CHECK(rollback == 1 ? desk.reports.back().sent == settled : desk.reports.back().sent > settled);
      CHECK(ss::resultFollows(settled, (double)settled, settled, (double)desk.reports.back().sent, desk.reports.back().sent));
      CHECK(look == 1 || ss::programResultReplaces(true, kRequestId, settled, (double)settled, settled, kRequestId,
                                                   (double)desk.reports.back().sent, desk.reports.back().sent));
    }
  }
  // reportSending() always leaves the time in flash as the one this result went out with, also
  // where the journal holds it as the last one sent already: the journal of the firmware before,
  // which kept no such time, for a result and for a look.
  for (int look = 0; look < 2; ++look) {
    Desk desk;
    ss::Journal before = ss::emptyJournal();
    const uint32_t sent = (uint32_t)kClientNow - 120;
    if (look == 1) {
      before.lookDue = true;
      before.lookEpoch = sent;
      ss::interruptedResult(&before.look);
      before.lookSentEpoch = sent;
    } else {
      before.answeredId = kRequestId;
      before.reportDue = true;
      before.reportId = kRequestId;
      before.reportEpoch = sent;
      ss::interruptedResult(&before.report);
      before.sentId = kRequestId;
      before.sentEpoch = sent;
    }
    desk.flash = before;
    desk.notecardDown = true;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.reportDue());
    CHECK_EQ(supervisor.sendEpoch(sent), sent + 1);  // no time of its own: a second after the last
    const size_t saves = desk.saves.size();
    CHECK(supervisor.reportSending(sent, desk.millisNow()));
    CHECK_EQ(desk.saves.size(), saves + 1);
    CHECK_EQ(look == 1 ? desk.flash.lookOut : desk.flash.reportOut, sent);
    CHECK_EQ(supervisor.sendEpoch(sent + 60), sent);
  }
}

// The nineteenth review of PR 335.
//   - A start that lost the record of the requests answered (cautiousJournal(), and a journal
//     whose record does not read) refuses a request asked for before it, or within
//     HISTORY_MARGIN_SECONDS after it, with REFUSE_HISTORY_LOST once the clock is set, and goes on
//     with a later one and with every duty. The journal keeps the start (Journal::historyFrom), as
//     a time once the clock has one, so later starts refuse the same requests and a turn of
//     millis() does not move it.
//   - The duty of a journal kept aside that a start left out (keptDutyLeftOut()) is taken up once
//     none is owed (takeKeptDuty()).
//   - A request, and a duty owed to the controller the config names, ask no poll to leave them a
//     pass while the last poll got no answer (wantsPass()). Desk::pass() checks wantsPass()
//     against service() in every pass of every test.

// A journal that owes nothing and whose record of the requests answered was lost at the start
// that reads it, at a time not known yet: what the cautious journal says once its look is done.
static ss::Journal lostRecord() {
  ss::Journal journal = ss::emptyJournal();
  journal.historyFrom = ss::HISTORY_FROM_UNKNOWN;
  return journal;
}

static void testHistoryLost() {
  CHECK_EQ(ss::cautiousJournal().historyFrom, ss::HISTORY_FROM_UNKNOWN);
  CHECK_EQ(ss::emptyJournal().historyFrom, 0u);
  // When the request was asked for, from the start; and whether it is refused when the record
  // was lost.
  const double margin = ss::HISTORY_MARGIN_SECONDS;
  const struct {
    double fromStart;
    bool refused;
  } cases[] = {{-3600.0, true}, {-1.0, true}, {0.0, true}, {margin - 1.0, true}, {margin, false}, {7200.0, false}};
  for (const auto &c : cases) {
    for (int lost = 0; lost < 2; ++lost) {
      for (int wrap = 0; wrap < 2; ++wrap) {
        Desk desk;
        desk.millisAtBoot = wrap == 1 ? 0xFFFFF000u : 0u;  // millis() comes round 4 s after the start
        desk.clockSet = false;
        if (lost == 1) {
          desk.flash = lostRecord();
        }
        // A start half way through a second: it counts from the whole second, as the journal
        // keeps it, also in the pass that first has the clock and before the journal has it.
        desk.advance(3500);
        ss::Supervisor supervisor;
        desk.boot(supervisor);
        const double start = desk.epochBase + (double)desk.bootedAt / 1000.0;
        desk.advance(3 * 3600000ull);  // the clock comes three hours later
        desk.clockSet = true;
        const uint32_t asked = (uint32_t)(start + c.fromStart);
        CHECK(supervisor.request(asked, ss::lifepo4Profile(), 0, 0, true, desk.clock(), desk.millisNow()));
        desk.collect(supervisor);
        const bool refused = lost == 1 && c.refused;
        CHECK_EQ(supervisor.wantsLine(desk.clock(), desk.millisNow()), !refused);
        CHECK_EQ(desk.pass(supervisor), !refused);
        CHECK_EQ(desk.reports.size(), 1);
        CHECK_MSG(desk.reports.back().result.outcome == (refused ? ss::OUTCOME_REFUSED : ss::OUTCOME_PROGRAMMED),
                  "asked %.0f s from the start, lost %d, wrap %d", c.fromStart, lost, wrap);
        CHECK_EQ(desk.reports.back().result.refusals, refused ? (uint32_t)ss::REFUSE_HISTORY_LOST : 0u);
        CHECK_EQ(desk.bus.log.empty(), refused);
        CHECK(!supervisor.requestWaiting());
        CHECK_EQ(desk.flash.historyFrom, lost == 1 ? (uint32_t)start : 0u);  // the start as a time
      }
    }
  }
  // The start is taken as a time when the clock is first set: 49.7 days and 7 hours on, after a
  // turn of millis(), a request asked for 8 hours before goes on. Worked out from millis() then,
  // the start would be 7 hours back, and the request older than that.
  for (int clockEarly = 0; clockEarly < 2; ++clockEarly) {
    Desk desk;
    desk.clockSet = clockEarly == 1;
    desk.flash = lostRecord();
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.advance(60000);
    desk.clockSet = true;
    if (clockEarly == 1) {
      desk.pass(supervisor);  // a pass with the clock set: the start is taken as a time
    }
    desk.advance(4294967296ull + 7ull * 3600000ull);
    const uint32_t asked = (uint32_t)(desk.clock() - 8.0 * 3600.0);
    CHECK(supervisor.request(asked, ss::lifepo4Profile(), 0, 0, true, desk.clock(), desk.millisNow()));
    // Without a pass that had the clock, the start comes from the turn of millis(): refused, which
    // errs on the safe side.
    CHECK_EQ(desk.pass(supervisor), clockEarly == 1);
    CHECK_EQ(desk.reports.back().result.refusals, clockEarly == 1 ? 0u : (uint32_t)ss::REFUSE_HISTORY_LOST);
  }
  // The cautious journal: its look is made all the same, and a request that was asked for later
  // than the start goes on after it; one asked for before it is refused, after the look too.
  for (int before = 0; before < 2; ++before) {
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    const double start = desk.epochBase + (double)desk.bootedAt / 1000.0;
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.flash.historyFrom, (uint32_t)start);  // and the look keeps it
    desk.advance(1200000);
    CHECK(desk.ask(supervisor, before == 1 ? (uint32_t)start - 60u : (uint32_t)desk.clock() - 60u));
    CHECK_EQ(desk.pass(supervisor), before == 0);
    CHECK_EQ(desk.reports.back().result.outcome, before == 1 ? ss::OUTCOME_REFUSED : ss::OUTCOME_PROGRAMMED);
  }
  // Later starts, whose record holds none of the requests that the lost one answered either,
  // refuse the same ones: those asked for before it, or within the margin after it. Where the time
  // of the start that lost it never came, the later start stands for it.
  for (int clockAtFirst = 0; clockAtFirst < 2; ++clockAtFirst) {
    for (int wrap = 0; wrap < 2; ++wrap) {
      Desk desk;
      desk.millisAtBoot = wrap == 1 ? 0xFFFFF000u : 0u;
      desk.clockSet = clockAtFirst == 1;
      desk.flash = lostRecord();
      desk.advance(5000);
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      const double first = desk.epochBase + (double)desk.bootedAt / 1000.0;
      const size_t saves = desk.saves.size();
      desk.advance(60000);
      CHECK(!desk.pass(supervisor));
      const size_t taken = saves + (clockAtFirst == 1 ? 1u : 0u);
      CHECK_EQ(desk.saves.size(), taken);
      CHECK_EQ(desk.flash.historyFrom, clockAtFirst == 1 ? (uint32_t)first : ss::HISTORY_FROM_UNKNOWN);
      desk.advance(60000);
      CHECK(!desk.pass(supervisor));
      CHECK_EQ(desk.saves.size(), taken);  // taken as a time once
      desk.advance(3600000);
      ss::Supervisor later;
      desk.boot(later);
      const double second = desk.epochBase + (double)desk.bootedAt / 1000.0;
      desk.clockSet = true;
      desk.advance(60000);
      const double from = clockAtFirst == 1 ? first : second;
      const struct {
        double at;
        bool refused;
      } asks[] = {{first - 600.0, true}, {from + margin - 1.0, true}, {from + margin, false}};
      for (const auto &a : asks) {
        CHECK(later.request((uint32_t)a.at, ss::lifepo4Profile(), 0, 0, true, desk.clock(), desk.millisNow()));
        desk.collect(later);
        CHECK_EQ(desk.pass(later), !a.refused);
        CHECK_MSG(desk.reports.back().result.refusals == (a.refused ? (uint32_t)ss::REFUSE_HISTORY_LOST : 0u),
                  "asked %.0f s after the first start, clock at it %d, wrap %d", a.at - first, clockAtFirst, wrap);
        CHECK_EQ(desk.flash.historyFrom, (uint32_t)from);
      }
      CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    }
  }
  // A time in the journal that no clock gives, or that is later than the clock now, is no
  // start's: the start that reads it stands for it. One before the clock now holds.
  {
    const uint32_t sound = (uint32_t)kClientNow - 7200u;
    for (const uint32_t kept : {2u, 1599999999u, (uint32_t)kClientNow + 86400u, 0xFFFFFFFFu, sound}) {
      Desk desk;
      desk.flash.historyFrom = kept;
      desk.advance(5000);
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      const double start = desk.epochBase + (double)desk.bootedAt / 1000.0;
      desk.advance(60000);
      const size_t saves = desk.saves.size();
      CHECK(desk.ask(supervisor, (uint32_t)start - 1u));
      CHECK_EQ(supervisor.wantsLine(desk.clock(), desk.millisNow()), kept == sound);
      CHECK_EQ(desk.pass(supervisor), kept == sound);
      CHECK_MSG(desk.reports.back().result.refusals == (kept == sound ? 0u : (uint32_t)ss::REFUSE_HISTORY_LOST),
                "kept %u", kept);
      CHECK_EQ(desk.flash.historyFrom, kept == sound ? sound : (uint32_t)start);
      const size_t after = desk.saves.size();
      CHECK(after > saves);
      desk.advance(60000);
      CHECK(!desk.pass(supervisor));
      CHECK_EQ(desk.saves.size(), after);
    }
  }
  // A start that cannot save the time keeps it all the same, and saves it at the next try.
  {
    Desk desk;
    desk.flash = lostRecord();
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSaves = 1;
    CHECK(!desk.pass(supervisor));
    CHECK(supervisor.journalUnsaved());
    CHECK_EQ(desk.flash.historyFrom, ss::HISTORY_FROM_UNKNOWN);
    CHECK_EQ(supervisor.journal().historyFrom, (uint32_t)desk.epochBase);
    desk.advance(ss::JOURNAL_RETRY_MS);
    CHECK(!desk.pass(supervisor));
    CHECK(!supervisor.journalUnsaved());
    CHECK_EQ(desk.flash.historyFrom, (uint32_t)desk.epochBase);
  }
  // A record of the requests answered that does not read: lost as the cautious journal's is.
  {
    const char *const files[] = {"{\"req\":5,\"ph\":0}", "{\"req\":5,\"ph\":0,\"ans\":\"9\"}",
                                 "{\"req\":5,\"ph\":0,\"ans\":4294967296}", "{\"req\":5,\"ph\":0,\"ans\":9,\"hf\":-1}",
                                 "{\"req\":5,\"ph\":0,\"ans\":9,\"hf\":1.5}", "{\"ph\":0,\"ans\":9}"};
    for (const char *file : files) {
      JsonDocument doc = parsed(file);
      CHECK_MSG(ss::decodeJournal(doc.as<JsonObjectConst>()).historyFrom == ss::HISTORY_FROM_UNKNOWN, "%s", file);
    }
    JsonDocument whole = parsed("{\"req\":5,\"ph\":0,\"ans\":9}");
    CHECK_EQ(ss::decodeJournal(whole.as<JsonObjectConst>()).historyFrom, 0u);
    JsonDocument known = parsed("{\"req\":5,\"ph\":0,\"ans\":9,\"hf\":1795000000}");
    CHECK_EQ(ss::decodeJournal(known.as<JsonObjectConst>()).historyFrom, 1795000000u);
  }
  // Its text.
  const std::string text = ss::refusalText(ss::REFUSE_HISTORY_LOST);
  CHECK(text.find("may have been carried out already") != std::string::npos);
  CHECK(text.size() < 300);
}

static void testKeptDuty() {
  // keptDutyLeftOut(): both owe a duty to a known controller, and not the same one.
  const uint8_t phases[] = {ss::JOURNAL_IDLE, ss::JOURNAL_RESTARTING, ss::JOURNAL_WRITING};
  const uint8_t controllers[] = {0, 1, 7};
  for (uint8_t jp : phases) {
    for (uint8_t jc : controllers) {
      for (uint8_t kp : phases) {
        for (uint8_t kc : controllers) {
          ss::Journal journal = journalOf(kRequestId + 1, jp);
          journal.controller = jc;
          ss::Journal kept = journalOf(kRequestId, kp);
          kept.controller = kc;
          const bool leftOut = ss::keptDutyLeftOut(journal, kept);
          CHECK_EQ(leftOut, jp != ss::JOURNAL_IDLE && kp != ss::JOURNAL_IDLE && jc != 0 && kc != 0 && jc != kc);
          // Where it is not left out, the merge keeps a duty owed to that controller. A kept duty to
          // a controller it does not know (0) stays out: it was owed to the controller the config
          // names, which the start that kept the file aside owed the cautious look.
          const ss::Journal merged = ss::mergeKeptJournal(journal, kept);
          if (!leftOut && kp != ss::JOURNAL_IDLE && kc != 0) {
            CHECK(merged.phase != ss::JOURNAL_IDLE);
            CHECK_EQ(merged.controller, kc);
          }
          if (leftOut || kp == ss::JOURNAL_IDLE || kc == 0) {
            CHECK_EQ(merged.controller, jc);
            CHECK_EQ(merged.phase, jp);
          }
        }
      }
    }
  }
  // takeKeptDuty(): not while a duty is owed, and then the kept one, at once.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId + 5, ss::JOURNAL_WRITING);
    desk.flash.answeredId = kRequestId + 5;
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    ss::Journal kept = journalOf(kRequestId + 9, ss::JOURNAL_RESTARTING);
    kept.controller = 7;
    kept.readFunction = MB_FC_READ_HOLDING;
    const size_t saves = desk.saves.size();
    CHECK(!supervisor.takeKeptDuty(kept, 0xABCDu, desk.millisNow()));
    CHECK_EQ(desk.saves.size(), saves);
    CHECK_EQ(supervisor.journal().controller, 1);
    CHECK(desk.pass(supervisor));  // the duty owed now is settled
    CHECK(!supervisor.dutyOwed());
    ss::Journal idle = kept;
    idle.phase = ss::JOURNAL_IDLE;
    CHECK(!supervisor.takeKeptDuty(idle, 0xABCDu, desk.millisNow()));
    desk.advance(5000);
    CHECK(supervisor.takeKeptDuty(kept, 0xABCDu, desk.millisNow()));
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(supervisor.journal().phase, ss::JOURNAL_RESTARTING);
    CHECK_EQ(supervisor.journal().controller, 7);
    CHECK_EQ(supervisor.journal().readFunction, MB_FC_READ_HOLDING);
    CHECK_EQ(supervisor.journal().requestId, kRequestId + 9);
    CHECK_EQ(supervisor.journal().answeredId, kRequestId + 9);
    CHECK_EQ(supervisor.journal().keptTaken, 0xABCDu);
    CHECK_EQ(desk.flash.keptTaken, 0xABCDu);  // in flash
    CHECK_EQ(desk.flash.controller, 7);
    CHECK_EQ(supervisor.controllerToUse(1), 7);
    CHECK(givenFunction(supervisor, 1, MB_FC_READ_INPUT) == std::make_pair(0, (int)MB_FC_READ_HOLDING));
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));  // at once, not at the duty's next turn
    // A request that comes now waits for it, and the look goes first.
    desk.bus.slave = 7;
    desk.sim.slaveId = 7;
    desk.choice = ss::FunctionChoice(MB_FC_READ_HOLDING);
    desk.pollFunction = MB_FC_READ_HOLDING;
    desk.configured = 1;
    desk.ready = false;
    CHECK(desk.ask(supervisor, kRequestId + 10));
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(supervisor.requestWaiting());
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 9);
    // A kept journal from a newer firmware, whose phase this one does not know: the cautious one.
    ss::Journal newer = kept;
    newer.phase = ss::JOURNAL_PHASE_LAST + 3;
    newer.requestId = kRequestId + 2;
    CHECK(supervisor.takeKeptDuty(newer, 0x1234u, desk.millisNow()));
    CHECK_EQ(supervisor.journal().phase, ss::JOURNAL_WRITING);
    CHECK_EQ(supervisor.journal().answeredId, kRequestId + 10);  // not lowered
  }
}

static void testBindDuty() {
  // bindDuty(): only a duty owed to no controller that the journal names, and only to a controller.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);  // nothing owed
    CHECK(!supervisor.bindDuty(1, desk.millisNow()));
    CHECK(desk.saves.empty());
    desk.flash = journalOf(kRequestId, ss::JOURNAL_RESTARTING);
    desk.flash.controller = 7;
    desk.boot(supervisor);  // owed to controller 7, which the journal names
    const size_t saves = desk.saves.size();
    CHECK(!supervisor.bindDuty(1, desk.millisNow()));
    CHECK_EQ(desk.saves.size(), saves);
    CHECK_EQ(supervisor.journal().controller, 7);
    CHECK_EQ(supervisor.controllerToUse(2), 7);
  }
  // The twenty-ninth review's case: a start could not read its journal, so the look is owed to
  // the controller the config names, 1, which does not answer. A config names controller 2 now:
  // unbound, the look would go to 2 and settle the duty without asking 1. Bound to 1, it goes to
  // 1 on its timetable, and the duty stays owed until 1 answers, then sends the restart its
  // pending edit waits for.
  {
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.sim.powered = false;  // controller 1
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(supervisor.journal().controller, 0);
    CHECK_EQ(supervisor.controllerToUse(1), 1);
    CHECK_EQ(supervisor.controllerToUse(2), 2);  // unbound: whichever the config names
    CHECK(!supervisor.bindDuty(0, desk.millisNow()));
    const size_t saves = desk.saves.size();
    CHECK(supervisor.bindDuty(1, desk.millisNow()));
    CHECK_EQ(desk.saves.size(), saves + 1);
    CHECK(!supervisor.journalUnsaved());
    CHECK_EQ(supervisor.journal().controller, 1);
    CHECK_EQ(supervisor.journal().readFunction, 0);
    CHECK_EQ(desk.flash.controller, 1);  // in flash
    CHECK_EQ(desk.flash.phase, ss::JOURNAL_WRITING);
    CHECK_EQ(desk.flash.historyFrom, ss::HISTORY_FROM_UNKNOWN);  // and nothing else of it changed
    CHECK(!supervisor.bindDuty(2, desk.millisNow()));  // bound once
    CHECK_EQ(supervisor.journal().controller, 1);
    CHECK_EQ(supervisor.controllerToUse(2), 1);
    CHECK(givenFunction(supervisor, 2, MB_FC_READ_INPUT) == std::make_pair(0, 3));  // not known: the port finds out
    // The client polls controller 2 now, which answers. The look goes to 1, as the client's port
    // for it does (controllerToUse()), without waiting for a poll of 1.
    desk.configured = 2;
    desk.bus.slave = supervisor.controllerToUse(2);
    CHECK(supervisor.mayTalk(desk, desk.line()));
    CHECK(desk.pass(supervisor));
    CHECK(supervisor.dutyOwed());
    CHECK(!desk.bus.log.empty());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK((desk.reports.back().result.notes & ss::NOTE_NOT_ANSWERED) != 0);
    CHECK(desk.reports.back().result.followUp);
    CHECK_EQ(desk.flash.controller, 1);
    // A restart of the client keeps it bound.
    desk.boot(supervisor);
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(supervisor.controllerToUse(2), 1);
    // Controller 1 answers again: the next try settles it.
    desk.sim.powered = true;
    desk.bus.slave = supervisor.controllerToUse(2);
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_RETRY_MS + 1000, 1000), 1);
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.sim.resets, 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.notes & ss::NOTE_NOT_ANSWERED, 0);
    CHECK(!desk.reports.back().result.followUp);
    CHECK_EQ(supervisor.controllerToUse(2), 2);  // settled: the controller the config names
  }
  // A journal that names no controller but holds a read function (written by hand, say): bound,
  // the function is not taken for the bound controller's, and the port finds out.
  {
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.flash.readFunction = MB_FC_READ_HOLDING;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.dutyOwed());
    CHECK(givenFunction(supervisor, 1, MB_FC_READ_INPUT) == std::make_pair(0, (int)MB_FC_READ_INPUT));  // the poll's first
    CHECK(supervisor.bindDuty(1, desk.millisNow()));
    CHECK_EQ(supervisor.journal().readFunction, 0);
    CHECK_EQ(desk.flash.readFunction, 0);
    CHECK(givenFunction(supervisor, 2, MB_FC_READ_INPUT) == std::make_pair(0, 3));
  }
  // Flash does not take the journal that binds it: the binding holds in RAM, journalUnsaved()
  // says so, and maintain() writes it once flash takes it.
  {
    Desk desk;
    desk.flash = ss::cautiousJournal();
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSaves = 1;
    CHECK(supervisor.bindDuty(1, desk.millisNow()));
    CHECK(supervisor.journalUnsaved());
    CHECK_EQ(supervisor.journal().controller, 1);
    CHECK_EQ(desk.flash.controller, 0);
    CHECK_EQ(supervisor.controllerToUse(2), 1);
    supervisor.maintain(desk.millisNow());
    CHECK(supervisor.journalUnsaved());  // not before JOURNAL_RETRY_MS
    desk.advance(ss::JOURNAL_RETRY_MS);
    supervisor.maintain(desk.millisNow());
    CHECK(!supervisor.journalUnsaved());
    CHECK_EQ(desk.flash.controller, 1);
  }
}

static void testWantsPass() {
  // A request waits for a poll that answered; so does a duty owed to the controller the config
  // names. A duty owed to another one does not, and neither does one while no poll runs.
  for (int answered = 0; answered < 2; ++answered) {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = answered == 1;
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(supervisor.wantsPass(desk.clock(), desk.millisNow(), desk.line()), answered == 1);
    desk.held = true;  // not free in this pass: asked all the same
    CHECK_EQ(supervisor.wantsPass(desk.clock(), desk.millisNow(), desk.line()), answered == 1);
    desk.held = false;
    CHECK_EQ(desk.pass(supervisor), answered == 1);
  }
  for (int other = 0; other < 2; ++other) {
    for (int polling = 0; polling < 2; ++polling) {
      Desk desk;
      desk.bus.slave = 7;
      desk.sim.slaveId = 7;
      desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
      desk.flash.controller = 7;
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      desk.configured = other == 1 ? 1 : 7;
      desk.polling = polling == 1;
      desk.ready = false;
      const bool talks = other == 1 || polling == 0;
      CHECK_EQ(supervisor.wantsPass(desk.clock(), desk.millisNow(), desk.line()), talks);
      CHECK_EQ(desk.pass(supervisor), talks);
    }
  }
  // Nothing due: no pass, whatever the poll said.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(!supervisor.wantsPass(desk.clock(), desk.millisNow(), desk.line()));
  }
}

// Supervisor::wantsLine() in the plain cases. Desk::pass() checks it against service() in every
// pass of every other test.
static void testWantsLine() {
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));  // nothing asked, nothing owed
    desk.ask(supervisor, kRequestId);
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    // A request runs only with the clock set and while it is fresh: not before, and not when it
    // is too old or too far ahead.
    CHECK(!supervisor.wantsLine(0.0, desk.millisNow()));
    CHECK(!supervisor.wantsLine(ss::CLOCK_SET_EPOCH - 1.0, desk.millisNow()));
    CHECK(supervisor.wantsLine((double)kRequestId + ss::REQUEST_MAX_AGE_SECONDS, desk.millisNow()));
    CHECK(!supervisor.wantsLine((double)kRequestId + ss::REQUEST_MAX_AGE_SECONDS + 1.0, desk.millisNow()));
    CHECK(supervisor.wantsLine((double)kRequestId - ss::REQUEST_MAX_AHEAD_SECONDS, desk.millisNow()));
    CHECK(!supervisor.wantsLine((double)kRequestId - ss::REQUEST_MAX_AHEAD_SECONDS - 1.0, desk.millisNow()));
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));  // done
  }
  // A request is as fresh as the time it was asked for, which comes apart from its id: the
  // server's clock went back after an earlier request, and its id goes on from that one's.
  for (int askedLater = 0; askedLater < 2; ++askedLater) {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    const uint32_t ahead = kRequestId + 3 * 86400u;  // the earlier request was asked for three days "later"
    const uint32_t at = askedLater == 1 ? kRequestId : 0u;
    CHECK(supervisor.request(ahead + 1, ss::lifepo4Profile(), 0, 0, true, desk.clock(), desk.millisNow(), at));
    desk.collect(supervisor);
    // Without the time it was asked for, the id is that time: three days ahead of the client's clock.
    CHECK_EQ(supervisor.wantsLine(desk.clock(), desk.millisNow()), askedLater == 1);
    CHECK_EQ(supervisor.wantsLine((double)kRequestId + ss::REQUEST_MAX_AGE_SECONDS + 1.0, desk.millisNow()), false);
    if (askedLater == 1) {
      CHECK(supervisor.wantsLine((double)kRequestId + ss::REQUEST_MAX_AGE_SECONDS, desk.millisNow()));
      CHECK(!supervisor.wantsLine((double)kRequestId - ss::REQUEST_MAX_AHEAD_SECONDS - 1.0, desk.millisNow()));
    }
    CHECK_EQ(desk.pass(supervisor), askedLater == 1);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, ahead + 1);
    CHECK_EQ(desk.reports.back().result.outcome, askedLater == 1 ? ss::OUTCOME_PROGRAMMED : ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, askedLater == 1 ? 0u : (uint32_t)ss::REFUSE_STALE);
  }
  {
    // And a request whose id looks fresh is stale by the time it was asked for.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.request(kRequestId, ss::lifepo4Profile(), 0, 0, true, desk.clock(), desk.millisNow(),
                             kRequestId - 2 * 86400u));
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(!desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.refusals, (uint32_t)ss::REFUSE_STALE);
    // A newer request takes its own time, not the one before.
    CHECK(supervisor.request(kRequestId + 1, ss::lifepo4Profile(), 0, 0, true, desk.clock(), desk.millisNow()));
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
  }
  {
    // Waiting for the charger: both limits still hold, up to the moment the run would start.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    desk.epochBase = (double)kRequestId + ss::REQUEST_MAX_AGE_SECONDS - 30.0;  // the request is a day old, nearly
    desk.ask(supervisor, kRequestId);
    CHECK(!desk.pass(supervisor));
    CHECK(holdsWaiting(desk.flash, kRequestId));
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(!supervisor.wantsLine(0.0, desk.millisNow()));  // and not without the clock
    desk.advance(30000);
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    desk.advance(1000);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    desk.ready = true;  // ready, a second too late
    CHECK(!desk.pass(supervisor));
    CHECK(desk.bus.log.empty());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_STALE);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
  }
  {
    // The hour of waiting ends a moment before the charger is ready.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.loopFor(supervisor, ss::REQUEST_WAIT_MS - 1, 600000), 0);
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    desk.advance(1);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    desk.ready = true;
    CHECK(!desk.pass(supervisor));
    CHECK(desk.bus.log.empty());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_STALE);
  }
  {
    // Flash refuses the request: it is refused at once, and nothing wants the line.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSaves = 1;
    desk.ask(supervisor, kRequestId);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_JOURNAL);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(!desk.pass(supervisor));
  }
  {
    // A duty after a start with a journal that could not be read: at once, then at its turns.
    Desk desk;
    ss::Supervisor supervisor;
    supervisor.begin(ss::cautiousJournal(), &desk, desk.millisNow());
    CHECK(supervisor.dutyOwed());
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(supervisor.wantsLine(0.0, desk.millisNow()));  // a duty does not wait for the clock
    desk.sim.powered = false;
    CHECK(desk.pass(supervisor));  // no answer: still owed
    CHECK(supervisor.dutyOwed());
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    desk.advance(ss::DUTY_RETRY_MS - 1);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    desk.advance(1);
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(desk.pass(supervisor));  // the second try: no answer again
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    // A request makes the duty due at once, and runs after it. (The line rests first after the
    // request that got no reply.) It was asked for after the start, by a server whose clock is two
    // minutes ahead: the cautious journal says that one asked for before it, or within ten minutes
    // after it, may have been answered (testHistoryLost()).
    desk.sim.powered = true;
    desk.advance(desk.master.responseTimeoutMs);
    const uint32_t asked = (uint32_t)desk.clock() + 120u;
    CHECK(asked > (uint32_t)desk.epochBase + (uint32_t)ss::HISTORY_MARGIN_SECONDS);
    desk.ask(supervisor, asked);
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(desk.pass(supervisor));  // the duty
    CHECK(!supervisor.dutyOwed());
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(desk.pass(supervisor));  // the request
    CHECK_EQ(desk.reports.back().requestId, asked);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
  }
}

// The client gives up a request that waits when a newer config no longer carries it, or no
// longer suits it (Supervisor::withdraw()).
static void testWithdraw() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  {
    // Waiting for the clock: withdrawn, refused with the reasons given, never taken on again.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.clockSet = false;
    CHECK(!supervisor.withdraw(ss::REFUSE_WITHDRAWN, desk.clock(), desk.millisNow()));  // nothing waits
    CHECK_EQ(supervisor.waitingRequestId(), 0u);
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK_EQ(supervisor.waitingRequestId(), kRequestId);
    CHECK(!desk.pass(supervisor));
    CHECK(!supervisor.withdraw(0, desk.clock(), desk.millisNow()));  // no reason: nothing to do
    CHECK(supervisor.requestWaiting());
    CHECK(supervisor.withdraw(ss::REFUSE_WITHDRAWN | ss::REFUSE_NOT_LIFEPO4, desk.clock(), desk.millisNow()));
    desk.collect(supervisor);
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(supervisor.waitingRequestId(), 0u);
    CHECK(!supervisor.withdraw(ss::REFUSE_WITHDRAWN, desk.clock(), desk.millisNow()));  // once
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    const ss::ProgramResult &result = desk.reports.back().result;
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.refusals, ss::REFUSE_WITHDRAWN | ss::REFUSE_NOT_LIFEPO4);
    CHECK_EQ(result.profileErrors, 0);
    CHECK_EQ(result.planned, 0);
    CHECK(!result.wroteAny);
    CHECK(result.profile.lvdCv == profile.lvdCv && result.profile.absorbCv == profile.absorbCv);
    // The config that carries it again changes nothing, and nothing goes to the controller.
    CHECK(!desk.ask(supervisor, kRequestId));
    desk.clockSet = true;
    CHECK_EQ(desk.loopFor(supervisor, 60000), 0u);
    CHECK(desk.bus.log.empty());
    CHECK_EQ(desk.saves.size(), 3);  // the request, its refusal, and that the refusal went out
    CHECK(settledOn(desk.flash, kRequestId));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    // A newer request is taken on, and runs.
    CHECK(desk.ask(supervisor, kRequestId + 1));
    CHECK_EQ(desk.loopFor(supervisor, 1000), 1u);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
  }
  {
    // Taken on (in the journal) and waiting for the charger: the journal goes back to idle at
    // the next pass, and nothing is sent.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(!desk.pass(supervisor));
    CHECK(holdsWaiting(desk.flash, kRequestId));
    CHECK(supervisor.withdraw(ss::REFUSE_NO_CHARGER, desk.clock(), desk.millisNow()));
    CHECK(desk.flash.reportDue && !holdsWaiting(desk.flash, kRequestId));  // in flash before it goes out
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NO_CHARGER);
    CHECK(settledOn(supervisor.journal(), kRequestId));
    desk.ready = true;
    CHECK(!desk.pass(supervisor));
    CHECK(settledOn(desk.flash, kRequestId));
    CHECK(desk.bus.log.empty());
    CHECK(!supervisor.dutyOwed());
    CHECK(!supervisor.wantsLine(desk.clock(), desk.millisNow()));
    // A restart now owes the controller nothing.
    desk.boot(supervisor);
    CHECK(!supervisor.dutyOwed());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(!desk.ask(supervisor, kRequestId));  // the journal holds it now
  }
  {
    // A duty is owed and a request waits behind it: the request goes, the duty stays and runs.
    Desk desk;
    ss::Supervisor supervisor;
    supervisor.begin(ss::cautiousJournal(), &desk, desk.millisNow());
    desk.ready = false;
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(supervisor.withdraw(ss::REFUSE_WITHDRAWN, desk.clock(), desk.millisNow()));
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_WITHDRAWN);
    CHECK(supervisor.dutyOwed());
    desk.ready = true;
    CHECK(supervisor.wantsLine(desk.clock(), desk.millisNow()));
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().requestId, 0u);  // the journal that could not be read named none
    CHECK_EQ(desk.bus.count('w'), 0);  // a look at a controller that waits for nothing writes nothing
    CHECK(onlyPlanChanged(desk.sim, fresh));
  }
  {
    // The text, and the result as the server shows it.
    ss::ProgramResult result;
    ss::refusedResult(profile, 0, ss::REFUSE_WITHDRAWN, &result);
    checkRoundTrip(result, "withdrawn");
    ss::ProgramResult decoded;
    CHECK(decodes(wireOf(result), &decoded));
    JsonDocument page;
    describedAs(decoded, &page);
    CHECK_EQ(page["reasons"].size(), 1);
    CHECK_HAS(std::string(page["reasons"][0].as<const char *>()), "no longer asked for these values");
  }
}

// What the journal keeps for the client across its restarts, and the one result it holds for
// the server.
static void testJournalKeeps() {
  const ss::Profile profile = ss::lifepo4Profile();

  // A result that had not gone out when the client restarted goes out after it, with the time it
  // came about.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_IDLE);
    desk.flash.reportDue = true;
    desk.flash.reportId = kRequestId;
    desk.flash.reportEpoch = (uint32_t)kClientNow;
    ss::refusedResult(profile, 0, ss::REFUSE_STALE, &desk.flash.report);
    desk.advance(3000);
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      CHECK_EQ(desk.reports[0].requestId, kRequestId);
      CHECK_EQ(desk.reports[0].epoch, (uint32_t)kClientNow);
      CHECK_EQ(desk.reports[0].atMs, 0u);  // the client's millis() when it started: the best it knows
      CHECK_EQ(desk.reports[0].result.refusals, ss::REFUSE_STALE);
    }
    CHECK_EQ(desk.saves.size(), 1);  // that it went out
    CHECK(settledOn(desk.flash, kRequestId));
    CHECK(!desk.ask(supervisor, kRequestId));
  }
  // The newest request it has answered, even one it refused, is remembered across the restart.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK(desk.ask(supervisor, kRequestId + 10, profile, ss::PROFILE_LVD));
    CHECK_EQ(desk.reports.size(), 2);
    ss::Supervisor restarted;
    desk.boot(restarted);
    CHECK_EQ(desk.reports.size(), 2);
    CHECK(!desk.ask(restarted, kRequestId + 10, profile, ss::PROFILE_LVD));
    CHECK(!desk.ask(restarted, kRequestId + 5));
    CHECK(!restarted.requestWaiting());
    CHECK_EQ(desk.reports.size(), 2);
    CHECK(desk.ask(restarted, kRequestId + 11));
  }

  // The slot holds one result. One of an older request never takes the place of one for a newer
  // request that has yet to go out: the server keeps the newest request's result anyway.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);  // the older request owes a look
    ss::Supervisor supervisor;
    desk.ready = false;
    desk.boot(supervisor);
    CHECK(desk.reports.empty());
    // A newer request waits behind the duty and is withdrawn. Its refusal has not gone out yet.
    CHECK(supervisor.request(kRequestId + 100, profile, 0, 0, true, desk.clock(), desk.millisNow()));
    CHECK(supervisor.withdraw(ss::REFUSE_WITHDRAWN, desk.clock(), desk.millisNow()));
    CHECK(supervisor.reportDue() && supervisor.reportRequestId() == kRequestId + 100);
    // The duty runs and ends: its result for the older request is not kept.
    CHECK(supervisor.service(desk, desk.clock(), true));
    CHECK(!supervisor.dutyOwed());
    CHECK(supervisor.reportDue());
    CHECK_EQ(supervisor.reportRequestId(), kRequestId + 100);
    CHECK_EQ(supervisor.report().refusals, ss::REFUSE_WITHDRAWN);
    CHECK(desk.flash.reportDue && desk.flash.reportId == kRequestId + 100);  // and so does flash
    CHECK_EQ(desk.flash.phase, ss::JOURNAL_IDLE);
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 100);
    CHECK(settledOn(desk.flash, kRequestId + 100));
  }
  {
    // A later result of the same request takes the place of one that has not gone out, and so
    // does a result of a newer request.
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.powered = false;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.service(desk, desk.clock(), true));  // no answer: still owed
    CHECK(supervisor.dutyOwed());
    CHECK(supervisor.reportDue() && supervisor.reportRequestId() == kRequestId);
    CHECK_EQ(supervisor.report().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(supervisor.report().notes, ss::NOTE_NOT_ANSWERED);
    desk.sim.powered = true;
    desk.advance(ss::DUTY_RETRY_MS);
    CHECK(supervisor.service(desk, desk.clock(), true));
    CHECK(!supervisor.dutyOwed());
    CHECK_EQ(supervisor.reportRequestId(), kRequestId);
    CHECK_EQ(supervisor.report().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(supervisor.report().notes & ss::NOTE_NOT_ANSWERED, 0);
    CHECK(supervisor.request(kRequestId + 1, profile, ss::PROFILE_HVD, 0, true, desk.clock(), desk.millisNow()));
    CHECK_EQ(supervisor.reportRequestId(), kRequestId + 1);
    CHECK_EQ(supervisor.report().refusals, ss::REFUSE_PROFILE);
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
  }

  // The journal names the controller its run talked to. A duty goes to that one, even when the
  // config names another now and after the client restarted; once it is settled, the config
  // decides again.
  {
    Desk desk;
    desk.bus.slave = 7;
    desk.sim.slaveId = 7;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK_EQ(supervisor.controllerToUse(3), 3);  // nothing owed: the config decides
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    desk.ask(supervisor, kRequestId);
    CHECK(desk.pass(supervisor));
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(desk.flash.controller, 7);
    CHECK_EQ(supervisor.controllerToUse(1), 7);
    desk.advance(20000);
    ss::Supervisor restarted;
    desk.boot(restarted);
    CHECK(restarted.dutyOwed());
    CHECK_EQ(restarted.controllerToUse(1), 7);
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    CHECK(desk.pass(restarted));
    CHECK(!restarted.dutyOwed());
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(restarted.controllerToUse(1), 1);
    CHECK(!editPending(desk.sim));
  }
  {
    // A journal that names no controller, such as one that could not be read: the config decides.
    Desk desk;
    ss::Supervisor supervisor;
    supervisor.begin(ss::cautiousJournal(), &desk, 0);
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(supervisor.controllerToUse(4), 4);
  }

  // A journal whose request that waits is newer than the newest it has answered (this code never
  // writes one): once that request is answered as interrupted, the same config does not bring
  // it back.
  {
    Desk desk;
    desk.flash = ss::emptyJournal();
    desk.flash.waitingId = kRequestId;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(!desk.ask(supervisor, kRequestId));
    CHECK(!supervisor.requestWaiting());
    CHECK(desk.ask(supervisor, kRequestId + 1));
    CHECK(supervisor.requestWaiting());
  }

  // A clock that reads less than CLOCK_SET_EPOCH was never set: a result made then has no time.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.request(kRequestId, profile, ss::PROFILE_HVD, 0, true, 1000.0, desk.millisNow()));
    CHECK(supervisor.reportDue());
    CHECK_EQ(supervisor.reportEpoch(), 0u);
    CHECK(supervisor.request(kRequestId + 1, profile, ss::PROFILE_HVD, 0, true, ss::CLOCK_SET_EPOCH + 5.5,
                             desk.millisNow()));
    CHECK_EQ(supervisor.reportEpoch(), (uint32_t)ss::CLOCK_SET_EPOCH + 5u);
  }

  // A client that starts without its flash cannot read the journal, and so cannot tell whether
  // a run was cut short: it starts from the cautious journal (loadChargerJournal()), and the
  // charger gets a look, which sends the restart that a pending edit waits for. Flash takes
  // nothing, so a request that comes is refused, and nothing is ever written.
  for (int pending = 0; pending < 2; ++pending) {
    Desk desk;
    desk.flash = ss::cautiousJournal();
    if (pending == 1) {
      desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
      desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    }
    desk.failFrom = 0;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.dutyOwed());
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.sim.resets, pending == 1 ? 1 : 0);
    CHECK_EQ(desk.bus.count('w'), 0);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, 0);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.restart, pending == 1 ? ss::RESTART_DONE : ss::RESTART_NOT_NEEDED);
    CHECK_EQ(desk.reports.back().result.notes & ss::NOTE_WAS_PENDING, pending == 1 ? (unsigned)ss::NOTE_WAS_PENDING : 0u);
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_JOURNAL);
    const size_t asked = desk.bus.log.size();
    CHECK_EQ(desk.loopFor(supervisor, 3600000, 60000), 0);
    CHECK_EQ(desk.bus.log.size(), asked);
    CHECK(!desk.ask(supervisor, kRequestId));  // answered once
    CHECK_EQ(desk.bus.count('w'), 0);
    CHECK(sameJournal(desk.flash, 0, ss::JOURNAL_WRITING));  // flash took nothing
    CHECK(!desk.saves.empty());
  }

  // Without a store nothing can be kept, so nothing is taken on.
  {
    Desk desk;
    ss::Supervisor supervisor;
    CHECK(supervisor.request(kRequestId, profile, 0, 0, true, desk.clock(), desk.millisNow()));
    CHECK(!supervisor.requestWaiting());
    CHECK(supervisor.reportDue());
    CHECK_EQ(supervisor.report().refusals, ss::REFUSE_JOURNAL);
    CHECK(!supervisor.service(desk, desk.clock(), true));
    CHECK(desk.bus.log.empty());
  }
}

// What the client knows of the line decides whether programming talks (Supervisor::mayTalk()). A
// request waits for a poll that answers. A duty owed to the controller the config names does too,
// while the client polls. A duty owed to another controller, or owed while no poll runs, is made
// on its own timetable: a controller that waits for its restart may not charge.
static void testLineForDuty() {
  // The config names controller 1 now, and it answers no poll. The duty is owed to controller 7,
  // which waits for its restart: it is made at once.
  {
    Desk desk;
    desk.bus.slave = 7;
    desk.sim.slaveId = 7;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.flash.controller = 7;
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK_EQ(supervisor.controllerToUse(1), 7);
    desk.configured = 1;
    desk.ready = false;
    CHECK(supervisor.mayTalk(desk, desk.line()));
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.sim.resets, 1);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(!desk.reports.back().result.followUp);
    // Settled: a request goes to the controller the config names, and waits for its poll.
    CHECK(desk.ask(supervisor, kRequestId + 1));
    CHECK(!supervisor.mayTalk(desk, desk.line()));
    CHECK_EQ(desk.loopFor(supervisor, 600000), 0);
    CHECK(supervisor.requestWaiting());
  }
  // The same duty, owed to the controller the config names: a poll that gets no answer shows a
  // dead link, and the duty waits for one that answers, however long. No try is spent on it.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.ready = false;
    CHECK(!supervisor.mayTalk(desk, desk.line()));
    CHECK_EQ(desk.loopFor(supervisor, 2 * 86400000ull, 60000), 0);
    CHECK(desk.bus.log.empty());
    CHECK(supervisor.dutyOwed());
    desk.ready = true;
    CHECK(desk.pass(supervisor));  // at the first pass with a poll that answered
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
  }
  // No poll runs: the charger is off in the config. A duty is made all the same, at once and
  // then on its timetable while the controller does not answer: DUTY_FAST_TRIES tries
  // DUTY_RETRY_MS apart, then one every DUTY_SLOW_RETRY_MS.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.powered = false;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.polling = false;
    desk.ready = false;
    CHECK(desk.pass(supervisor));
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK((desk.reports.back().result.notes & ss::NOTE_NOT_ANSWERED) != 0);
    CHECK(desk.reports.back().result.followUp);
    CHECK_EQ(desk.loopFor(supervisor, 2 * ss::DUTY_RETRY_MS + 30000, 1000), ss::DUTY_FAST_TRIES - 1);
    // The last fast try was half a minute ago: the next is due a day after it.
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_SLOW_RETRY_MS - ss::DUTY_RETRY_MS, 60000), 0);
    CHECK_EQ(desk.loopFor(supervisor, 2 * ss::DUTY_RETRY_MS, 60000), 1);
    CHECK(supervisor.dutyOwed());
    // The controller answers again, and waits for its restart: the next try settles it.
    desk.sim.powered = true;
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_SLOW_RETRY_MS, 60000), 1);
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.notes & ss::NOTE_NOT_ANSWERED, 0);
    CHECK(!desk.reports.back().result.followUp);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
  }
  // The same, and the link that the client starts for the duty does not start. The tries are
  // made all the same, on a port that reaches no controller (NoLinkPort), and keep the duty's
  // timetable, rather than coming in every pass: each sends nothing, and its result answers the
  // request that the client's restart cut short, as interrupted, with NOTE_NO_LINK in place of
  // NOTE_NOT_ANSWERED. The duty stays owed, and the try after the link starts settles it.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.reports.empty());  // the journal speaks for the request: the look answers it
    desk.polling = false;
    desk.ready = false;
    desk.linkFails = true;
    CHECK(desk.pass(supervisor));
    CHECK(desk.bus.log.empty());
    CHECK(supervisor.dutyOwed());
    CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_WRITING));
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      const ss::ProgramResult &result = desk.reports.back().result;
      CHECK_EQ(desk.reports.back().requestId, kRequestId);
      CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
      CHECK_EQ(result.notes, ss::NOTE_NO_LINK);
      CHECK(result.followUp);
      CHECK(!result.wroteAny);
      CHECK_EQ(result.seen, 0);
    }
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_RETRY_MS - 1000, 1000), 0);
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_RETRY_MS + 30000, 1000), ss::DUTY_FAST_TRIES - 1);
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_SLOW_RETRY_MS - ss::DUTY_RETRY_MS, 60000), 0);
    CHECK_EQ(desk.loopFor(supervisor, 2 * ss::DUTY_RETRY_MS, 60000), 1);
    CHECK(desk.bus.log.empty());
    CHECK_EQ(desk.reports.size(), 1 + ss::DUTY_FAST_TRIES);
    CHECK_EQ(desk.reports.back().result.notes, ss::NOTE_NO_LINK);
    CHECK(supervisor.dutyOwed());
    CHECK(editPending(desk.sim));
    // The link starts again: the next try reads the controller, and restarts it.
    desk.linkFails = false;
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_SLOW_RETRY_MS, 60000), 1);
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.sim.resets, 1);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(desk.reports.back().result.notes, ss::NOTE_WAS_PENDING);
    CHECK(!desk.reports.back().result.followUp);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
  }
  // A run of this start that wrote, and did not learn whether its restart worked. Then the poll
  // stops (the charger is switched off in the config), and the link that its look starts does not
  // start: the run's result goes out again with NOTE_NO_LINK, on the timetable, and the run is
  // taken up again once the link starts.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(desk.pass(supervisor));
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(supervisor.dutyOwed());
    CHECK(editPending(desk.sim));
    desk.polling = false;
    desk.ready = false;
    desk.linkFails = true;
    const size_t asked = desk.bus.log.size();
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_RETRY_MS + 30000, 1000), 1);
    CHECK_EQ(desk.bus.log.size(), asked);
    CHECK_EQ(desk.reports.size(), 2);
    if (desk.reports.size() == 2) {
      const ss::ProgramResult &result = desk.reports.back().result;
      CHECK_EQ(desk.reports.back().requestId, kRequestId);
      CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
      CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
      CHECK_EQ(result.notes, desk.reports.front().result.notes | ss::NOTE_NO_LINK);
      CHECK(result.followUp);
      CHECK(result.wroteAny);
    }
    CHECK(supervisor.dutyOwed());
    desk.linkFails = false;
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_RETRY_MS, 1000), 1);
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.reports.size(), 3);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(desk.reports.back().result.notes & ss::NOTE_NO_LINK, 0);
    CHECK(holdsProfile(desk.sim, ss::lifepo4Profile()));
  }
  // While no poll runs a request never runs: after its hour it is refused, and nothing is sent.
  {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.polling = false;
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(!supervisor.mayTalk(desk, desk.line()));
    CHECK_EQ(desk.loopFor(supervisor, ss::REQUEST_WAIT_MS + 60000, 60000), 0);
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NO_CHARGER);
    CHECK(desk.bus.log.empty());
  }
  // Nobody talks to the charger while a firmware update is being staged, a duty or not, and none
  // while the line rests after a request that got no reply.
  {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_RESTARTING);
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.held = true;
    for (int polling = 0; polling < 2; ++polling) {
      desk.polling = polling != 0;
      for (int configured = 0; configured < 3; ++configured) {
        desk.configured = configured;  // 1 is the controller of the duty: journalOf()
        CHECK(!supervisor.mayTalk(desk, desk.line()));
      }
    }
    CHECK_EQ(desk.loopFor(supervisor, 600000), 0);
    desk.held = false;
    desk.polling = false;
    const Asked miss = {'r', 0x0022, 0, ss::SSIO_NO_REPLY, desk.sim.elapsedMs(), desk.sim.elapsedMs()};
    desk.bus.log.push_back(miss);  // a request of a poll, a moment ago
    CHECK(desk.lineResting());
    CHECK(!supervisor.mayTalk(desk, desk.line()));
    desk.bus.log.clear();
    CHECK(supervisor.mayTalk(desk, desk.line()));
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
  }
}

// Who has the line in a pass of the client's loop (ss::LineTurns).
static void testLineTurns() {
  // After a poll the others have the next pass with the line free, when they want it, and then
  // the poll has the line again.
  {
    ss::LineTurns turns;
    CHECK(!turns.pollWaits(true));  // nothing has polled yet: the poll comes first
    turns.afterPoll(true, false);
    CHECK(turns.pollWaits(true));
    CHECK(!turns.pollWaits(false));  // they have nothing to do: the poll goes on
    turns.afterPoll(false, false);   // their pass
    CHECK(!turns.pollWaits(true));
    turns.afterPoll(false, false);   // a pass that was not due to poll
    CHECK(!turns.pollWaits(true));
  }
  // They keep their turn while the line rests, however many passes that lasts.
  {
    ss::LineTurns turns;
    turns.afterPoll(true, true);
    for (int i = 0; i < 100; ++i) {
      CHECK(turns.pollWaits(true));
      turns.afterPoll(false, true);
    }
    CHECK(turns.pollWaits(true));
    turns.afterPoll(false, false);
    CHECK(!turns.pollWaits(true));
  }
  // A pass with the line free in which they have nothing to do ends their turn.
  {
    ss::LineTurns turns;
    turns.afterPoll(true, false);
    CHECK(!turns.pollWaits(false));
    turns.afterPoll(false, false);
    CHECK(!turns.pollWaits(true));
  }
  // The client's loop, as the third review of PR 335 found it: a poll every 5 s, a Modbus
  // timeout of 4 s, and a controller the config names that does not answer. Every poll waits
  // out its timeout, the line rests for one more, and the poll is due again before the rest
  // ends. A look owed to another controller wants the line all the while. Before LineTurns the
  // others had only the pass right after a poll, which the rest took from them every time.
  {
    const uint64_t intervalMs = 5000, timeoutMs = 4000, passMs = 100, untilMs = 600000;
    for (int kept = 0; kept < 2; ++kept) {
      ss::LineTurns turns;
      bool polledLastPass = false;  // the rule before
      uint64_t now = 0, lastPoll = 0, restUntil = 0;
      unsigned polls = 0, theirs = 0, longestWait = 0, wait = 0;
      bool first = true;
      while (now < untilMs) {
        const bool othersWant = true;
        const bool waits = kept ? turns.pollWaits(othersWant) : polledLastPass && othersWant;
        bool polled = false;
        if (!waits && (first || now - lastPoll >= intervalMs) && now >= restUntil) {
          first = false;
          lastPoll = now;
          now += timeoutMs;  // SolarManager::poll(): no reply comes
          restUntil = now + timeoutMs;
          polled = true;
          ++polls;
        }
        const bool resting = now < restUntil;
        if (kept) {
          turns.afterPoll(polled, resting);
        } else {
          polledLastPass = polled;
        }
        if (!polled && !resting) {
          ++theirs;  // serviceChargerProgramming(): allowed, and the line is free
          wait = 0;
        } else if (++wait > longestWait) {
          longestWait = wait;
        }
        now += passMs;
      }
      CHECK(polls > 50);
      if (kept) {
        CHECK_MSG(theirs + 1 >= polls, "%u polls, and the others had %u passes", polls, theirs);
        CHECK_MSG(longestWait * passMs <= 2 * timeoutMs + passMs, "the others waited %u passes",
                  longestWait);
      } else {
        CHECK_EQ(theirs, 0);  // the rule before starved them
      }
    }
  }
}

// The Modbus function a port reads a controller with (ss::FunctionChoice,
// Supervisor::readFunctionChoice()), and a look at a controller that answers one function only.
struct FunctionDesk : ss::FunctionReader {
  SimSunSaver sim;
  ModbusMaster master;
  std::vector<std::pair<uint8_t, uint16_t> > asked;  // function, register

  FunctionDesk() : master(sim) { sim.configure(9600, MB_8N2); }

  ss::IoStatus readWith(uint8_t function, uint16_t addr, uint16_t *raw) override {
    asked.push_back(std::make_pair(function, addr));
    uint16_t word = 0;
    const MbResult result = master.readRegisters(sim.slaveId, function, addr, 1, &word);
    if (result.status == MB_OK) {
      *raw = word;
      return ss::SSIO_OK;
    }
    return result.status == MB_EXCEPTION ? ss::SSIO_REFUSED : ss::SSIO_NO_REPLY;
  }
};

// The requests of a function that reached the controller.
static size_t requestsWith(const SimSunSaver &sim, uint8_t function) {
  size_t n = 0;
  for (size_t i = 0; i < sim.requests.size(); ++i) {
    n += sim.requests[i].size() > 1 && sim.requests[i][1] == function ? 1 : 0;
  }
  return n;
}

static void testReadFunction() {
  uint16_t raw = 0;
  // A function that is known is the only one asked, also when the controller refuses it.
  for (uint8_t known = 3; known <= 4; ++known) {
    FunctionDesk desk;
    desk.sim.readHolding = known != 3;
    desk.sim.readInput = known != 4;
    ss::FunctionChoice choice(known);
    CHECK_EQ(choice.function(), known);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_REFUSED);
    CHECK_EQ(desk.asked.size(), 1);
    CHECK_EQ(desk.asked[0].first, known);
    CHECK_EQ(choice.function(), known);
  }
  // Not known, and the controller answers both: function 3, and that is known from then on.
  {
    FunctionDesk desk;
    ss::FunctionChoice choice;
    CHECK_EQ(choice.function(), 0);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(raw, desk.sim.regs[0x0008]);
    CHECK_EQ(choice.function(), 3);
    CHECK_EQ(choice.read(desk, 0x0009, &raw), ss::SSIO_OK);
    CHECK_EQ(desk.asked.size(), 2);
    CHECK(desk.asked[0].first == 3 && desk.asked[1].first == 3);
  }
  // Not known, and the controller refuses function 3: the register is asked again with 4 at
  // once, and 4 is kept. A register it refuses with 4 then is refused: no second try.
  {
    FunctionDesk desk;
    desk.sim.readHolding = false;
    desk.sim.regs[0x0008] = 0x1234;
    ss::FunctionChoice choice(0);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(raw, 0x1234);
    CHECK_EQ(choice.function(), 4);
    CHECK_EQ(desk.asked.size(), 2);
    CHECK(desk.asked[0] == std::make_pair((uint8_t)3, (uint16_t)0x0008));
    CHECK(desk.asked[1] == std::make_pair((uint8_t)4, (uint16_t)0x0008));
    CHECK_EQ(choice.read(desk, 0x0009, &raw), ss::SSIO_OK);
    CHECK_EQ(desk.asked.back().first, 4);
    desk.sim.regs.erase(0x0009);
    CHECK_EQ(choice.read(desk, 0x0009, &raw), ss::SSIO_REFUSED);
    CHECK_EQ(desk.asked.size(), 4);
    CHECK_EQ(choice.function(), 4);
  }
  // Not known, and a register the controller does not have: both refuse it, nothing is known
  // yet, and the next register finds the function.
  {
    FunctionDesk desk;
    desk.sim.regs.erase(0x0030);
    ss::FunctionChoice choice;
    CHECK_EQ(choice.read(desk, 0x0030, &raw), ss::SSIO_REFUSED);
    CHECK_EQ(desk.asked.size(), 2);
    CHECK_EQ(choice.function(), 0);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(choice.function(), 3);
    CHECK_EQ(desk.asked.size(), 3);
  }
  // Not known: function 3 is refused, and the other gets no reply. That is a miss: the run rests
  // the line after it. A request without a reply is not asked again here.
  {
    FunctionDesk desk;
    desk.sim.readHolding = false;
    desk.sim.failNext(SimSunSaver::FAULT_NONE);
    desk.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
    ss::FunctionChoice choice;
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_NO_REPLY);
    CHECK_EQ(desk.asked.size(), 2);
    CHECK_EQ(choice.function(), 0);
    desk.sim.powered = false;
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_NO_REPLY);
    CHECK_EQ(desk.asked.size(), 3);  // silence with function 3 is no refusal
    desk.sim.powered = true;
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(choice.function(), 4);
  }

  // How long one read may take: while the function is to be found, a register refused with
  // function 3 is asked again, two requests, since the refusal need not come within the timeout
  // (libmodbus waits for its later parts in turn). Known, one request.
  {
    FunctionDesk desk;
    desk.sim.readHolding = false;
    ss::FunctionChoice choice;
    CHECK_EQ(choice.readLimitMs(8100), 2u * 8100u);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(choice.readLimitMs(8100), 8100u);
    CHECK_EQ(ss::FunctionChoice(3).readLimitMs(2600), 2600u);
    CHECK_EQ(ss::FunctionChoice(4).readLimitMs(2600), 2600u);
    CHECK_EQ(ss::FunctionChoice(0).readLimitMs(2600), 2u * 2600u);
  }

  // Told to ask function 4 first while the function is to be found out (a duty's port, whose run
  // read its controller with 4): 4 first, and 3 at once for a register refused with it, which is
  // kept once the controller answers it. Answered with 4, one request.
  {
    FunctionDesk desk;
    desk.sim.readInput = false;
    desk.sim.regs[0x0008] = 0x2345;
    ss::FunctionChoice choice(0, 4);
    CHECK_EQ(choice.function(), 0);
    CHECK_EQ(choice.firstAsked(), 4);
    CHECK_EQ(choice.readLimitMs(2600), 2u * 2600u);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(raw, 0x2345);
    CHECK_EQ(desk.asked.size(), 2);
    CHECK(desk.asked[0] == std::make_pair((uint8_t)4, (uint16_t)0x0008));
    CHECK(desk.asked[1] == std::make_pair((uint8_t)3, (uint16_t)0x0008));
    CHECK_EQ(choice.function(), 3);
    CHECK_EQ(choice.firstAsked(), 3);
    CHECK_EQ(choice.readLimitMs(2600), 2600u);
    CHECK_EQ(choice.read(desk, 0x0009, &raw), ss::SSIO_OK);
    CHECK_EQ(desk.asked.size(), 3);
    CHECK_EQ(desk.asked.back().first, 3);
  }
  {
    FunctionDesk desk;
    ss::FunctionChoice choice(0, 4);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(desk.asked.size(), 1);
    CHECK_EQ(desk.asked[0].first, 4);
    CHECK_EQ(choice.function(), 4);
    // Told 3, or nothing it knows, first: function 3 first. A function it knows goes before.
    CHECK_EQ(ss::FunctionChoice(0, 3).firstAsked(), 3);
    CHECK_EQ(ss::FunctionChoice(0, 0).firstAsked(), 3);
    CHECK_EQ(ss::FunctionChoice(0, 9).firstAsked(), 3);
    CHECK_EQ(ss::FunctionChoice(3, 4).firstAsked(), 3);
    CHECK_EQ(ss::FunctionChoice(3, 4).function(), 3);
    CHECK_EQ(ss::FunctionChoice(4, 3).function(), 4);
  }
  // Told 4 first, refused with both: nothing is known, and the next register asks 4 first again.
  {
    FunctionDesk desk;
    desk.sim.regs.erase(0x0030);
    ss::FunctionChoice choice(0, 4);
    CHECK_EQ(choice.read(desk, 0x0030, &raw), ss::SSIO_REFUSED);
    CHECK_EQ(desk.asked.size(), 2);
    CHECK_EQ(choice.function(), 0);
    CHECK_EQ(choice.firstAsked(), 4);
    CHECK_EQ(choice.read(desk, 0x0008, &raw), ss::SSIO_OK);
    CHECK_EQ(desk.asked.size(), 3);
    CHECK_EQ(desk.asked.back().first, 4);
    CHECK_EQ(choice.function(), 4);
  }

  // Which function the Supervisor gives a port: the poll's, known, for a request; for a duty
  // (thirty-second review), one to ask first while the port finds the function out again: the
  // one its run read its controller with, else the poll's for the controller the config names.
  {
    ss::Supervisor supervisor;
    supervisor.begin(ss::emptyJournal(), nullptr, 0);
    CHECK(givenFunction(supervisor, 1, 4) == std::make_pair(4, 4));  // a request: what the poll found
    CHECK(givenFunction(supervisor, 1, 3) == std::make_pair(3, 3));
    CHECK(givenFunction(supervisor, 1, 0) == std::make_pair(0, 3));  // no poll answered: found out
    ss::Journal owed = journalOf(kRequestId, ss::JOURNAL_WRITING);
    owed.controller = 7;
    owed.readFunction = 4;
    supervisor.begin(owed, nullptr, 0);
    CHECK(givenFunction(supervisor, 1, 3) == std::make_pair(0, 4));  // the duty's controller, as its run read it
    CHECK(givenFunction(supervisor, 1, 0) == std::make_pair(0, 4));
    CHECK(givenFunction(supervisor, 7, 3) == std::make_pair(0, 4));  // the poll reads that very controller now
    CHECK(givenFunction(supervisor, 7, 0) == std::make_pair(0, 4));
    owed.readFunction = 0;  // a journal that knows none
    supervisor.begin(owed, nullptr, 0);
    CHECK(givenFunction(supervisor, 1, 4) == std::make_pair(0, 3));  // the poll's is another controller's
    CHECK(givenFunction(supervisor, 7, 4) == std::make_pair(0, 4));  // the poll's, of the duty's controller
    CHECK(givenFunction(supervisor, 7, 0) == std::make_pair(0, 3));
    supervisor.begin(ss::cautiousJournal(), nullptr, 0);
    CHECK_EQ(supervisor.controllerToUse(1), 1);
    CHECK(givenFunction(supervisor, 1, 4) == std::make_pair(0, 4));
    CHECK(givenFunction(supervisor, 1, 3) == std::make_pair(0, 3));
    CHECK(givenFunction(supervisor, 1, 0) == std::make_pair(0, 3));
    // A journal that names no controller: its function speaks for none. And one that owes
    // nothing: a request reads with what the poll found, and with nothing else.
    ss::Journal nameless = ss::cautiousJournal();
    nameless.readFunction = 4;
    supervisor.begin(nameless, nullptr, 0);
    CHECK(givenFunction(supervisor, 1, 0) == std::make_pair(0, 3));
    CHECK(givenFunction(supervisor, 1, 3) == std::make_pair(0, 3));
    ss::Journal settled = journalOf(kRequestId, ss::JOURNAL_IDLE);
    settled.readFunction = 4;
    supervisor.begin(settled, nullptr, 0);
    CHECK(givenFunction(supervisor, 1, 0) == std::make_pair(0, 3));
    CHECK(givenFunction(supervisor, 1, 3) == std::make_pair(3, 3));
  }

  // A run on a controller that answers function 4 only, the client restarting while it writes,
  // and then the charger off in the config and another controller named: no poll finds a
  // function. The look reads with the one in the journal, and settles the duty.
  {
    const ss::Profile profile = ss::lifepo4Profile();
    Desk desk;
    desk.bus.slave = 7;
    desk.sim.slaveId = 7;
    desk.sim.readHolding = false;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.ask(supervisor, kRequestId, profile));
    desk.dieAtRequest = ss::ITEM_COUNT + 6;  // among the writes
    bool died = false;
    try {
      desk.pass(supervisor);
    } catch (const PowerLoss &) {
      died = true;
    }
    CHECK(died);
    CHECK_EQ(desk.flash.phase, ss::JOURNAL_WRITING);
    CHECK_EQ(desk.flash.controller, 7);
    CHECK_EQ(desk.flash.readFunction, MB_FC_READ_INPUT);
    CHECK(editPending(desk.sim));
    desk.reports.clear();
    desk.boot(supervisor);
    desk.configured = 2;
    desk.polling = false;
    desk.ready = false;
    desk.pollFunction = 0;
    const size_t holdingBefore = requestsWith(desk.sim, MB_FC_READ_HOLDING);
    CHECK_EQ(holdingBefore, 0);
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(requestsWith(desk.sim, MB_FC_READ_HOLDING), 0);
    CHECK(!desk.reports.empty() && desk.reports.back().result.outcome == ss::OUTCOME_INTERRUPTED &&
          (desk.reports.back().result.notes & ss::NOTE_NOT_ANSWERED) == 0 && !desk.reports.back().result.followUp);
  }
  // A journal that could not be read knows no function either, and the charger is off: the look
  // finds function 4 with its first request.
  {
    Desk desk;
    desk.sim.readHolding = false;
    desk.flash = ss::cautiousJournal();
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.polling = false;
    desk.ready = false;
    desk.pollFunction = 0;
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.sim.resets, 1);
    CHECK_EQ(requestsWith(desk.sim, MB_FC_READ_HOLDING), 1);  // the first, refused
    CHECK(requestsWith(desk.sim, MB_FC_READ_INPUT) >= 4);
  }

  // The thirty-second review's case: a run read controller 1 with function 3, and the client
  // restarted among the writes. Since then a miss on the live registers has turned the poll's
  // function to 4 (readRegistersWithFallback()), which this controller refuses for the fault
  // words (here for every register). The duty asks with its run's function first and settles.
  // Before, it read with the poll's 4 as known, was refused, and stayed owed for as long as the
  // poll's function stayed 4.
  //
  // And the other way round (`swapped`): the journal's function is one the controller refuses
  // now (one put in since, say), and the poll's is the one it answers. The duty asks with the
  // journal's first, is refused, asks the other one at once, and settles.
  for (int swapped = 0; swapped < 2; ++swapped) {
    const ss::Profile profile = ss::lifepo4Profile();
    Desk desk;
    desk.pollFunction = MB_FC_READ_HOLDING;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.ask(supervisor, kRequestId, profile));
    desk.dieAtRequest = ss::ITEM_COUNT + 6;  // among the writes
    bool died = false;
    try {
      desk.pass(supervisor);
    } catch (const PowerLoss &) {
      died = true;
    }
    CHECK(died);
    CHECK_EQ(desk.flash.phase, ss::JOURNAL_WRITING);
    CHECK_EQ(desk.flash.controller, 1);
    CHECK_EQ(desk.flash.readFunction, MB_FC_READ_HOLDING);
    CHECK(editPending(desk.sim));
    desk.reports.clear();
    desk.boot(supervisor);
    desk.pollFunction = MB_FC_READ_INPUT;
    if (swapped == 0) {
      desk.sim.readInput = false;
    } else {
      desk.sim.readHolding = false;
    }
    CHECK(givenFunction(supervisor, 1, MB_FC_READ_INPUT) == std::make_pair(0, (int)MB_FC_READ_HOLDING));
    const size_t inputBefore = requestsWith(desk.sim, MB_FC_READ_INPUT);
    const size_t holdingBefore = requestsWith(desk.sim, MB_FC_READ_HOLDING);
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    if (swapped == 0) {
      CHECK_EQ(requestsWith(desk.sim, MB_FC_READ_INPUT), inputBefore);  // never asked with the poll's
    } else {
      CHECK_EQ(requestsWith(desk.sim, MB_FC_READ_HOLDING), holdingBefore + 1);  // the first, refused
      CHECK(requestsWith(desk.sim, MB_FC_READ_INPUT) >= inputBefore + 4);
    }
    CHECK(!desk.reports.empty() && desk.reports.back().result.outcome == ss::OUTCOME_INTERRUPTED &&
          (desk.reports.back().result.notes & ss::NOTE_NOT_ANSWERED) == 0 && !desk.reports.back().result.followUp);
  }
  // A journal that could not be read knows no function: the look asks with the poll's first, and
  // with the other one at once for a register the controller refuses with it. Before, the poll's
  // was taken as known, and a controller that refuses it for the fault words left the look owed.
  {
    Desk desk;
    desk.sim.readInput = false;
    desk.flash = ss::cautiousJournal();
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.pollFunction = MB_FC_READ_INPUT;
    CHECK(givenFunction(supervisor, 1, MB_FC_READ_INPUT) == std::make_pair(0, (int)MB_FC_READ_INPUT));
    CHECK(desk.pass(supervisor));
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.sim.resets, 1);
    CHECK_EQ(requestsWith(desk.sim, MB_FC_READ_INPUT), 1);  // the first, refused
    CHECK(requestsWith(desk.sim, MB_FC_READ_HOLDING) >= 4);
  }
}

static void testSupervisorSweeps() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  const size_t length = quietRun().size();

  // The client loses its power as it is about to make any one request of a run, or to write
  // any one journal, or just after flash took it. With the controller still powered, and with
  // the controller on the same supply, so that it restarts as well.
  for (int both = 0; both < 2; ++both) {
    for (size_t at = 0; at <= length; ++at) {
      Desk desk;
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      desk.dieAtRequest = at;
      if (both == 1) {
        desk.onDeath = [&desk]() { powerCycle(desk.sim); };
      }
      bool died = false;
      try {
        desk.ask(supervisor, kRequestId);
        desk.pass(supervisor);
      } catch (const PowerLoss &) {
        died = true;
      }
      CHECK_EQ(died, at < length);
      if (!died) {
        CHECK_EQ(desk.reports.size(), 1);
        continue;  // the run that nothing cut short
      }
      CHECK(desk.reports.empty());  // a result is only said once its run has ended
      checkAfterRestart(desk, fresh, profile, both == 1 ? "client and controller gone at request" : "client gone at request",
                        at, both == 1);
    }
    // The journal is written five times: the request, the two commit points, the result, and
    // that the result has gone out.
    for (size_t save = 0; save < 5; ++save) {
      for (int after = 0; after < 2; ++after) {
        Desk desk;
        ss::Supervisor supervisor;
        desk.boot(supervisor);
        desk.dieAtSave = save;
        desk.dieAfterSave = after == 1;
        if (both == 1) {
          desk.onDeath = [&desk]() { powerCycle(desk.sim); };
        }
        bool died = false;
        try {
          desk.ask(supervisor, kRequestId);
          desk.pass(supervisor);
        } catch (const PowerLoss &) {
          died = true;
        }
        CHECK(died);
        CHECK_EQ(desk.reports.size(), save == 4 ? 1u : 0u);  // the last write follows the result's way out
        checkAfterRestart(desk, fresh, profile, after == 1 ? "client gone after journal write" : "client gone at journal write",
                          save, both == 1);
      }
    }
  }

  // The same with a controller that was waiting for a restart before the run began.
  for (size_t at = 0; at < length; at += 3) {
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    chargeForPending(desk.sim);
    desk.dieAtRequest = at;
    bool died = false;
    try {
      desk.ask(supervisor, kRequestId);
      desk.pass(supervisor);
    } catch (const PowerLoss &) {
      died = true;
    }
    if (!died) {
      continue;
    }
    const ss::Journal held = desk.flash;
    const bool waited = editPending(desk.sim);
    desk.advance(20000);
    ss::Supervisor restarted;
    desk.boot(restarted);
    desk.loopFor(restarted, 5000);
    if (held.phase == ss::JOURNAL_IDLE) {
      // Before the first commit point the client had sent nothing, and owes nothing: the
      // controller waits as it did before, and the next run restarts it first.
      CHECK_MSG(editPending(desk.sim) == waited, "pending before, client gone at request %u", (unsigned)at);
    } else {
      CHECK_MSG(!editPending(desk.sim), "pending before, client gone at request %u: still waiting", (unsigned)at);
    }
    CHECK_MSG(!restarted.dutyOwed() && desk.flash.phase == ss::JOURNAL_IDLE, "pending before, client gone at request %u", (unsigned)at);
    desk.ask(restarted, kRequestId + 600);
    desk.loopFor(restarted, 3000);
    CHECK_MSG(ss::outcomeIsGood(desk.reports.back().result.outcome) && holdsProfile(desk.sim, profile) && !editPending(desk.sim),
              "pending before, client gone at request %u: the next request ended as %s", (unsigned)at,
              ss::outcomeName(desk.reports.back().result.outcome));
    CHECK_EQ(desk.bus.disorder, 0);
  }
}

// ============================================================================
// The time limit
// ============================================================================

// The moment from a run's first step at which only its shortest safe end is left.
static uint32_t cutFor(uint16_t timeoutMs) { return ss::runCutMs(timeoutMs, ss::modbusRequestLimitMs(timeoutMs)); }

// Moves the clock on to the cut of the run under way, as if the run had come so far by then. The
// run began with the first request in the log.
static void toCut(Station &station) {
  const uint32_t cut = cutFor((uint16_t)station.master.responseTimeoutMs);
  const uint64_t into = station.bus.log.empty() ? 0 : station.sim.elapsedMs() - station.bus.log.front().at;
  if (into < cut) {
    station.sim.advance((uint32_t)(cut - into));
  }
}

// A hook that moves the clock on to the cut just before the request with index `at` goes out.
static void cutAt(Station &station, size_t at) {
  station.bus.before = [&station, at](size_t index, char, uint16_t) {
    if (index == at) {
      toCut(station);
    }
  };
}

// The look a run left owed, taken up while the controller does not answer: it settles nothing.
// The result stays as the run left it, and the controller is still owed a look: it may still
// wait for its restart.
static void lookWhileDead(Station &station) {
  const ss::ProgramResult before = station.programmer.result();
  const size_t had = station.bus.log.size();
  station.sim.powered = false;
  CHECK(station.programmer.resume());
  station.drive();
  station.sim.powered = true;
  const ss::ProgramResult &after = station.programmer.result();
  CHECK_EQ(station.bus.log.size() - had, ss::READ_ATTEMPTS);  // the first fault word, and no more
  for (size_t i = had; i < station.bus.log.size(); ++i) {
    CHECK_EQ(station.bus.log[i].kind, 'r');
  }
  CHECK_EQ(after.outcome, before.outcome);
  CHECK_EQ(after.restart, before.restart);
  CHECK_EQ(after.notes, before.notes);
  CHECK_EQ(after.loadStateAfter, before.loadStateAfter);
  for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
    CHECK_EQ(after.entries[i].status, before.entries[i].status);
  }
  CHECK(after.followUp);
  CHECK(station.programmer.controllerUnknown());
}

// A run that wrote sends a restart command after its last write.
static bool restartFollowsWrites(const std::vector<Asked> &log) {
  bool owed = false;
  for (size_t i = 0; i < log.size(); ++i) {
    if (log[i].kind == 'w') {
      owed = true;
    } else if (log[i].kind == 'c') {
      owed = false;
    }
  }
  return !owed;
}

// The client's loop is held for the whole of a run. No request of a run ends later than
// RUN_LIMIT_MS after its first step, whatever the Modbus timeout and however the line behaves.
// Past the cut only the shortest safe end is left: nothing more is written, a controller that was
// written to still gets its restart command, and one that may still wait for its restart is owed
// a later look. The limit is on the run's requests: what the client's flash takes for the journal
// comes on top (see the slow flash below).
static void testTimeLimit() {
  const ss::Profile profile = ss::lifepo4Profile();
  const SimSunSaver fresh;
  CHECK_EQ(ss::RUN_LIMIT_MS, 60000u);
  CHECK_EQ(cutFor(4000), 30000u);  // the longest timeout a client's config allows leaves half a minute
  CHECK_EQ(cutFor(1000), 51000u);
  // How long ArduinoModbus may hold one request: a reply that stops part way costs up to 2 s more,
  // and one that answers another request a whole timeout more.
  CHECK_EQ(ss::modbusRequestLimitMs(500), 2600u);
  CHECK_EQ(ss::modbusRequestLimitMs(1000), 3100u);
  CHECK_EQ(ss::modbusRequestLimitMs(2000), 4100u);
  CHECK_EQ(ss::modbusRequestLimitMs(2500), 5100u);
  CHECK_EQ(ss::modbusRequestLimitMs(4000), 8100u);
  // How long the client's port reads a reply before it reads as empty: libmodbus then gives up
  // within 1.5 s, or a timeout for a reply that came whole but answers another request, and the
  // request ends within the limit above with 50 ms to spare. Counted from just before the request
  // goes out, the port reads 50 ms past the timeout, and 550 ms at timeouts of 1.5 s or less.
  CHECK_EQ(ss::modbusReplyLimitMs(500), 1050u);
  CHECK_EQ(ss::modbusReplyLimitMs(1000), 1550u);
  CHECK_EQ(ss::modbusReplyLimitMs(1500), 2050u);
  CHECK_EQ(ss::modbusReplyLimitMs(1800), 2050u);
  CHECK_EQ(ss::modbusReplyLimitMs(2000), 2050u);
  CHECK_EQ(ss::modbusReplyLimitMs(4000), 4050u);
  for (uint32_t timeout = 500; timeout <= 4000; ++timeout) {
    const uint32_t reply = ss::modbusReplyLimitMs((uint16_t)timeout);
    const uint32_t giveUp = timeout > ss::MODBUS_GIVE_UP_MS ? timeout : (uint32_t)ss::MODBUS_GIVE_UP_MS;
    CHECK(reply >= timeout + ss::MODBUS_FRAMES_MS / 2);
    CHECK(reply + giveUp + ss::MODBUS_FRAMES_MS / 2 <= ss::modbusRequestLimitMs((uint16_t)timeout));
  }
  // The wait for a quiet line before a request of a run fits in the half of the frames' allowance
  // that comes before the port's limit, with room for the drain and the run's hook; the gap it
  // watches first (4 ms at 9600 baud), a reply to the client's requests that starts in it (17 ms
  // at the longest) and the gap after it fit in the wait, with 5 ms to spare.
  CHECK_EQ(ss::MODBUS_QUIET_WAIT_MS, 30u);
  CHECK(ss::MODBUS_QUIET_WAIT_MS + 10u <= ss::MODBUS_FRAMES_MS / 2);
  CHECK(4u + 17u + 4u + 5u <= ss::MODBUS_QUIET_WAIT_MS);
  CHECK_EQ(ss::runRestMs(400), 500u);
  CHECK_EQ(ss::runRestMs(1000), 1000u);
  CHECK_EQ(ss::runRestMs(4000), 4000u);
  // At the shortest timeout, the room that the writes leave the last restart command decides.
  CHECK_EQ(cutFor(500), 54300u);
  CHECK_EQ(ss::runCutMs(1000, 20000), 19000u);
  CHECK_EQ(ss::runCutMs(9000, ss::modbusRequestLimitMs(9000)), 0u);

  // The run of the finding: a 4 s timeout, and a controller that is gone after the restart
  // command that follows the writes. Twenty probes, each with its rest, would take 160 s.
  {
    Desk desk;
    desk.master.responseTimeoutMs = 4000;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    desk.ask(supervisor, kRequestId);
    const uint64_t began = desk.clockMs;
    CHECK(desk.pass(supervisor));
    const uint64_t took = desk.clockMs - began;
    CHECK_MSG(took > cutFor(4000) && took <= ss::RUN_LIMIT_MS, "the run took %llu ms", (unsigned long long)took);
    CHECK_EQ(desk.reports.size(), 1);
    if (desk.reports.size() == 1) {
      const ss::ProgramResult &result = desk.reports[0].result;
      CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
      CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
      CHECK(result.followUp);
      CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
      CHECK(result.probes < ss::BACK_PROBES);
      CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    }
    CHECK(supervisor.dutyOwed());
    // Its later look has a minute of its own, and ends the run as it would have ended.
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    CHECK_EQ(desk.loopFor(supervisor, ss::DUTY_RETRY_MS + 1000, 60000), 1u);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK((desk.reports.back().result.notes & ss::NOTE_TIME_LIMIT) != 0);  // it tells how the run went
    CHECK(!supervisor.dutyOwed());
    CHECK(!editPending(desk.sim));
  }

  // The limit is on a run's requests, and no deadline for the call that runs it
  // (Supervisor::service()): the forty-first review. The journal goes to flash before the first
  // restart command, before the first write and with the result, and the client waits for each
  // of those writes. The time of the first two counts towards the limit, so less is left for the
  // requests after them, and none ends past it. The third comes after the last request: the call
  // returns later than the run's requests ended by that write at least, and later than the limit
  // when the run came near it. No flash is as slow as these: they show where the time goes.
  {
    struct SlowFlash {
      uint32_t saveMs;   // what flash takes for one journal
      uint8_t outcome;
      uint16_t notes;    // besides NOTE_SW1_OFF, which this controller always has
      int writes;
      int restarts;
      bool pastLimit;    // the call returned later than RUN_LIMIT_MS after it began
    };
    const SlowFlash kSlowFlash[] = {
        {0, ss::OUTCOME_PROGRAMMED, 0, 15, 2, false},
        {3000, ss::OUTCOME_PROGRAMMED, 0, 15, 2, false},
        // Two writes of the journal take 40 s of the minute: the run still writes and restarts the
        // controller, and has no time left to read the registers again.
        {20000, ss::OUTCOME_UNVERIFIED, ss::NOTE_TIME_LIMIT | ss::NOTE_VERIFY_INCOMPLETE, 15, 2, true},
        // They take 54 s: no write of a register would leave the last restart command its room.
        {27000, ss::OUTCOME_NO_LINK, ss::NOTE_TIME_LIMIT, 0, 1, true},
        // The first takes longer than the limit by itself: the restart command is not sent.
        {70000, ss::OUTCOME_NO_LINK, ss::NOTE_TIME_LIMIT, 0, 0, true},
    };
    for (size_t i = 0; i < sizeof(kSlowFlash) / sizeof(kSlowFlash[0]); ++i) {
      const SlowFlash &slow = kSlowFlash[i];
      Desk desk;
      ss::Supervisor supervisor;
      desk.boot(supervisor);
      desk.ask(supervisor, kRequestId);
      desk.notecardDown = true;  // the pass is the run alone: the result waits in the journal
      desk.saveMs = slow.saveMs;
      const size_t savesBefore = desk.saves.size();
      const uint64_t began = desk.clockMs;
      CHECK(desk.pass(supervisor));
      const uint64_t took = desk.clockMs - began;
      const std::vector<Asked> &log = desk.bus.log;
      CHECK(!log.empty());
      if (log.empty()) {
        continue;
      }
      // The run's first step waited for the line to settle, the poll's last request having ended
      // just before the pass: the minute runs from that step.
      const uint64_t waited = desk.bus.settleTold;
      CHECK(waited >= 400 && waited <= ss::SETTLE_MS);
      const uint64_t span = log.back().end - log.front().at;
      for (size_t at = 0; at < log.size(); ++at) {
        CHECK_MSG(waited + log[at].end - log.front().at <= (uint64_t)ss::RUN_LIMIT_MS,
                  "flash takes %u ms: request %u ended %llu ms into the run", (unsigned)slow.saveMs, (unsigned)at,
                  (unsigned long long)(waited + log[at].end - log.front().at));
      }
      // The call takes the time of its requests and rests, and of every write of the journal.
      const size_t saves = desk.saves.size() - savesBefore;
      CHECK_EQ(saves, slow.restarts == 0 ? 2u : 3u);
      CHECK_MSG(took >= waited + span + slow.saveMs && took <= waited + span + (uint64_t)saves * slow.saveMs,
                "flash takes %u ms: the call took %llu ms, its requests %llu ms after a pause of %llu ms",
                (unsigned)slow.saveMs, (unsigned long long)took, (unsigned long long)span, (unsigned long long)waited);
      CHECK_MSG((took > (uint64_t)ss::RUN_LIMIT_MS) == slow.pastLimit, "flash takes %u ms: the call took %llu ms",
                (unsigned)slow.saveMs, (unsigned long long)took);
      CHECK(supervisor.reportDue() && desk.flash.reportDue);
      const ss::ProgramResult &result = supervisor.report();
      CHECK_EQ(result.outcome, slow.outcome);
      CHECK_EQ(result.notes & (uint16_t)~(uint16_t)ss::NOTE_SW1_OFF, slow.notes);
      CHECK_EQ(desk.bus.count('w'), slow.writes);
      CHECK_EQ(desk.bus.count('c'), slow.restarts);
      CHECK_EQ(result.wroteAny, slow.writes != 0);
      CHECK(!result.followUp && !supervisor.dutyOwed());
      CHECK(!editPending(desk.sim));
      CHECK_EQ(holdsProfile(desk.sim, profile), slow.writes != 0);
      CHECK(slow.writes != 0 || desk.sim.regs == fresh.regs);
      CHECK(sameJournal(desk.flash, kRequestId, ss::JOURNAL_IDLE));
      // The request has had its answer, however the run went: the same config again asks nothing.
      CHECK(!desk.ask(supervisor, kRequestId));
      desk.saveMs = 0;
      desk.notecardDown = false;
      desk.collect(supervisor);
      CHECK_EQ(desk.reports.size(), 1);
    }
  }

  // How long a run can hold a client whose watchdog runs (runHoldLimitMs()): the forty-second
  // review. A write of the journal to flash has no limit of its own, and nobody feeds the
  // watchdog during one: a port feeds it before each request and while it rests, and nowhere
  // else. So from the moment the client lets a run start, having fed its watchdog then at the
  // latest, the run's first step comes within the watchdog's time (its first request, or the
  // rest in which it waits for the line to settle), its last feeding within RUN_LIMIT_MS of that
  // step, and the call returns within the watchdog's time of that feeding: or the watchdog has
  // restarted the client by then. What must not come due while a run holds the client keeps the
  // run from starting, by the sum of the three: the client's relays
  // (relayTimeRunsOutDuringChargerRun()).
  {
    CHECK_EQ(ss::runHoldLimitMs(0), (uint32_t)ss::RUN_LIMIT_MS);
    CHECK_EQ(ss::runHoldLimitMs(30000), 120000u);
    // The client's: 30 s, and an eighth more for the watchdog's own clock.
    const uint32_t kWatchdogMs = 33750;
    const uint32_t kHoldMs = ss::runHoldLimitMs(kWatchdogMs);
    CHECK_EQ(kHoldMs, 127500u);

    enum {
      PLAIN,    // a request waits, and the journal is in order
      HISTORY,  // the start lost its record of the requests answered, and the clock comes with the
                // request: the pass first writes the journal with the time of that start
      RETRY,    // a look is owed, and flash did not take the journal ten minutes ago: the pass first
                // writes it again
      LOOK,     // a look is owed after a start
      NO_LINK,  // and the link for it does not start: the pass makes no request
      BEFORE_COUNT
    };
    enum {
      ANSWERS,  // every request, at once
      SLOW,     // every request, just within the Modbus timeout
      GONE,     // the controller is gone after the restart command that follows the writes
      DEAD,     // nothing answers
      LINE_COUNT
    };
    struct Held {
      bool bitten;         // the watchdog restarted the client
      uint64_t took;       // from the moment the run was let start to the return, or to that restart
      uint64_t toFirst;    // from that moment to the first feeding of a request or a rest: kNoTime for none
      uint64_t fedSpan;    // from that feeding to the last
      uint64_t afterLast;  // and from the last to the end
      size_t saves;        // journals written in the call
      size_t requests;
    };
    // `polled`: a poll ended just before the pass, as a Desk has it, and the turn begins with the
    // pause for the line to settle. Without one it begins with a request.
    const auto hold = [&](int before, int line, uint16_t timeoutMs, uint32_t saveMs,
                          const std::vector<uint32_t> &slowSaves, bool polled) {
      Desk desk;
      if (!polled) {
        desk.polledAgoMs = kNoPoll;
      }
      desk.master.responseTimeoutMs = timeoutMs;
      desk.notecardDown = true;  // the pass is the call alone: a result waits in the journal
      ss::Supervisor supervisor;
      switch (before) {
        case HISTORY:
          desk.clockSet = false;
          desk.flash = lostRecord();
          desk.boot(supervisor);
          desk.advance(3 * 3600000ull);
          desk.clockSet = true;
          CHECK(desk.ask(supervisor, (uint32_t)desk.clock()));
          break;
        case RETRY:
          desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
          desk.sim.powered = false;  // the look after the start gets no answer,
          desk.boot(supervisor);
          desk.failSaves = 1;        // and flash does not take the journal that says so
          CHECK(desk.pass(supervisor));
          CHECK_EQ(desk.failSaves, 0u);
          desk.sim.powered = true;
          // The loop slept: its next pass has the look's next turn, and the journal's.
          desk.advance(ss::DUTY_RETRY_MS + 1000);
          break;
        case LOOK:
          desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
          desk.boot(supervisor);
          break;
        case NO_LINK:
          desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
          desk.polling = false;
          desk.linkFails = true;
          desk.boot(supervisor);
          break;
        default:
          desk.boot(supervisor);
          CHECK(desk.ask(supervisor, kRequestId));
          break;
      }
      if (before == RETRY || before == LOOK) {
        // The controller was written to and waits for its restart: the look sends the command.
        desk.sim.regs[A_ARRAY_FAULT] = (uint16_t)(desk.sim.regs[A_ARRAY_FAULT] | EDIT_ARRAY);
        desk.sim.regs[A_LOAD_FAULT] = (uint16_t)(desk.sim.regs[A_LOAD_FAULT] | EDIT_LOAD);
      }
      switch (line) {
        case SLOW:
          desk.sim.responseDelayMs = timeoutMs - 100u;
          break;
        case GONE:
          desk.bus.before = [&desk](size_t, char kind, uint16_t) {
            if (kind == 'c' && desk.bus.count('w') > 0) {
              desk.sim.powered = false;
            }
          };
          break;
        case DEAD:
          desk.sim.powered = false;
          break;
        default:
          break;
      }
      desk.saveMs = saveMs;
      desk.slowSaves = slowSaves;
      const size_t savesBefore = desk.saves.size();
      const size_t requestsBefore = desk.bus.log.size();
      desk.watch(kWatchdogMs);
      const uint64_t began = desk.clockMs;
      try {
        CHECK(desk.pass(supervisor));
        CHECK(!desk.bitten);
      } catch (const PowerLoss &) {
        CHECK(desk.bitten);
      }
      Held held = {desk.bitten, desk.clockMs - began, kNoTime, 0, 0, desk.saves.size() - savesBefore,
                   desk.bus.log.size() - requestsBefore};
      if (desk.firstFedAt != kNoTime) {
        held.toFirst = desk.firstFedAt - began;
        held.fedSpan = desk.lastFedAt - desk.firstFedAt;
        held.afterLast = desk.clockMs - desk.lastFedAt;
      }
      return held;
    };

    // Whatever flash takes for a journal, on every line and with every Modbus timeout.
    const uint32_t kSaveMs[] = {0, 1000, 5000, 15000, 25000, 29000, 33000, kWatchdogMs - 1, kWatchdogMs, 40000, 70000};
    const uint16_t kTimeouts[] = {1000, 4000};
    uint64_t longest = 0;
    unsigned restarts = 0;
    for (int before = 0; before < BEFORE_COUNT; ++before) {
      for (int line = 0; line < LINE_COUNT; ++line) {
        for (const uint16_t timeout : kTimeouts) {
          for (size_t s = 0; s < 2 * sizeof(kSaveMs) / sizeof(kSaveMs[0]); ++s) {
            const uint32_t saveMs = kSaveMs[s / 2];
            const bool polled = s % 2 == 0;  // each with a poll just before the pass, and without
            const Held held = hold(before, line, timeout, saveMs, std::vector<uint32_t>(), polled);
            const bool fed = held.toFirst != kNoTime;
            CHECK_MSG(held.took <= kHoldMs, "setup %d, line %d, timeout %u, flash %u ms: held for %llu ms", before, line,
                      (unsigned)timeout, (unsigned)saveMs, (unsigned long long)held.took);
            // A request went out unless the link did not start, or the watchdog was first.
            CHECK_MSG(fed == (held.requests != 0) && (fed || held.bitten || before == NO_LINK),
                      "setup %d, line %d, timeout %u, flash %u ms: %u requests", before, line, (unsigned)timeout,
                      (unsigned)saveMs, (unsigned)held.requests);
            if (fed) {
              CHECK_MSG(held.toFirst < kWatchdogMs && held.fedSpan <= (uint64_t)ss::RUN_LIMIT_MS,
                        "setup %d, line %d, timeout %u, flash %u ms: first fed after %llu ms, and for %llu ms", before,
                        line, (unsigned)timeout, (unsigned)saveMs, (unsigned long long)held.toFirst,
                        (unsigned long long)held.fedSpan);
            }
            // The end comes within the watchdog's time of the last feeding: the return, or the
            // restart, which comes at that time to the millisecond.
            const uint64_t unfed = fed ? held.afterLast : held.took;
            CHECK_MSG(held.bitten ? unfed == kWatchdogMs : unfed < kWatchdogMs,
                      "setup %d, line %d, timeout %u, flash %u ms: %llu ms unfed at the end, restarted %d", before, line,
                      (unsigned)timeout, (unsigned)saveMs, (unsigned long long)unfed, held.bitten ? 1 : 0);
            CHECK(saveMs != 0 || !held.bitten);
            CHECK(saveMs < kWatchdogMs || held.bitten);  // every call writes the journal once at least
            longest = held.took > longest ? held.took : longest;
            restarts += held.bitten ? 1u : 0u;
          }
        }
      }
    }
    CHECK(restarts > 0);

    // The longest: flash holds the client for all but a millisecond of the watchdog's time before
    // the run's first request, and once more after its last, around a run that takes most of its
    // minute. That is longer than the minute and the watchdog's time once: its time counts twice.
    // A millisecond more before the run or after it, and the watchdog restarts the client.
    // (Nothing is said of a poll here: after a write that long the line has settled, and where a
    // run does begin with that pause, the pause is part of its minute.)
    for (const uint16_t timeout : kTimeouts) {
      for (int line = SLOW; line <= GONE; ++line) {
        const Held plain = hold(HISTORY, line, timeout, 0, std::vector<uint32_t>(), false);
        CHECK(!plain.bitten && plain.toFirst == 0 && plain.saves >= 2 && plain.afterLast < kWatchdogMs);
        if (plain.bitten || plain.saves < 2 || plain.afterLast >= kWatchdogMs) {
          continue;
        }
        std::vector<uint32_t> slow(plain.saves, 0u);
        slow.front() = kWatchdogMs - 1;
        slow.back() = kWatchdogMs - 1 - (uint32_t)plain.afterLast;
        const Held worst = hold(HISTORY, line, timeout, 0, slow, false);
        CHECK(!worst.bitten);
        CHECK_EQ(worst.requests, plain.requests);
        CHECK_EQ(worst.toFirst, kWatchdogMs - 1);
        CHECK_EQ(worst.fedSpan, plain.fedSpan);
        CHECK_EQ(worst.afterLast, kWatchdogMs - 1);
        CHECK_EQ(worst.took, plain.fedSpan + 2ull * (kWatchdogMs - 1));
        CHECK_MSG(worst.took > (uint64_t)ss::RUN_LIMIT_MS + kWatchdogMs && worst.took <= kHoldMs,
                  "line %d, timeout %u: held for %llu ms", line, (unsigned)timeout, (unsigned long long)worst.took);
        longest = worst.took > longest ? worst.took : longest;

        slow.front() += 1;
        const Held early = hold(HISTORY, line, timeout, 0, slow, false);
        CHECK(early.bitten && early.requests == 0);
        CHECK_EQ(early.took, kWatchdogMs);
        slow.front() -= 1;
        slow.back() += 1;
        const Held late = hold(HISTORY, line, timeout, 0, slow, false);
        CHECK(late.bitten);
        CHECK_EQ(late.requests, plain.requests);
        CHECK_EQ(late.took, worst.took + 1);
        CHECK(late.took <= kHoldMs);
      }
    }
    CHECK_MSG(longest > (uint64_t)ss::RUN_LIMIT_MS + kWatchdogMs && longest <= kHoldMs, "the longest hold: %llu ms",
              (unsigned long long)longest);
  }

  // The controller never comes back from the first restart command: at a 2 s timeout the time
  // limit ends the wait before BACK_PROBES does. Nothing was written.
  {
    Station station;
    station.master.responseTimeoutMs = 2000;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c') {
        station.sim.resetDownMs = 3600UL * 1000UL;
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK(result.probes < ss::BACK_PROBES);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK_EQ(station.bus.count('w'), 0);
    const uint64_t took = station.bus.log.back().end - station.bus.log.front().at;
    CHECK_MSG(took > cutFor(2000) && took <= ss::RUN_LIMIT_MS, "the run took %llu ms", (unsigned long long)took);
  }

  // The cut comes as the first restart command is due: it is not sent, since nothing has been
  // written that needs it.
  {
    Station station;
    cutAt(station, ss::ITEM_COUNT - 1);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_NOT_NEEDED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(station.bus.count('c'), 0);
    CHECK_EQ(station.bus.log.size(), ss::ITEM_COUNT);
    CHECK_EQ(station.sim.resets, 0);
    CHECK(!result.followUp);
    CHECK(onlyPlanChanged(station.sim, fresh));
  }
  // The cut comes during the first reading: the run ends there.
  {
    Station station;
    cutAt(station, 10);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(station.bus.log.size(), 11u);
    CHECK_EQ(station.bus.count('c') + station.bus.count('w'), 0);
  }

  // The cut comes as the third register is written: its read-back follows, then the restart
  // command, and nothing more is written. A probe that the restarting controller misses ends
  // the wait, so the run owes it a look.
  {
    const size_t thirdWrite = ss::ITEM_COUNT + 4 + 4;  // two writes with their read-backs before it
    Station station;
    cutAt(station, thirdWrite);
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(station.bus.log[thirdWrite].kind, 'w');
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(station.bus.count('w'), 3);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 3);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), ss::PLAN_ENTRIES - 3 - 2);
    CHECK_EQ(station.bus.log[thirdWrite + 1].kind, 'r');  // the read-back
    CHECK_EQ(station.bus.log[thirdWrite + 1].addr, station.bus.log[thirdWrite].addr);
    CHECK_EQ(station.bus.log[thirdWrite + 2].kind, 'c');
    CHECK_EQ(station.bus.log.size(), thirdWrite + 4);  // and one probe
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.bus.disorder, 0);
    checkPauses(station);
    // Taken up again, with a time limit of its own: the controller had restarted.
    station.bus.before = nullptr;
    station.sim.advance(5000);
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 3);
    CHECK(!editPending(station.sim));
    CHECK(!station.programmer.controllerUnknown());
    CHECK(onlyPlanChanged(station.sim, fresh) && beforeOrTarget(station.sim, fresh, profile));
  }

  // The same, and the read-back of that register gets no reply: past the cut it is not asked
  // again, and the restart command follows.
  {
    const size_t thirdWrite = ss::ITEM_COUNT + 4 + 4;
    Station station;
    station.bus.before = [&station, thirdWrite](size_t index, char, uint16_t) {
      if (index == thirdWrite) {
        toCut(station);
      } else if (index == thirdWrite + 1) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(station.bus.log[thirdWrite].kind, 'w');
    CHECK_EQ(station.bus.log[thirdWrite + 1].kind, 'r');
    CHECK_EQ(station.bus.log[thirdWrite + 1].status, ss::SSIO_NO_REPLY);
    CHECK_EQ(station.bus.log[thirdWrite + 2].kind, 'c');
    CHECK_EQ(station.bus.count('w'), 3);
    CHECK(result.followUp);
    checkPauses(station);
  }

  // The third register is written just before the cut at a 4 s timeout, and from that write on
  // every reply answers another request: ArduinoModbus holds each request twice the timeout and
  // more then. A read-back would leave the last restart command no room, so the command follows
  // the write at once, and the run ends within RUN_LIMIT_MS owing the controller a look.
  {
    const size_t thirdWrite = ss::ITEM_COUNT + 4 + 4;
    Station station;
    station.master.responseTimeoutMs = 4000;
    station.bus.stretchFrom = thirdWrite;
    unsigned stepsBefore = 0;
    station.bus.before = [&station, &stepsBefore, thirdWrite](size_t index, char, uint16_t) {
      if (index == thirdWrite - 1) {
        const uint64_t into = station.sim.elapsedMs() - station.bus.log.front().at;
        CHECK(into < cutFor(4000) - 1000);
        station.sim.advance((uint32_t)(cutFor(4000) - 1000 - into));  // to a second before the cut
      }
      stepsBefore = station.steps;
    };
    const ss::ProgramResult &result = station.run();
    const std::vector<Asked> &log = station.bus.log;
    const uint64_t start = log.front().at;
    CHECK_EQ(log.size(), thirdWrite + 2);
    CHECK_EQ(log[thirdWrite].kind, 'w');
    CHECK(log[thirdWrite].at - start < cutFor(4000));
    CHECK_EQ(log[thirdWrite + 1].kind, 'c');  // without the read-back
    CHECK_MSG(log.back().end - start <= ss::RUN_LIMIT_MS, "the run took %llu ms",
              (unsigned long long)(log.back().end - start));
    // No request fits after the rest that would follow the command: the run ends with its step,
    // and does not rest first.
    CHECK_EQ(station.steps, stepsBefore + 1);
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 2);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_NO_ANSWER), 1);  // written, and not read back
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.bus.disorder, 0);
    checkPauses(station);
    // The controller did take both: the write, and the restart.
    CHECK_EQ(reg(station.sim, log[thirdWrite].addr), log[thirdWrite].value);
    CHECK(!editPending(station.sim));
    // The look that is owed finds it restarted, and leaves nothing owed.
    station.bus.stretchFrom = (size_t)-1;
    station.bus.before = nullptr;
    station.sim.advance(5000);
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
  }

  // At the edge of the time limit: a request that may end at the limit exactly is still made.
  // The same timeout and replies; the third register is written 27.7 s into the run. Its
  // read-back follows the 8.1 s the write takes and a 4 s rest, at 39.8 s, which leaves the last
  // restart command its 8.1 s after another rest: the read-back is made, the command goes out at
  // 51.9 s, and the run ends at 60 s exactly. A millisecond later the read-back would not leave the
  // command that room, and the command follows the write without it.
  for (const uint32_t late : {0u, 1u}) {
    const size_t thirdWrite = ss::ITEM_COUNT + 4 + 4;
    const uint32_t request = ss::modbusRequestLimitMs(4000);
    const uint32_t readBackAt = ss::RUN_LIMIT_MS - 2 * request - ss::runRestMs(4000);
    CHECK_EQ(readBackAt, 39800u);
    Station station;
    station.master.responseTimeoutMs = 4000;
    station.bus.stretchFrom = thirdWrite;
    unsigned stepsBefore = 0;
    station.bus.before = [&station, &stepsBefore, thirdWrite, request, readBackAt, late](size_t index, char, uint16_t) {
      if (index == thirdWrite) {
        const uint64_t into = station.sim.elapsedMs() - station.bus.log.front().at;
        const uint64_t writeAt = readBackAt - request - 4000 + late;  // the line rests 4 s after its miss
        CHECK(into <= writeAt);
        station.sim.advance((uint32_t)(writeAt - into));
      }
      stepsBefore = station.steps;
    };
    const ss::ProgramResult &result = station.run();
    const std::vector<Asked> &log = station.bus.log;
    const uint64_t start = log.front().at;
    CHECK_EQ(log[thirdWrite].kind, 'w');
    CHECK_EQ(log[thirdWrite].status, ss::SSIO_NO_REPLY);
    if (late == 0) {
      CHECK_EQ(log.size(), thirdWrite + 3);
      CHECK_EQ(log[thirdWrite + 1].kind, 'r');
      CHECK_EQ(log[thirdWrite + 1].at - start, readBackAt);
      CHECK_EQ(log[thirdWrite + 2].kind, 'c');
      CHECK_EQ(log[thirdWrite + 2].at - start, ss::RUN_LIMIT_MS - request);
      CHECK_EQ(log.back().end - start, ss::RUN_LIMIT_MS);
    } else {
      CHECK_EQ(log.size(), thirdWrite + 2);
      CHECK_EQ(log[thirdWrite + 1].kind, 'c');  // without the read-back
      CHECK_EQ(log[thirdWrite + 1].at - start, readBackAt + late);
      CHECK(log.back().end - start < ss::RUN_LIMIT_MS);
    }
    CHECK_EQ(station.steps, stepsBefore + 1);
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 2);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_NO_ANSWER), 1);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK(result.followUp);
    CHECK_EQ(reg(station.sim, log[thirdWrite].addr), log[thirdWrite].value);
    CHECK(!editPending(station.sim));
    CHECK_EQ(station.bus.disorder, 0);
    checkPauses(station);
  }

  // The same timeout, and the request before the last restart command takes far longer than the
  // bus says one may (a line that sends a byte at a time): the read-back of the third register,
  // past the cut, holds the client 16 s. No time is left for the restart command then, so the
  // run ends without it and owes the controller the look that sends it. The second time the
  // controller restarts by itself before that look (it was switched off and on).
  for (const bool restartsByItself : {false, true}) {
    const size_t thirdWrite = ss::ITEM_COUNT + 4 + 4;
    Station station;
    station.master.responseTimeoutMs = 4000;
    station.bus.stretchFrom = thirdWrite + 1;
    station.bus.overrunMs = 8000;
    unsigned stepsBefore = 0;
    station.bus.before = [&station, &stepsBefore, thirdWrite](size_t index, char, uint16_t) {
      stepsBefore = station.steps;
      if (index == thirdWrite - 1) {
        const uint64_t into = station.sim.elapsedMs() - station.bus.log.front().at;
        CHECK(into < cutFor(4000) - 1000);
        station.sim.advance((uint32_t)(cutFor(4000) - 1000 - into));
      } else if (index == thirdWrite) {
        station.sim.responseDelayMs = 3850;  // its acknowledgement comes as the timeout ends
      } else if (index == thirdWrite + 1) {
        station.sim.responseDelayMs = 20;
      }
    };
    const ss::ProgramResult &result = station.run();
    const std::vector<Asked> &log = station.bus.log;
    const uint64_t start = log.front().at;
    CHECK_EQ(log.size(), thirdWrite + 2);
    CHECK_EQ(log[thirdWrite].kind, 'w');
    CHECK_EQ(log[thirdWrite].status, ss::SSIO_OK);
    CHECK(log[thirdWrite].at - start < cutFor(4000));
    CHECK_EQ(log[thirdWrite + 1].kind, 'r');  // the read-back, past the cut
    CHECK(log[thirdWrite + 1].at - start >= cutFor(4000));
    CHECK_EQ(log[thirdWrite + 1].status, ss::SSIO_NO_REPLY);
    CHECK_MSG(log.back().end - start <= ss::RUN_LIMIT_MS, "the run took %llu ms", (unsigned long long)(log.back().end - start));
    CHECK_EQ(station.bus.count('c'), 1);  // the one before the writes only
    CHECK_EQ(station.steps, stepsBefore + 1);  // it ends as soon as it sees the time gone
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_NO_ANSWER), 1);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK(editPending(station.sim));  // the controller waits for its restart
    checkPauses(station);
    // A look while the line is dead leaves the command owed.
    station.bus.stretchFrom = (size_t)-1;
    station.bus.before = nullptr;
    station.sim.advance(5000);
    lookWhileDead(station);
    CHECK_EQ(station.bus.count('c'), 1);
    station.sim.advance(5000);
    if (restartsByItself) {
      station.sim.regs[A_ARRAY_FAULT] = (uint16_t)(reg(station.sim, A_ARRAY_FAULT) & ~EDIT_ARRAY);
      station.sim.regs[A_LOAD_FAULT] = (uint16_t)(reg(station.sim, A_LOAD_FAULT) & ~EDIT_LOAD);
    }
    // The next look sends the restart command, and settles it; or finds that the controller no
    // longer waits, sends nothing, and settles it all the same.
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(station.bus.count('c'), restartsByItself ? 1 : 2);
    CHECK_EQ(result.outcome, ss::OUTCOME_STOPPED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
    CHECK(!editPending(station.sim));
  }

  // And once every register is written: the first look at the controller while it waits for
  // its restart holds the client 20 s. Without its last restart command the run is no
  // programming, though every register read back what was written: the controller waits.
  {
    Station station;
    station.master.responseTimeoutMs = 4000;
    station.bus.overrunMs = 12000;
    unsigned stepsBefore = 0;
    station.bus.before = [&station, &stepsBefore](size_t index, char kind, uint16_t addr) {
      stepsBefore = station.steps;
      if (kind == 'r' && addr == A_LOAD_STATE && station.bus.count('w') == 15 && station.bus.count('c') == 1) {
        const uint64_t into = station.sim.elapsedMs() - station.bus.log.front().at;
        CHECK(into < cutFor(4000) - 100);
        station.sim.advance((uint32_t)(cutFor(4000) - 100 - into));
        station.bus.stretchFrom = index;
      }
    };
    const ss::ProgramResult &result = station.run();
    const std::vector<Asked> &log = station.bus.log;
    const uint64_t start = log.front().at;
    CHECK_EQ(log.back().addr, A_LOAD_STATE);
    CHECK_EQ(log.back().status, ss::SSIO_NO_REPLY);
    CHECK_MSG(log.back().end - start <= ss::RUN_LIMIT_MS, "the run took %llu ms", (unsigned long long)(log.back().end - start));
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.steps, stepsBefore + 1);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK(editPending(station.sim));
    station.bus.stretchFrom = (size_t)-1;
    station.bus.before = nullptr;
    station.sim.advance(5000);
    // A look while the line is dead does not make it programming: the command is still owed.
    lookWhileDead(station);
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(station.bus.count('c'), 1);
    station.sim.advance(5000);
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(!result.followUp);
    CHECK(!editPending(station.sim));
  }

  // And after the last restart command, which the controller took: the read of its load faults
  // holds the client 20 s. It answered the first fault word, so its restart is unconfirmed, and
  // the registers that could not be read again are marked so.
  {
    Station station;
    station.master.responseTimeoutMs = 4000;
    station.bus.overrunMs = 12000;
    unsigned stepsBefore = 0;
    station.bus.before = [&station, &stepsBefore](size_t index, char kind, uint16_t addr) {
      stepsBefore = station.steps;
      if (kind == 'r' && addr == A_LOAD_FAULT && station.bus.count('c') == 2 && station.bus.stretchFrom == (size_t)-1) {
        const uint64_t into = station.sim.elapsedMs() - station.bus.log.front().at;
        CHECK(into < cutFor(4000) - 100);
        station.sim.advance((uint32_t)(cutFor(4000) - 100 - into));
        station.bus.stretchFrom = index;
      }
    };
    const ss::ProgramResult &result = station.run();
    const std::vector<Asked> &log = station.bus.log;
    const uint64_t start = log.front().at;
    CHECK_EQ(log.back().addr, A_LOAD_FAULT);
    CHECK_EQ(log.back().status, ss::SSIO_NO_REPLY);
    CHECK_EQ(log[log.size() - 2].addr, A_ARRAY_FAULT);
    CHECK_MSG(log.back().end - start <= ss::RUN_LIMIT_MS, "the run took %llu ms", (unsigned long long)(log.back().end - start));
    CHECK_EQ(station.steps, stepsBefore + 1);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK((result.notes & ss::NOTE_VERIFY_INCOMPLETE) != 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), ss::PLAN_ENTRIES);  // the 2 it left as they were too
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK(!editPending(station.sim));  // it did restart
    station.bus.stretchFrom = (size_t)-1;
    station.bus.overrunMs = 0;
    station.bus.before = nullptr;
    station.sim.advance(5000);
    // A look while the line is dead keeps the registers unread, and says so.
    lookWhileDead(station);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), ss::PLAN_ENTRIES);
    CHECK((result.notes & ss::NOTE_VERIFY_INCOMPLETE) != 0);
    station.sim.advance(5000);
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(station.bus.count('c'), 2);  // nothing waits: no command
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
    CHECK(!result.followUp);
  }

  // A caller that leaves the run alone past its time limit (its loop held elsewhere) gets no
  // request from it after that: the run ends, and owes the controller a look.
  {
    Station station;
    station.bus.before = [&station](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.gapMs = 70000;  // after the step of the last restart command
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(station.bus.log.back().kind, 'c');
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(result.restart, ss::RESTART_NO_ANSWER);
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    station.bus.before = nullptr;
    station.gapMs = 250;
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK(!result.followUp);
  }

  // A timeout so long that no safe end fits in RUN_LIMIT_MS (no config allows one): neither a
  // run nor a look at the controller sends anything, and the look stays owed.
  {
    Station station;
    station.master.responseTimeoutMs = 9000;
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK(station.bus.log.empty());
    Station looking;
    looking.master.responseTimeoutMs = 9000;
    looking.programmer.startRecovery(false);
    looking.drive();
    CHECK_EQ(looking.programmer.result().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK((looking.programmer.result().notes & ss::NOTE_NOT_ANSWERED) != 0);
    CHECK(looking.programmer.result().followUp);
    CHECK(looking.bus.log.empty());
  }

  // The cut comes while the controller waits for its restart: the command goes out at once.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t addr) {
      if (kind == 'r' && addr == A_LOAD_STATE && station.bus.count('w') == 15 && station.bus.count('c') == 1) {
        toCut(station);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(station.bus.count('c'), 2);
    const size_t lastWrite = station.bus.nth('w', 14);
    CHECK_EQ(station.bus.log[lastWrite + 2].addr, A_LOAD_STATE);
    CHECK_EQ(station.bus.log[lastWrite + 3].kind, 'c');  // and not the two fault words first
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 15);
  }

  // The cut comes as the registers are read again after the restart: those not read are
  // unconfirmed, and the run says so. At the default timeout, and at the shortest, where the
  // cut is set by the room the writes leave the last restart command (54.3 s, not 54.5 s), with
  // the steps close enough together that the next one comes before 54.5 s.
  for (const uint16_t timeout : {(uint16_t)1000, (uint16_t)500}) {
    Station station;
    station.master.responseTimeoutMs = timeout;
    station.gapMs = 50;
    station.bus.before = [&](size_t index, char, uint16_t) {
      if (station.bus.count('c') == 2 && index == station.bus.nth('c', 1) + 6) {
        toCut(station);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_UNVERIFIED);
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK((result.notes & ss::NOTE_VERIFY_INCOMPLETE) != 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), ss::PLAN_ENTRIES - 3);
    CHECK_EQ(result.loadStateAfter, ss::LOAD_STATE_NOT_READ);
    CHECK(!result.followUp);
    CHECK_EQ(station.bus.log.size(), station.bus.nth('c', 1) + 7);
  }

  // The cut comes after a restart command that did nothing: there is no time for the second
  // command, so the run leaves it to a later look.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.resetWorks = false;
        toCut(station);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK(editPending(station.sim));
    // Past the cut the controller that answers is not asked ten times more: one look at each of
    // its fault words, and the run ends.
    CHECK_EQ(station.bus.log.size(), station.bus.nth('c', 1) + 3);
    // A look while the line is dead leaves the command owed.
    station.bus.before = nullptr;
    station.sim.resetWorks = true;
    lookWhileDead(station);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK_EQ(station.bus.count('c'), 2);
    // The later look sends the command it could not send then, and leaves nothing owed.
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK(!editPending(station.sim));
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
  }

  // The cut comes after a last restart command that got no reply. With the edit still pending
  // there is no time for the second command: it is left to a later look, the result says that the
  // command got no reply, and the look that sends it again takes that note away.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
        toCut(station);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK(result.followUp);
    CHECK(editPending(station.sim));
    CHECK_EQ(station.bus.log.size(), station.bus.nth('c', 1) + 3);
    station.bus.before = nullptr;
    lookWhileDead(station);  // a look that reads nothing settles nothing, and the note stays
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    // Nor does a look that reads the pending edit and cannot send the command, as the line is
    // busy for it: the last command that went out is still the one without a reply, and no
    // restart has shown since. The look stays owed.
    station.bus.busy = [](size_t, char kind, uint16_t) { return kind == 'c'; };
    size_t had = station.bus.log.size();
    CHECK(station.programmer.resume());
    station.drive();
    station.bus.busy = nullptr;
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_NOT_DONE);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK(result.followUp);
    CHECK(station.programmer.controllerUnknown());
    CHECK_EQ(station.bus.sent('c'), 2);
    CHECK(station.bus.log.size() - had >= 2 + 10);  // the two fault words, then the command again and again
    for (size_t i = had + 2; i < station.bus.log.size(); ++i) {
      CHECK_EQ(station.bus.log[i].kind, 'c');
      CHECK_EQ(station.bus.log[i].status, ss::SSIO_NOT_SENT);
    }
    CHECK(editPending(station.sim));
    // The look on a quiet line sends it, and the command that goes out takes the note away.
    had = station.bus.log.size();
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(station.bus.sent('c'), 3);
    CHECK_EQ(station.bus.log[had + 2].kind, 'c');
    CHECK_EQ(station.bus.log[had + 2].status, ss::SSIO_OK);
    CHECK(!editPending(station.sim));
    CHECK(!result.followUp);
  }
  // The same on a controller that never reports the pending edit: nothing shows a restart, the
  // command is not sent again past the cut, and no look is owed to a controller that reports
  // nothing a look could go by.
  {
    Station station;
    station.bus.before = [&](size_t, char kind, uint16_t) {
      station.sim.regs[A_ARRAY_FAULT] = 0;
      station.sim.regs[A_LOAD_FAULT] = 0;
      if (kind == 'c' && station.bus.count('c') == 1) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
        toCut(station);
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, ss::RESTART_UNPROVEN);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.sim.resets, 1);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
  }

  // The cut falls between the two commands of the restart before the writes: the first did not
  // do its work, or got no reply and showed nothing, and the second is not sent past the cut.
  // Nothing is written, and the result says how the first command went.
  for (int kind = 0; kind < 2; ++kind) {
    Station station;
    station.sim.resetWorks = false;
    if (kind == 1) {
      station.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
      chargeForPending(station.sim);
    }
    station.bus.before = [&station, kind](size_t, char request, uint16_t addr) {
      if (request == 'c' && kind == 0) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      } else if (request == 'r' && addr == A_LOAD_FAULT && station.bus.count('c') == 1) {
        toCut(station);  // the run finds out past the cut that a second command is due
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, kind == 0 ? ss::RESTART_UNPROVEN : ss::RESTART_NOT_DONE);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, kind == 0 ? ss::NOTE_RESTART_UNANSWERED : 0);
    CHECK_EQ(result.refusals, 0);
    CHECK(!result.wroteAny);
    CHECK(!result.followUp);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.sim.resets, 0);
    CHECK_EQ(station.bus.log.back().addr, A_LOAD_FAULT);
    CHECK_EQ(station.bus.log.size(), (size_t)ss::ITEM_COUNT + 1 + ss::QUIET_PROBES + 1);
    CHECK(!station.programmer.controllerUnknown());
  }
  // The same after the writes, where the time is up for any request at all, and the result says
  // how the first command went. First a controller that still waits: the second command is left
  // to a later look, which sends it and takes away the note of a command without a reply. Then
  // one that never reports the edit: a look would have nothing to go by, so none is owed, and
  // the run ends as it does when the cut comes before the second command is decided on.
  for (int kind = 0; kind < 2; ++kind) {
    Station station;
    bool jumped = false;
    station.bus.before = [&station, &jumped, kind](size_t, char request, uint16_t addr) {
      if (kind == 1) {
        station.sim.regs[A_ARRAY_FAULT] = 0;
        station.sim.regs[A_LOAD_FAULT] = 0;
      }
      if (request == 'c' && station.bus.count('c') == 1) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      } else if (request == 'r' && addr == A_LOAD_FAULT && station.bus.count('c') == 2 && !jumped) {
        jumped = true;
        const uint64_t into = station.sim.elapsedMs() - station.bus.log.front().at;
        CHECK(into < ss::RUN_LIMIT_MS - 50);
        station.sim.advance((uint32_t)(ss::RUN_LIMIT_MS - 50 - into));
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK(jumped);
    CHECK_EQ(result.outcome, ss::OUTCOME_RESTART_FAILED);
    CHECK_EQ(result.restart, kind == 0 ? ss::RESTART_NOT_DONE : ss::RESTART_UNPROVEN);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    // The run that owes a look leaves the registers as it wrote them, for the look to read again.
    // The other has no time left to read them again, and says so.
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), kind == 0 ? 15 : 0);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_UNREAD), kind == 0 ? 0 : ss::PLAN_ENTRIES);
    CHECK_EQ(result.notes & ss::NOTE_VERIFY_INCOMPLETE, kind == 0 ? 0 : ss::NOTE_VERIFY_INCOMPLETE);
    CHECK_EQ(station.bus.count('c'), 2);
    CHECK_EQ(station.sim.resets, 1);
    CHECK_EQ(station.bus.log.back().addr, A_LOAD_FAULT);
    CHECK_EQ(result.followUp, kind == 0);
    CHECK_EQ(station.programmer.controllerUnknown(), kind == 0);
    station.bus.before = nullptr;
    if (kind == 1) {
      CHECK(!station.programmer.resume());
      continue;
    }
    lookWhileDead(station);  // settles nothing, and leaves the note
    CHECK((result.notes & ss::NOTE_RESTART_UNANSWERED) != 0);
    CHECK(station.programmer.resume());
    station.drive();
    CHECK_EQ(result.restart, ss::RESTART_DONE);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, 0);
    CHECK_EQ(station.bus.count('c'), 3);
    CHECK_EQ(station.sim.resets, 2);
    CHECK(!result.followUp);
    CHECK(!station.programmer.controllerUnknown());
  }
  // The time is up while the controller answers the requests that follow a restart command. It
  // answers, so this is no silence, whether or not the command itself got a reply: its restart is
  // not confirmed, and the result notes the command without a reply.
  for (int kind = 0; kind < 2; ++kind) {
    Station station;
    station.sim.resetWorks = false;
    int probes = 0;
    station.bus.before = [&station, &probes, kind](size_t, char request, uint16_t addr) {
      if (request == 'c' && kind == 0) {
        station.sim.failNext(SimSunSaver::FAULT_NO_REPLY);
      } else if (request == 'r' && addr == A_ARRAY_FAULT && station.bus.count('c') == 1 && ++probes == 2) {
        const uint64_t into = station.sim.elapsedMs() - station.bus.log.front().at;
        CHECK(into < ss::RUN_LIMIT_MS - 50);
        station.sim.advance((uint32_t)(ss::RUN_LIMIT_MS - 50 - into));
      }
    };
    const ss::ProgramResult &result = station.run();
    CHECK_EQ(probes, 2);
    CHECK_EQ(result.outcome, ss::OUTCOME_NO_LINK);
    CHECK_EQ(result.restart, ss::RESTART_UNCONFIRMED);
    CHECK((result.notes & ss::NOTE_TIME_LIMIT) != 0);
    CHECK_EQ(result.notes & ss::NOTE_RESTART_UNANSWERED, kind == 0 ? ss::NOTE_RESTART_UNANSWERED : 0);
    CHECK_EQ(result.probes, 0);
    CHECK(!result.wroteAny);
    CHECK_EQ(station.bus.count('c'), 1);
    CHECK_EQ(station.bus.count('w'), 0);
    CHECK_EQ(station.bus.log.back().addr, A_ARRAY_FAULT);
    CHECK_EQ(station.bus.log.back().status, ss::SSIO_OK);
    CHECK(!station.programmer.controllerUnknown());
  }

  // Every way the line can go dead, at every request of a run, at the shortest and the longest
  // timeout, with replies that come at once and replies that come just in time. Whatever happens,
  // the run holds the client no longer than RUN_LIMIT_MS, writes nothing past the cut, and leaves
  // the client owing a look to a controller that may wait for its restart.
  const uint16_t timeouts[] = {500, 1000, 4000};
  unsigned cut = 0;
  for (size_t t = 0; t < sizeof(timeouts) / sizeof(timeouts[0]); ++t) {
    for (int slow = 0; slow < 2; ++slow) {
      for (size_t dead = 0;; ++dead) {
        Desk desk;
        desk.master.responseTimeoutMs = timeouts[t];
        if (slow == 1) {
          desk.sim.responseDelayMs = timeouts[t] - 150;
        }
        ss::Supervisor supervisor;
        desk.boot(supervisor);
        desk.bus.before = [&desk, dead](size_t index, char, uint16_t) {
          if (index == dead) {
            desk.sim.powered = false;
          }
        };
        desk.ask(supervisor, kRequestId);
        const uint64_t began = desk.clockMs;
        CHECK(desk.pass(supervisor));
        const uint64_t took = desk.clockMs - began;
        CHECK_MSG(took <= ss::RUN_LIMIT_MS, "timeout %u, %s replies, dead from request %u: the run took %llu ms",
                  (unsigned)timeouts[t], slow == 1 ? "slow" : "quick", (unsigned)dead, (unsigned long long)took);
        const uint64_t start = desk.bus.log.empty() ? 0 : desk.bus.log.front().at;
        for (size_t i = 0; i < desk.bus.log.size(); ++i) {
          if (desk.bus.log[i].kind == 'w') {
            CHECK_MSG(desk.bus.log[i].at - start < cutFor(timeouts[t]), "timeout %u: a write %llu ms into the run",
                      (unsigned)timeouts[t], (unsigned long long)(desk.bus.log[i].at - start));
          }
        }
        CHECK_MSG(restartFollowsWrites(desk.bus.log), "timeout %u, %s replies, dead from request %u: no restart command after the writes",
                  (unsigned)timeouts[t], slow == 1 ? "slow" : "quick", (unsigned)dead);
        CHECK_EQ(desk.reports.size(), 1);
        if (editPending(desk.sim)) {
          CHECK_MSG(supervisor.dutyOwed(), "timeout %u, %s replies, dead from request %u: the controller waits, and no look is owed",
                    (unsigned)timeouts[t], slow == 1 ? "slow" : "quick", (unsigned)dead);
        }
        CHECK(desk.bus.disorder == 0);
        if (!desk.reports.empty() && (desk.reports.back().result.notes & ss::NOTE_TIME_LIMIT) != 0) {
          ++cut;
        }
        if (dead >= desk.bus.log.size()) {
          break;  // the line stayed up for the whole run
        }
      }
    }
  }
  CHECK(cut > 100);  // the cut was reached in many of those runs, not only in a few

  // And with replies that do not answer the request, from each request of a run on: ArduinoModbus
  // then sleeps a timeout before it gives up, so each request takes as long as one may take there
  // (ss::modbusRequestLimitMs()), twice the timeout and more. With replies before that that come
  // at once or just in time. The run still ends within RUN_LIMIT_MS, no request ends past it,
  // nothing is written past the cut, and a run that wrote still sends its last restart command.
  // Then once more with requests that take a timeout longer still, more than the bus says one may
  // (a line that sends a byte at a time): the run may overrun by that much, once, and where it
  // has no time left for its last restart command it leaves it owed, and does not report the
  // charger programmed.
  unsigned stretchedCut = 0;
  for (size_t t = 0; t < sizeof(timeouts) / sizeof(timeouts[0]); ++t) {
    for (int mode = 0; mode < 4; ++mode) {
      const bool slow = (mode & 1) != 0;
      const uint32_t overrun = mode >= 2 ? timeouts[t] : 0;
      const char *how = mode == 0 ? "quick" : mode == 1 ? "slow" : mode == 2 ? "quick, overrunning" : "slow, overrunning";
      for (size_t from = 0;; ++from) {
        Desk desk;
        desk.master.responseTimeoutMs = timeouts[t];
        if (slow) {
          desk.sim.responseDelayMs = timeouts[t] - 150;
        }
        desk.bus.stretchFrom = from;
        desk.bus.overrunMs = overrun;
        ss::Supervisor supervisor;
        desk.boot(supervisor);
        desk.ask(supervisor, kRequestId);
        const uint64_t began = desk.clockMs;
        CHECK(desk.pass(supervisor));
        const uint64_t took = desk.clockMs - began;
        CHECK_MSG(took <= ss::RUN_LIMIT_MS + overrun, "timeout %u, %s replies, stretched from request %u: the run took %llu ms",
                  (unsigned)timeouts[t], how, (unsigned)from, (unsigned long long)took);
        const uint64_t start = desk.bus.log.empty() ? 0 : desk.bus.log.front().at;
        for (size_t i = 0; i < desk.bus.log.size(); ++i) {
          CHECK_MSG(desk.bus.log[i].end - start <= ss::RUN_LIMIT_MS + overrun, "timeout %u, %s replies, stretched from request %u: request %u ended %llu ms into the run",
                    (unsigned)timeouts[t], how, (unsigned)from, (unsigned)i, (unsigned long long)(desk.bus.log[i].end - start));
          if (desk.bus.log[i].kind == 'w') {
            CHECK_MSG(desk.bus.log[i].at - start < cutFor(timeouts[t]), "timeout %u: a write %llu ms into the run",
                      (unsigned)timeouts[t], (unsigned long long)(desk.bus.log[i].at - start));
          }
        }
        CHECK_EQ(desk.reports.size(), 1);
        if (!restartFollowsWrites(desk.bus.log)) {
          CHECK_MSG(overrun > 0, "timeout %u, %s replies, stretched from request %u: no restart command after the writes",
                    (unsigned)timeouts[t], how, (unsigned)from);
          if (!desk.reports.empty()) {
            const ss::ProgramResult &result = desk.reports.back().result;
            CHECK(result.followUp);
            CHECK(result.outcome == ss::OUTCOME_STOPPED || result.outcome == ss::OUTCOME_RESTART_FAILED);
          }
          CHECK(supervisor.dutyOwed());
        }
        if (editPending(desk.sim)) {
          CHECK_MSG(supervisor.dutyOwed(), "timeout %u, %s replies, stretched from request %u: the controller waits, and no look is owed",
                    (unsigned)timeouts[t], how, (unsigned)from);
        }
        CHECK(desk.bus.disorder == 0);
        if (!desk.reports.empty() && (desk.reports.back().result.notes & ss::NOTE_TIME_LIMIT) != 0) {
          ++stretchedCut;
        }
        if (from >= desk.bus.log.size()) {
          break;  // the line answered the whole run
        }
      }
    }
  }
  CHECK(stretchedCut > 100);  // here too the cut was reached in many runs
}

// ============================================================================
// Text
// ============================================================================
static void testText() {
  // Every name and sentence is plain ASCII, and no two values share one.
  for (uint8_t outcome = 0; outcome <= ss::OUTCOME_LAST; ++outcome) {
    CHECK(plainAscii(ss::outcomeName(outcome)));
    CHECK(plainAscii(ss::outcomeText(outcome)));
    for (uint8_t other = 0; other < outcome; ++other) {
      CHECK(strcmp(ss::outcomeName(outcome), ss::outcomeName(other)) != 0);
      CHECK(strcmp(ss::outcomeText(outcome), ss::outcomeText(other)) != 0);
    }
    CHECK_EQ(ss::outcomeIsGood(outcome), outcome == ss::OUTCOME_PROGRAMMED || outcome == ss::OUTCOME_UNCHANGED);
  }
  CHECK_TEXT(std::string(ss::outcomeName(ss::OUTCOME_LAST + 1)), std::string("none"));
  CHECK_TEXT(std::string(ss::outcomeText(ss::OUTCOME_LAST + 1)), std::string(ss::outcomeText(ss::OUTCOME_NONE)));
  CHECK(!ss::outcomeIsGood(ss::OUTCOME_LAST + 1));
  CHECK_TEXT(std::string(ss::outcomeName(ss::OUTCOME_PROGRAMMED)), std::string("programmed"));
  CHECK_TEXT(std::string(ss::outcomeName(ss::OUTCOME_RESTART_FAILED)), std::string("restart failed"));

  for (uint8_t status = 0; status <= ss::ENTRY_STATUS_LAST; ++status) {
    CHECK(plainAscii(ss::entryStatusName(status)));
    CHECK(strcmp(ss::entryStatusName(status), "?") != 0);
    for (uint8_t other = 0; other < status; ++other) {
      CHECK(strcmp(ss::entryStatusName(status), ss::entryStatusName(other)) != 0);
    }
  }
  CHECK_TEXT(std::string(ss::entryStatusName(ss::ENTRY_STATUS_LAST + 1)), std::string("?"));

  for (uint8_t restart = 0; restart <= ss::RESTART_STATUS_LAST; ++restart) {
    CHECK(plainAscii(ss::restartText(restart)));
    CHECK(strcmp(ss::restartText(restart), "?") != 0);
    for (uint8_t other = 0; other < restart; ++other) {
      CHECK(strcmp(ss::restartText(restart), ss::restartText(other)) != 0);
    }
  }
  CHECK_TEXT(std::string(ss::restartText(ss::RESTART_STATUS_LAST + 1)), std::string("?"));

  for (uint8_t bit = 0; bit < 32; ++bit) {
    const char *text = ss::refusalText(1ul << bit);
    CHECK(plainAscii(text));
    CHECK_EQ(has(text, "no text for"), bit >= ss::REFUSAL_BITS);
    for (uint8_t other = 0; other < bit && bit < ss::REFUSAL_BITS; ++other) {
      CHECK(strcmp(text, ss::refusalText(1ul << other)) != 0);
    }
  }
  CHECK(has(ss::refusalText(0), "no text for"));
  for (uint8_t bit = 0; bit < 16; ++bit) {
    const char *text = ss::noteText((uint16_t)(1u << bit));
    CHECK(plainAscii(text));
    CHECK_EQ(has(text, "no text for"), bit >= ss::NOTE_BITS);
    for (uint8_t other = 0; other < bit && bit < ss::NOTE_BITS; ++other) {
      CHECK(strcmp(text, ss::noteText((uint16_t)(1u << other))) != 0);
    }
  }
  CHECK(has(ss::noteText(0), "no text for"));
  // A run cut short by its time limit promises its restart command only where the time allowed it
  // and the line was quiet for it, and names the line as a cause as well as a slow charger.
  CHECK(has(ss::noteText(ss::NOTE_TIME_LIMIT), "when there is time and the line is quiet for it"));
  CHECK(has(ss::noteText(ss::NOTE_TIME_LIMIT), "otherwise the look that follows sends it"));
  CHECK(has(ss::noteText(ss::NOTE_TIME_LIMIT), "or the RS-485 line did not go quiet"));
  CHECK(has(ss::noteText(ss::NOTE_NO_LINK), "could not start its RS-485 link"));
  // A look that could not read the charger, and a run that could not begin, do not say that the
  // charger did not answer: the line may not have gone quiet for the client's requests.
  CHECK(has(ss::noteText(ss::NOTE_NOT_ANSWERED), "could not read the charger"));
  CHECK(!has(ss::noteText(ss::NOTE_NOT_ANSWERED), "did not answer"));
  CHECK(has(ss::outcomeText(ss::OUTCOME_NO_LINK), "could not reach the charger"));
  CHECK(!has(ss::outcomeText(ss::OUTCOME_NO_LINK), "did not answer"));
  // A first read that gets no reply ends a run before any refusal (OUTCOME_NO_LINK), so the
  // refusal for a register without a value speaks of a read that the charger refused.
  CHECK(has(ss::refusalText(ss::REFUSE_NOT_READ), "refused to read out a register"));
  CHECK(!has(ss::refusalText(ss::REFUSE_NOT_READ), "did not answer"));
  // A restart that did not show says nothing about the command's own reply, which may be missing:
  // the charger answered the requests after the command, and the note says when the command got
  // no reply.
  CHECK(has(ss::restartText(ss::RESTART_UNPROVEN), "answered every request after the restart command"));
  CHECK(has(ss::restartText(ss::RESTART_NOT_DONE), "was sent the restart command"));
  CHECK(!has(ss::restartText(ss::RESTART_NOT_DONE), "took"));
  CHECK(has(ss::noteText(ss::NOTE_RESTART_UNANSWERED), "may not have reached the charger"));
  // The bits are where a server of another version expects them.
  CHECK_EQ(ss::REFUSE_PROFILE, 1u);
  CHECK_EQ(ss::REFUSE_NO_RESTART, 0x80u);
  CHECK_EQ(ss::REFUSE_NOT_BUILT, 0x100u);
  CHECK_EQ(ss::REFUSE_JOURNAL, 0x1000u);
  CHECK_EQ(ss::NOTE_AT_FIRST_RESTART, 0x80u);
  CHECK_EQ(ss::NOTE_NO_LINK, 0x400u);
  CHECK_EQ(ss::NOTE_RESTART_UNANSWERED, 0x800u);
  CHECK_EQ(ss::OUTCOME_INTERRUPTED, 8);
  CHECK_EQ(ss::ENTRY_LOST, 7);
  CHECK_EQ(ss::RESTART_UNCONFIRMED, 5);

  // One line per register.
  {
    Station station;
    const ss::ProgramResult &result = station.run();
    const char *want[ss::PLAN_ENTRIES] = {
        "EV_eq: 0 (off), already set",
        "EV_eq2: 14.90 V -> 0 (off), written",
        "EV_hvd: 15.20 V -> 14.45 V, written",
        "EV_hvr: 14.00 V -> 13.60 V, written",
        "Evb_ref_lim: 15.00 V -> 14.45 V, written",
        "EV_float: 13.70 V -> 13.50 V, written",
        "Et_float: 9000 s (150 min) -> 900 s (15 min), written",
        "Et_floatlb: 10800 s (180 min) -> 900 s (15 min), written",
        "EV_reg2: 14.40 V -> 14.20 V, written",
        "EV_float2: 13.70 V -> 13.50 V, written",
        "Et_float2: 9000 s (150 min) -> 900 s (15 min), written",
        "Et_floatlb2: 10800 s (180 min) -> 900 s (15 min), written",
        "EV_tempcomp: -0.0305 V/C -> 0 (off), written",
        "EV_reg: 14.00 V -> 14.20 V, written",
        "ER_icomp: 0 (off), already set",
        "EV_lvr: 12.60 V -> 13.25 V, written",
        "EV_lvd: 11.50 V -> 13.10 V, written"};
    for (uint8_t i = 0; i < ss::PLAN_ENTRIES; ++i) {
      CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeEntry(result.entries[i], result.scale, t); }), std::string(want[i]));
    }
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeRun(result, t); }),
             std::string("programmed: 15 of 17 registers written, 2 already set"));
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeLoad(result, t); }),
             std::string("LOAD output: LOAD_ON before the run, LOAD_ON while the charger waited for its restart, "
                         "LOAD_ON at the end."));
    // A register the run did not reach, and one that holds a word no state has.
    ss::PlanEntry entry = result.entries[16];
    entry.status = ss::ENTRY_PENDING;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeEntry(entry, ss::SCALE_100, t); }),
             std::string("EV_lvd: 11.50 V -> 13.10 V, not reached"));
    entry.status = ss::ENTRY_NOT_TAKEN;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeEntry(entry, ss::SCALE_100, t); }),
             std::string("EV_lvd: 11.50 V -> 13.10 V, not taken"));
    // The same words read with the other scale.
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeEntry(entry, ss::SCALE_96667, t); }),
             std::string("EV_lvd: 11.12 V -> 12.66 V, not taken"));
  }
  {
    ss::ProgramResult result;
    ss::clearResult(&result);
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeLoad(result, t); }), std::string(""));
    result.loadStateAfter = 3;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeLoad(result, t); }), std::string("LOAD output: LVD at the end."));
    result.loadStateBefore = ss::LOAD_STATE_OTHER;
    result.loadStateAfter = ss::LOAD_STATE_NOT_READ;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeLoad(result, t); }),
             std::string("LOAD output: state 254 before the run."));
    result.loadStateBefore = 5;
    result.loadStateEdit = 2;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeLoad(result, t); }),
             std::string("LOAD output: DISCONNECT before the run, LVD_WARNING while the charger waited for its restart."));
    result.outcome = ss::OUTCOME_REFUSED;
    CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeRun(result, t); }), std::string("refused"));
    // A refusal without the figures behind it is its sentence and nothing else.
    for (uint8_t bit = 0; bit < ss::REFUSAL_BITS; ++bit) {
      CHECK_TEXT(textFrom([&](ss::Text *t) { ss::describeRefusal(1ul << bit, result, t); }),
               std::string(ss::refusalText(1ul << bit)));
    }
    // The figures of one refusal are not added to another.
    result.seen = ss::SEEN_BATTERY | ss::SEEN_LOAD_CURRENT | ss::SEEN_FAULTS;
    for (uint8_t bit = 0; bit < ss::REFUSAL_BITS; ++bit) {
      const std::string text = textFrom([&](ss::Text *t) { ss::describeRefusal(1ul << bit, result, t); });
      const uint32_t refusal = 1ul << bit;
      const bool figures = refusal == ss::REFUSE_BATTERY_LOW || refusal == ss::REFUSE_LOAD_CURRENT || refusal == ss::REFUSE_FAULT;
      CHECK_EQ(text != std::string(ss::refusalText(refusal)), figures);
    }
    // A load current below zero is shown as such.
    result.loadCurrentRaw = 65528;
    CHECK_HAS(textFrom([&](ss::Text *t) { ss::describeRefusal(ss::REFUSE_LOAD_CURRENT, result, t); }), "(-0.02 A)");
  }
}

// ============================================================================
// Small things
// ============================================================================
static void testSmallThings() {
  // A port whose link did not start: every request ends at once without a reply, and a run on it
  // writes nothing. A port that talks says that its link started.
  {
    ss::NoLinkPort none(7, MB_FC_READ_INPUT, 12345u);
    uint16_t raw = 0xFFFF;
    CHECK_EQ(none.readRegister(ss::item(ss::I_ARRAY_FAULT).addr, &raw), ss::SSIO_NO_REPLY);
    CHECK_EQ(raw, 0);
    CHECK_EQ(none.writeRegister(ss::item(ss::I_EV_LVD).addr, 1), ss::SSIO_NO_REPLY);
    CHECK_EQ(none.writeCoil(ss::COIL_RESTART), ss::SSIO_NO_REPLY);
    none.rest(500, true);
    CHECK_EQ(none.millisNow(), 12345u);
    CHECK_EQ(none.controller(), 7);
    CHECK_EQ(none.readFunction(), MB_FC_READ_INPUT);
    CHECK(!none.linkStarted());
    ss::Programmer programmer;
    programmer.start(ss::lifepo4Profile(), true);
    for (int step = 0; step < 100 && !programmer.step(none, 4); ++step) {
    }
    CHECK(programmer.ended());
    CHECK_EQ(programmer.result().outcome, ss::OUTCOME_NO_LINK);
    CHECK(!programmer.result().wroteAny);
    Desk desk;
    CHECK(desk.linkStarted());
  }
  // A programmer nothing was started on.
  {
    Station station;
    CHECK(!station.programmer.active());
    CHECK(!station.programmer.ended());
    CHECK_EQ(station.programmer.awaiting(), ss::COMMIT_NONE);
    CHECK(station.programmer.step(station.bus, 4));
    CHECK(!station.programmer.missed());
    CHECK_EQ(station.programmer.pauseMs(), 0);
    station.programmer.go();
    station.programmer.refuse(ss::REFUSE_JOURNAL);
    CHECK(station.programmer.step(station.bus, 4));
    CHECK(station.bus.log.empty());
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_NONE);
    CHECK_EQ(station.programmer.result().refusals, 0);
    CHECK_EQ(station.programmer.result().loadStateBefore, ss::LOAD_STATE_NOT_READ);
  }
  // go() and refuse() do nothing to a run that does not wait for them, and nothing after its end.
  {
    Station station;
    station.programmer.start(ss::lifepo4Profile(), true);
    station.programmer.go();
    station.programmer.refuse(ss::REFUSE_JOURNAL);
    CHECK(station.programmer.active());
    CHECK(station.bus.log.empty());
    CHECK(!station.programmer.step(station.bus, 0));  // no budget: no request, and not ended
    CHECK(station.bus.log.empty());
    station.drive();
    const size_t had = station.bus.log.size();
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.programmer.result().refusals, 0);
    station.programmer.go();
    station.programmer.refuse(ss::REFUSE_JOURNAL);
    CHECK(station.programmer.step(station.bus, 4));
    CHECK_EQ(station.bus.log.size(), had);
    CHECK_EQ(station.programmer.result().outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(station.programmer.result().refusals, 0);
    // The registers as the run found them stay available.
    CHECK_EQ(station.programmer.before().raw[ss::I_EV_LVD], 3768);  // 11.50 V
    CHECK(ss::have(station.programmer.before(), ss::I_DIP_SWITCH));
  }
  // A run started while another one is under way begins anew.
  {
    Station station;
    station.programmer.start(ss::lifepo4Profile(), true);
    CHECK(!station.programmer.step(station.bus, 10));
    ss::Profile wanted = ss::lifepo4Profile();
    wanted.lvdCv = 1250;
    const ss::ProgramResult &result = station.run(wanted);
    CHECK_EQ(result.outcome, ss::OUTCOME_PROGRAMMED);
    CHECK_EQ(result.profile.lvdCv, 1250);
    CHECK_EQ(station.bus.log.size(), 10 + quietRun().size());
    CHECK(holdsProfile(station.sim, wanted));
  }

  {
    ss::ProgramResult result;
    memset(&result, 0x5A, sizeof(result));
    ss::clearResult(&result);
    CHECK_EQ(result.outcome, ss::OUTCOME_NONE);
    CHECK_EQ(result.planned, 0);
    CHECK_EQ(result.loadStateBefore, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(result.loadStateEdit, ss::LOAD_STATE_NOT_READ);
    CHECK_EQ(result.loadStateAfter, ss::LOAD_STATE_NOT_READ);
    CHECK(!result.wroteAny);
    CHECK_EQ(result.entries[ss::PLAN_ENTRIES - 1].target, 0);

    const ss::Profile profile = ss::lifepo4Profile();
    memset(&result, 0x5A, sizeof(result));
    ss::refusedResult(profile, ss::PROFILE_LVD, ss::REFUSE_PROFILE | ss::REFUSE_NOT_BUILT, &result);
    CHECK_EQ(result.outcome, ss::OUTCOME_REFUSED);
    CHECK_EQ(result.profileErrors, ss::PROFILE_LVD);
    CHECK_EQ(result.refusals, ss::REFUSE_PROFILE | ss::REFUSE_NOT_BUILT);
    CHECK_EQ(result.profile.hvdCv, 1445);
    CHECK_EQ(result.planned, 0);
    CHECK_EQ(result.notes, 0);
    CHECK_EQ(result.restart, ss::RESTART_NOT_NEEDED);

    memset(&result, 0x5A, sizeof(result));
    ss::interruptedResult(&result);
    CHECK_EQ(result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK_EQ(result.notes, ss::NOTE_NOTHING_WRITTEN);
    CHECK_EQ(result.refusals, 0);
    CHECK_EQ(result.planned, 0);

    // Counting stops at the entries a result can hold, whatever it says it holds.
    ss::clearResult(&result);
    result.planned = 200;
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), ss::PLAN_ENTRIES);
    result.planned = 3;
    result.entries[1].status = ss::ENTRY_WRITTEN;
    result.entries[5].status = ss::ENTRY_WRITTEN;
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_WRITTEN), 1);
    CHECK_EQ(ss::countEntries(result, ss::ENTRY_PENDING), 2);

    result.batteryRaw = 4483;
    result.liveScale = ss::SCALE_100;
    CHECK(near(ss::batteryVolts(result), 13.681, 0.001));
    result.liveScale = ss::SCALE_96667;
    CHECK(near(ss::batteryVolts(result), 13.225, 0.001));
    result.liveScale = ss::SCALE_UNKNOWN;
    CHECK(near(ss::batteryVolts(result), 13.225, 0.001));
  }
  CHECK(near(ss::ampsFromRaw(58), 0.140, 0.001));
  CHECK(near(ss::ampsFromRaw(65528), -0.019, 0.001));
  CHECK(near(ss::ampsFromRaw(0x7FFF), 79.158, 0.001));
  CHECK_EQ(ss::loadStateOf(0), 0);
  CHECK_EQ(ss::loadStateOf(5), 5);
  CHECK_EQ(ss::loadStateOf(0xFD), 0xFD);
  CHECK_EQ(ss::loadStateOf(0xFE), ss::LOAD_STATE_OTHER);
  CHECK_EQ(ss::loadStateOf(0xFF), ss::LOAD_STATE_OTHER);
  CHECK_EQ(ss::loadStateOf(0x0100), ss::LOAD_STATE_OTHER);
  CHECK_EQ(ss::loadStateOf(0xFFFF), ss::LOAD_STATE_OTHER);
  CHECK_EQ(ss::COIL_RESTART, 0x00FF);
}

// A look for no request (after a start that could not tell from its flash what was owed) and the
// result of a request each have a place in the journal, as at the server: neither takes the
// other's. When both wait, the one that came about first goes first. And each result goes out
// with a later time than the last of the same request did, or than the last look for a look,
// whatever the client's clock did in between: the server orders them by that time.
static void testResultsApart() {
  const ss::Profile profile = ss::lifepo4Profile();
  {
    // The request is refused while the look is owed, and the Notecard takes neither: the look
    // that follows does not take the refusal's place, nor the refusal the look's.
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.notecardDown = true;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.ask(supervisor, kRequestId, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    CHECK_EQ(supervisor.reportRequestId(), kRequestId);
    desk.advance(1000);
    CHECK(desk.pass(supervisor));  // the look
    CHECK(!supervisor.dutyOwed());
    CHECK_EQ(supervisor.reportRequestId(), kRequestId);  // the refusal came first, and goes first
    CHECK(desk.flash.reportDue && desk.flash.reportId == kRequestId);
    CHECK(desk.flash.lookDue);
    CHECK_EQ(desk.flash.look.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(!supervisor.resultOnlyInRam());
    desk.notecardDown = false;
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports[0].requestId, kRequestId);
    CHECK_EQ(desk.reports[0].result.refusals, ss::REFUSE_NOT_LIFEPO4);
    CHECK_EQ(desk.reports[1].requestId, 0u);
    CHECK_EQ(desk.reports[1].result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(!desk.flash.reportDue && !desk.flash.lookDue);
    CHECK_EQ(desk.flash.sentId, kRequestId);
    CHECK_EQ(desk.flash.sentEpoch, desk.reports[0].sent);
    CHECK_EQ(desk.flash.lookSentEpoch, desk.reports[1].sent);
  }
  {
    // The look first, then the refusal: the look stays the one that goes first, and the client
    // that restarts with both waiting sends both.
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.notecardDown = true;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(supervisor.reportRequestId(), 0u);
    desk.advance(1000);
    CHECK(desk.ask(supervisor, kRequestId, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    CHECK_EQ(supervisor.reportRequestId(), 0u);
    CHECK_EQ(supervisor.report().outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(supervisor.resultOnlyInRam() == false);
    CHECK(desk.flash.reportDue && desk.flash.lookDue);
    ss::Supervisor restarted;
    desk.advance(5000);
    desk.boot(restarted);
    CHECK(restarted.reportDue());
    CHECK(!restarted.dutyOwed());
    desk.notecardDown = false;
    desk.collect(restarted);
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports[0].requestId, kRequestId);  // both came about at that start: the request's first
    CHECK_EQ(desk.reports[1].requestId, 0u);
    CHECK_EQ(desk.reports[1].result.outcome, ss::OUTCOME_INTERRUPTED);
  }
  {
    // A newer look takes the place of one that has not gone out, and leaves the request's result
    // alone. A look alone in RAM holds back no config acknowledgement: a restart owes it again.
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.sim.powered = false;
    desk.notecardDown = true;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.ask(supervisor, kRequestId, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    CHECK(desk.pass(supervisor));  // a look that cannot reach the controller
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(supervisor.reportRequestId(), kRequestId);
    desk.sim.powered = true;
    desk.failFrom = desk.saves.size();
    desk.advance(ss::DUTY_RETRY_MS);
    CHECK(desk.pass(supervisor));  // and one that does, which flash does not take
    CHECK(!supervisor.dutyOwed());
    CHECK(supervisor.journalUnsaved());
    CHECK(supervisor.resultOnlyInRam());  // the refusal counts: flash did not take the journal as it is now
    CHECK(sameJournal(desk.flash, 0, ss::JOURNAL_WRITING));
    CHECK(desk.flash.lookDue && desk.flash.look.followUp);
    desk.notecardDown = false;
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports[0].requestId, kRequestId);
    CHECK_EQ(desk.reports[1].requestId, 0u);
    CHECK(!desk.reports[1].result.followUp);  // the newer look
    CHECK(!supervisor.resultOnlyInRam());
    // With only a look in RAM.
    Desk other;
    other.flash = ss::cautiousJournal();
    other.notecardDown = true;
    other.failFrom = 0;
    ss::Supervisor alone;
    other.boot(alone);
    CHECK(other.pass(alone));
    CHECK(alone.reportDue() && alone.journalUnsaved());
    CHECK_EQ(alone.reportRequestId(), 0u);
    CHECK(!alone.resultOnlyInRam());
  }

  // The times. A run is cut short and its recovery cannot reach the controller: that result goes
  // out. The client's clock is then set an hour back, and the recovery that settles the run goes
  // out with a later time all the same, in the same start and after a restart.
  for (int restart = 0; restart < 2; ++restart) {
    Desk desk;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_WRITING);
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.powered = false;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(desk.reports[0].result.followUp);
    const uint32_t first = desk.reports[0].sent;
    CHECK_EQ(first, desk.reports[0].epoch);  // nothing of this request went out before it
    CHECK_EQ(desk.flash.sentId, kRequestId);
    CHECK_EQ(desk.flash.sentEpoch, first);
    desk.epochBase -= 3600.0;
    desk.sim.powered = true;
    ss::Supervisor restarted;
    ss::Supervisor &now = restart == 1 ? restarted : supervisor;
    if (restart == 1) {
      desk.advance(20000);
      desk.boot(restarted);
    } else {
      desk.advance(ss::DUTY_RETRY_MS);
    }
    CHECK(desk.pass(now));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK(!desk.reports[1].result.followUp);
    CHECK_EQ(desk.reports[1].requestId, kRequestId);
    CHECK(desk.reports[1].epoch != 0 && desk.reports[1].epoch < first);  // by the client's clock
    CHECK_EQ(desk.reports[1].sent, first + 1);
    CHECK(ss::programResultReplaces(true, kRequestId, 0, first, 0, kRequestId, desk.reports[1].sent, 0));
    CHECK(!ss::programResultReplaces(true, kRequestId, 0, first, 0, kRequestId, desk.reports[1].epoch, 0));
    CHECK(ss::programResultReplaces(true, kRequestId, first, first, first, kRequestId, 0.0, desk.reports[1].sent));
    CHECK_EQ(desk.flash.sentEpoch, first + 1);
    // The result of a newer request goes out with its own time.
    CHECK(desk.ask(now, kRequestId + 1, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    CHECK_EQ(desk.reports.size(), 3);
    CHECK_EQ(desk.reports[2].sent, desk.reports[2].epoch);
    CHECK(desk.reports[2].sent < first);
    CHECK_EQ(desk.flash.sentId, kRequestId + 1);
  }
  // A look, the same way.
  {
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.sim.powered = false;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports[0].requestId, 0u);
    CHECK(desk.reports[0].result.followUp);
    const uint32_t first = desk.reports[0].sent;
    CHECK_EQ(desk.flash.lookSentEpoch, first);
    CHECK_EQ(desk.flash.sentEpoch, 0u);
    desk.epochBase -= 610.0;  // back by the wait that follows, and by more than the look takes
    desk.sim.powered = true;
    desk.advance(ss::DUTY_RETRY_MS);
    CHECK(desk.pass(supervisor));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports[1].requestId, 0u);
    CHECK(!desk.reports[1].result.followUp);
    CHECK(desk.reports[1].epoch <= first);
    CHECK_EQ(desk.reports[1].sent, first + 1);
    // A later time is left as it is.
    CHECK_EQ(supervisor.sendEpoch(first + 100), first + 100);
  }
  {
    // Nothing went out before: a time is left as it is, 0 included; the last time there can be
    // is not wrapped round to 0.
    ss::Supervisor supervisor;
    CHECK_EQ(supervisor.sendEpoch(0), 0u);
    CHECK_EQ(supervisor.sendEpoch(12345), 12345u);
    Desk desk;
    desk.flash = ss::emptyJournal();
    desk.flash.answeredId = kRequestId;
    desk.flash.sentId = kRequestId + 1;
    desk.flash.sentEpoch = 0xFFFFFFFFu;
    desk.notecardDown = true;
    ss::Supervisor last;
    desk.boot(last);
    CHECK(desk.ask(last, kRequestId + 1, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    CHECK_EQ(last.sendEpoch(5), 5u);
    desk.flash.sentEpoch = 0xFFFFFFFEu;
    ss::Supervisor nearLast;
    desk.boot(nearLast);
    CHECK_EQ(nearLast.sendEpoch(5), 0xFFFFFFFFu);
  }
  {
    // Each result keeps its own moment. A refusal comes about while the clock is not set, and a
    // look ten seconds after it; the clock is set before either goes out. The refusal goes first,
    // and each goes out with the time worked out from its own moment.
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.clockSet = false;
    desk.notecardDown = true;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.advance(5000);
    CHECK(desk.ask(supervisor, kRequestId, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    const uint32_t refusedAt = desk.millisNow();
    desk.advance(10000);
    CHECK(desk.pass(supervisor));  // the look
    CHECK_EQ(supervisor.reportRequestId(), kRequestId);
    CHECK_EQ(supervisor.reportMillis(), refusedAt);
    CHECK_EQ(supervisor.reportEpoch(), 0u);
    desk.clockSet = true;
    desk.notecardDown = false;
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports[0].requestId, kRequestId);
    CHECK_EQ(desk.reports[0].atMs, refusedAt);
    CHECK_EQ(desk.reports[1].requestId, 0u);
    CHECK(desk.reports[1].atMs >= refusedAt + 10000);
    CHECK_EQ(desk.reports[1].epoch, 0u);
    CHECK(desk.reports[1].sent >= desk.reports[0].sent + 10);
    CHECK(desk.reports[1].sent <= desk.reports[0].sent + 11 + (desk.reports[1].atMs - refusedAt - 10000) / 1000);
  }
  {
    // A look that comes about while the clock is set goes out with that time, though the clock
    // was set back before it went.
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.notecardDown = true;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(desk.pass(supervisor));
    const uint32_t lookEpoch = supervisor.reportEpoch();
    CHECK(lookEpoch >= (uint32_t)kClientNow);
    CHECK_EQ(lookEpoch, supervisor.journal().lookEpoch);
    CHECK_EQ(supervisor.journal().reportEpoch, 0u);
    desk.epochBase -= 3600.0;
    desk.notecardDown = false;
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports[0].epoch, lookEpoch);
    CHECK_EQ(desk.reports[0].sent, lookEpoch);
  }
  {
    // begin() gives the look in flash the moment of that start, as it gives the request's result:
    // both came about then, and the request's goes first. The supervisor here lived before, and
    // its last look came about at a millis() below that of this start.
    Desk desk;
    desk.flash = ss::cautiousJournal();
    desk.notecardDown = true;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.advance(600000);
    CHECK(desk.pass(supervisor));  // the look
    desk.advance(1000);
    CHECK(desk.ask(supervisor, kRequestId, profile, 0, ss::REFUSE_NOT_LIFEPO4));
    CHECK_EQ(supervisor.reportRequestId(), 0u);  // the look came first
    CHECK(desk.flash.lookDue && desk.flash.reportDue);
    desk.advance(1000);
    desk.millisAtBoot = 2000000;
    desk.boot(supervisor);
    CHECK(supervisor.reportDue());
    CHECK_EQ(supervisor.reportRequestId(), kRequestId);
    CHECK_EQ(supervisor.reportMillis(), 2000000u);
    desk.notecardDown = false;
    desk.collect(supervisor);
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports[0].requestId, kRequestId);
    CHECK_EQ(desk.reports[1].requestId, 0u);
    CHECK_EQ(desk.reports[1].atMs, 2000000u);
  }
}

// Sixteenth review: a journal that a start could not read is kept aside, and taken into the one
// written since once it reads (mergeKeptJournal()).
static void testKeptJournal() {
  const ss::Profile profile = ss::lifepo4Profile();
  ss::ProgramResult refused;
  ss::refusedResult(profile, 0, ss::REFUSE_NOT_LIFEPO4, &refused);
  ss::ProgramResult looked;
  ss::interruptedResult(&looked);
  // A run on controller 7 that was cut short as it wrote.
  ss::Journal cut = ss::emptyJournal();
  cut.requestId = kRequestId;
  cut.answeredId = kRequestId;
  cut.phase = ss::JOURNAL_WRITING;
  cut.controller = 7;
  cut.readFunction = 4;
  {
    // Its duty comes into a journal that owes none, or owes the cautious look: that went to the
    // controller the config names. One that a journal owes a known controller stays.
    // Which kept journal the journal took in stays as the journal has it: the client sets it.
    {
      ss::Journal own = ss::emptyJournal();
      own.keptTaken = 0x12345678u;
      ss::Journal other = cut;
      other.keptTaken = 0x9ABCDEF0u;
      CHECK_EQ(ss::mergeKeptJournal(own, other).keptTaken, 0x12345678u);
      CHECK_EQ(ss::mergeKeptJournal(ss::emptyJournal(), other).keptTaken, 0u);
    }
    // The record of the requests answered is whole only from the later of the two times; one
    // whose time is not known stays so.
    {
      const uint32_t unknown = ss::HISTORY_FROM_UNKNOWN;
      const uint32_t t1 = (uint32_t)kClientNow - 7200u, t2 = (uint32_t)kClientNow - 60u;
      const uint32_t cases[][3] = {{0, 0, 0},           {0, t1, t1},          {t1, 0, t1},
                                   {t1, t2, t2},        {t2, t1, t2},         {0, unknown, unknown},
                                   {unknown, 0, unknown}, {unknown, t2, unknown}, {t2, unknown, unknown}};
      for (const auto &c : cases) {
        ss::Journal own = ss::emptyJournal();
        own.historyFrom = c[0];
        ss::Journal other = cut;
        other.historyFrom = c[1];
        CHECK_MSG(ss::mergeKeptJournal(own, other).historyFrom == c[2], "%u and kept %u", c[0], c[1]);
        other.phase = ss::JOURNAL_IDLE;
        CHECK_EQ(ss::mergeKeptJournal(own, other).historyFrom, c[2]);
      }
    }
    const ss::Journal idle = ss::mergeKeptJournal(ss::emptyJournal(), cut);
    CHECK_EQ(idle.phase, ss::JOURNAL_WRITING);
    CHECK_EQ(idle.controller, 7);
    CHECK_EQ(idle.readFunction, 4);
    CHECK_EQ(idle.requestId, kRequestId);
    CHECK_EQ(idle.answeredId, kRequestId);
    const ss::Journal cautious = ss::mergeKeptJournal(ss::cautiousJournal(), cut);
    CHECK_EQ(cautious.phase, ss::JOURNAL_WRITING);
    CHECK_EQ(cautious.controller, 7);
    CHECK_EQ(cautious.requestId, kRequestId);
    ss::Journal owed = ss::emptyJournal();
    owed.requestId = kRequestId + 50;
    owed.answeredId = kRequestId + 50;
    owed.phase = ss::JOURNAL_RESTARTING;
    owed.controller = 3;
    owed.readFunction = 3;
    const ss::Journal kept = ss::mergeKeptJournal(owed, cut);
    CHECK_EQ(kept.phase, ss::JOURNAL_RESTARTING);
    CHECK_EQ(kept.controller, 3);
    CHECK_EQ(kept.readFunction, 3);
    CHECK_EQ(kept.requestId, kRequestId + 50);
    CHECK_EQ(kept.answeredId, kRequestId + 50);
    // A kept journal that owes nothing, or knows no controller, brings no duty.
    ss::Journal settled = cut;
    settled.phase = ss::JOURNAL_IDLE;
    CHECK_EQ(ss::mergeKeptJournal(ss::emptyJournal(), settled).phase, ss::JOURNAL_IDLE);
    CHECK_EQ(ss::mergeKeptJournal(ss::emptyJournal(), settled).answeredId, kRequestId);
    CHECK_EQ(ss::mergeKeptJournal(ss::emptyJournal(), ss::cautiousJournal()).phase, ss::JOURNAL_IDLE);
    for (int phase = ss::JOURNAL_RESTARTING; phase <= ss::JOURNAL_PHASE_LAST; ++phase) {
      ss::Journal at = cut;
      at.phase = (uint8_t)phase;
      CHECK_EQ(ss::mergeKeptJournal(ss::emptyJournal(), at).phase, phase);
    }
  }
  {
    // The requests answered: the newest of either, however each holds it.
    ss::Journal kept = ss::emptyJournal();
    const uint32_t ids[] = {kRequestId + 1, kRequestId + 2, kRequestId + 3, kRequestId + 4};
    for (int which = 0; which < 4; ++which) {
      kept = ss::emptyJournal();
      if (which == 0) {
        kept.answeredId = ids[0];
      } else if (which == 1) {
        kept.requestId = ids[1];
      } else if (which == 2) {
        kept.waitingId = ids[2];
      } else {
        kept.reportId = ids[3];
      }
      CHECK_EQ(ss::mergeKeptJournal(ss::emptyJournal(), kept).answeredId, ids[which]);
      ss::Journal newer = ss::emptyJournal();
      newer.answeredId = kRequestId + 9;
      CHECK_EQ(ss::mergeKeptJournal(newer, kept).answeredId, kRequestId + 9);
    }
    ss::Journal own = ss::emptyJournal();  // a journal whose ids say more than its answeredId
    own.requestId = kRequestId + 20;
    own.waitingId = kRequestId + 21;
    CHECK_EQ(ss::mergeKeptJournal(own, ss::emptyJournal()).answeredId, kRequestId + 21);
  }
  {
    // A request that waited, newer than any the journal answered, unless one waits there.
    ss::Journal kept = ss::emptyJournal();
    kept.waitingId = kRequestId + 5;
    kept.answeredId = kRequestId + 5;
    ss::Journal journal = ss::emptyJournal();
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).waitingId, kRequestId + 5);
    journal.answeredId = kRequestId + 5;
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).waitingId, 0u);
    journal.answeredId = kRequestId + 4;
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).waitingId, kRequestId + 5);
    journal.waitingId = kRequestId + 2;
    journal.answeredId = kRequestId + 2;
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).waitingId, kRequestId + 2);
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).answeredId, kRequestId + 5);
    // A start answers it as interrupted, and the same config does not bring it back.
    Desk desk;
    desk.flash = ss::mergeKeptJournal(ss::emptyJournal(), kept);
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId + 5);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(!desk.ask(supervisor, kRequestId + 5));
  }
  {
    // Its result that had yet to go out, unless the journal holds or sent one of the same request
    // or a newer one.
    ss::Journal kept = ss::emptyJournal();
    kept.answeredId = kRequestId + 3;
    kept.reportDue = true;
    kept.reportId = kRequestId + 3;
    kept.reportEpoch = 1795500100u;
    kept.reportOut = 1795500150u;  // it had gone out with that time
    kept.report = refused;
    ss::Journal journal = ss::emptyJournal();
    ss::Journal merged = ss::mergeKeptJournal(journal, kept);
    CHECK(merged.reportDue);
    CHECK_EQ(merged.reportId, kRequestId + 3);
    CHECK_EQ(merged.reportEpoch, 1795500100u);
    CHECK_EQ(merged.reportOut, 1795500150u);
    CHECK_EQ(merged.report.refusals, ss::REFUSE_NOT_LIFEPO4);
    for (int other = -1; other <= 1; ++other) {
      const uint32_t id = (uint32_t)((int64_t)kRequestId + 3 + other);
      journal = ss::emptyJournal();
      journal.reportDue = true;
      journal.reportId = id;
      journal.reportOut = other == 0 ? 1795500160u : 0u;
      journal.report = looked;
      merged = ss::mergeKeptJournal(journal, kept);
      CHECK_EQ(merged.reportId, other < 0 ? kRequestId + 3 : id);  // a due result of an older request gives way
      CHECK_EQ(merged.report.outcome, other < 0 ? refused.outcome : looked.outcome);
      CHECK_EQ(merged.reportOut, other < 0 ? 1795500150u : journal.reportOut);  // with its own time
      journal = ss::emptyJournal();
      journal.sentId = id;
      journal.sentEpoch = 1795500200u;
      merged = ss::mergeKeptJournal(journal, kept);
      CHECK_EQ(merged.reportDue, other < 0);
    }
    kept.reportDue = false;
    CHECK(!ss::mergeKeptJournal(ss::emptyJournal(), kept).reportDue);
  }
  {
    // The time the last result went out with: of the newer request, or the later of the same one.
    ss::Journal kept = ss::emptyJournal();
    kept.sentId = kRequestId + 2;
    kept.sentEpoch = 1795500500u;
    ss::Journal journal = ss::emptyJournal();
    ss::Journal merged = ss::mergeKeptJournal(journal, kept);
    CHECK_EQ(merged.sentId, kRequestId + 2);
    CHECK_EQ(merged.sentEpoch, 1795500500u);
    journal.sentId = kRequestId + 2;
    journal.sentEpoch = 1795500400u;
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).sentEpoch, 1795500500u);
    journal.sentEpoch = 1795500600u;
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).sentEpoch, 1795500600u);
    journal.sentId = kRequestId + 3;
    journal.sentEpoch = 1795500100u;
    merged = ss::mergeKeptJournal(journal, kept);
    CHECK_EQ(merged.sentId, kRequestId + 3);
    CHECK_EQ(merged.sentEpoch, 1795500100u);
    journal.sentId = kRequestId + 1;
    merged = ss::mergeKeptJournal(journal, kept);
    CHECK_EQ(merged.sentId, kRequestId + 2);
    CHECK_EQ(merged.sentEpoch, 1795500500u);
    // And of the last look, the later.
    kept.lookSentEpoch = 1795500700u;
    journal = ss::emptyJournal();
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).lookSentEpoch, 1795500700u);
    journal.lookSentEpoch = 1795500600u;
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).lookSentEpoch, 1795500700u);
    journal.lookSentEpoch = 1795500800u;
    CHECK_EQ(ss::mergeKeptJournal(journal, kept).lookSentEpoch, 1795500800u);
  }
  {
    // Its look that had yet to go out, while the journal has none and sent none.
    ss::Journal kept = ss::emptyJournal();
    kept.lookDue = true;
    kept.lookEpoch = 1795500300u;
    kept.lookOut = 1795500350u;
    kept.look = looked;
    ss::Journal merged = ss::mergeKeptJournal(ss::emptyJournal(), kept);
    CHECK(merged.lookDue);
    CHECK_EQ(merged.lookEpoch, 1795500300u);
    CHECK_EQ(merged.lookOut, 1795500350u);
    CHECK_EQ(merged.look.outcome, ss::OUTCOME_INTERRUPTED);
    ss::Journal journal = ss::emptyJournal();
    journal.lookSentEpoch = 1795500400u;
    CHECK(!ss::mergeKeptJournal(journal, kept).lookDue);
    journal = ss::emptyJournal();
    journal.lookDue = true;
    journal.lookEpoch = 1795500400u;
    journal.look = refused;
    merged = ss::mergeKeptJournal(journal, kept);
    CHECK_EQ(merged.lookEpoch, 1795500400u);
    CHECK_EQ(merged.lookOut, 0u);  // its own look has not gone out: the kept one's time stays out
    CHECK_EQ(merged.look.outcome, refused.outcome);
  }
  {
    // A journal kept aside with nothing in it, and one taken into itself: nothing changes.
    ss::Journal full = cut;
    full.waitingId = kRequestId + 1;
    full.answeredId = kRequestId + 1;
    full.reportDue = true;
    full.reportId = kRequestId;
    full.report = refused;
    full.lookDue = true;
    full.look = looked;
    full.sentId = kRequestId;
    full.sentEpoch = 1795500050u;
    full.lookSentEpoch = 1795500060u;
    ss::Journal back = ss::mergeKeptJournal(full, ss::emptyJournal());
    CHECK(memcmp(&back.report, &full.report, sizeof(full.report)) == 0);
    CHECK_EQ(back.phase, full.phase);
    CHECK_EQ(back.controller, full.controller);
    CHECK_EQ(back.waitingId, full.waitingId);
    CHECK_EQ(back.answeredId, full.answeredId);
    CHECK_EQ(back.sentEpoch, full.sentEpoch);
    CHECK_EQ(back.lookSentEpoch, full.lookSentEpoch);
    back = ss::mergeKeptJournal(full, full);
    CHECK_EQ(back.reportId, full.reportId);
    CHECK_EQ(back.waitingId, full.waitingId);
    CHECK_EQ(back.requestId, full.requestId);
    CHECK_EQ(back.sentEpoch, full.sentEpoch);
    CHECK(back.reportDue && back.lookDue);
  }
  {
    // The whole way: a run on controller 7 is cut short as it restarts the controller, and its
    // result goes out. The next start cannot read the journal, and its cautious look goes to the
    // controller the config names now, 1. Once the kept journal reads, the duty goes to 7, whose
    // edit still waits; its result goes out later than the first, though the clock was set back
    // an hour since; and the request is not taken on again.
    Desk desk;
    desk.bus.slave = 7;
    desk.sim.slaveId = 7;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.bus.before = [&desk](size_t, char kind, uint16_t) {
      if (kind == 'c' && desk.bus.count('w') > 0) {
        desk.sim.powered = false;
      }
    };
    CHECK(desk.ask(supervisor, kRequestId));
    CHECK(desk.pass(supervisor));
    CHECK(supervisor.dutyOwed());
    CHECK_EQ(desk.reports.size(), 1);
    CHECK(desk.reports.back().result.followUp);
    const ss::Journal kept = desk.flash;
    CHECK_EQ(kept.controller, 7);
    CHECK_EQ(kept.sentId, kRequestId);
    CHECK_EQ(kept.sentEpoch, desk.reports.back().sent);
    // The start that could not read it: the cautious look was settled at controller 1.
    ss::Journal since = ss::emptyJournal();
    since.lookSentEpoch = kept.sentEpoch + 60;
    desk.flash = ss::mergeKeptJournal(since, kept);
    desk.configured = 1;
    desk.epochBase -= 3600.0;
    desk.advance(60000);
    desk.bus.before = nullptr;
    desk.sim.powered = true;
    CHECK(editPending(desk.sim));
    ss::Supervisor restarted;
    desk.boot(restarted);
    CHECK(restarted.dutyOwed());
    CHECK_EQ(restarted.controllerToUse(1), 7);
    CHECK(desk.pass(restarted));
    CHECK(!restarted.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.reports.size(), 2);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(desk.reports.back().sent > kept.sentEpoch);
    CHECK_EQ(desk.flash.lookSentEpoch, since.lookSentEpoch);
    CHECK(!desk.ask(restarted, kRequestId));
    CHECK_EQ(restarted.controllerToUse(1), 1);
  }
}

// Firmware that never talks to the controller (built without programming, or without RS-485)
// calls maintain() and not service(): it writes again a journal that flash did not take, as
// service() does. resultOnlyInRam() is what holds back the client's config acknowledgement. What
// its journal says is owed to a controller stays in it, for firmware that can settle it.
static void testJournalMaintenance() {
  const ss::Profile profile = ss::lifepo4Profile();
  {
    // A request refused while flash takes nothing: the refusal is in RAM alone until flash takes
    // the journal, which maintain() tries again every JOURNAL_RETRY_MS.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(!supervisor.journalUnsaved());
    CHECK(!supervisor.resultOnlyInRam());
    desk.failSaves = 2;
    CHECK(supervisor.request(kRequestId, profile, 0, ss::REFUSE_NOT_BUILT, true, desk.clock(), desk.millisNow()));
    CHECK_EQ(desk.saves.size(), 1);  // a refusal is written once
    CHECK(supervisor.reportDue());
    CHECK(supervisor.journalUnsaved());
    CHECK(supervisor.resultOnlyInRam());
    desk.advance(ss::JOURNAL_RETRY_MS - 1);
    supervisor.maintain(desk.millisNow());
    CHECK_EQ(desk.saves.size(), 1);
    desk.advance(1);
    supervisor.maintain(desk.millisNow());
    CHECK_EQ(desk.saves.size(), 2);  // refused again
    CHECK(supervisor.resultOnlyInRam());
    supervisor.maintain(desk.millisNow());
    CHECK_EQ(desk.saves.size(), 2);  // and not tried again at once
    desk.advance(ss::JOURNAL_RETRY_MS);
    supervisor.maintain(desk.millisNow());
    CHECK_EQ(desk.saves.size(), 3);
    CHECK(!supervisor.journalUnsaved());
    CHECK(!supervisor.resultOnlyInRam());
    CHECK(supervisor.reportDue());  // it has yet to go out, and is safe in flash now
    CHECK(desk.flash.reportDue && desk.flash.reportId == kRequestId);
    CHECK_EQ(desk.flash.report.refusals, ss::REFUSE_NOT_BUILT);
    CHECK_EQ(desk.flash.answeredId, kRequestId);
    desk.advance(10ull * ss::JOURNAL_RETRY_MS);
    supervisor.maintain(desk.millisNow());
    CHECK_EQ(desk.saves.size(), 3);  // nothing to write
    // A restart now sends the refusal, and takes the request as answered.
    ss::Supervisor restarted;
    desk.boot(restarted);
    CHECK_EQ(desk.reports.size(), 1);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NOT_BUILT);
    CHECK(!desk.ask(restarted, kRequestId));
    CHECK(desk.bus.log.empty());
  }
  {
    // The Notecard has the result before flash takes the journal: it is no longer in RAM alone,
    // although the journal in flash still lacks the request.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    desk.failSaves = 2;
    CHECK(supervisor.request(kRequestId, profile, 0, ss::REFUSE_NOT_BUILT, true, desk.clock(), desk.millisNow()));
    CHECK(supervisor.resultOnlyInRam());
    supervisor.reportTaken((uint32_t)desk.clock(), desk.millisNow());
    CHECK_EQ(desk.saves.size(), 2);
    CHECK(supervisor.journalUnsaved());
    CHECK(!supervisor.reportDue());
    CHECK(!supervisor.resultOnlyInRam());
    desk.advance(ss::JOURNAL_RETRY_MS);
    supervisor.maintain(desk.millisNow());
    CHECK_EQ(desk.saves.size(), 3);
    CHECK(!supervisor.journalUnsaved());
    CHECK(!desk.flash.reportDue && desk.flash.answeredId == kRequestId);
  }
  {
    // A request that waits, in flash: no result, so nothing in RAM alone. One whose journal flash
    // refuses is refused at once, and that refusal is.
    Desk desk;
    ss::Supervisor supervisor;
    desk.boot(supervisor);
    CHECK(supervisor.request(kRequestId, profile, 0, 0, true, desk.clock(), desk.millisNow()));
    CHECK(supervisor.requestWaiting());
    CHECK(!supervisor.journalUnsaved());
    CHECK(!supervisor.resultOnlyInRam());
    desk.failSaves = 2;
    CHECK(supervisor.request(kRequestId + 1, profile, 0, 0, true, desk.clock(), desk.millisNow()));
    CHECK(!supervisor.requestWaiting());
    CHECK_EQ(supervisor.reportRequestId(), kRequestId + 1);
    CHECK_EQ(supervisor.report().refusals, ss::REFUSE_JOURNAL);
    CHECK(supervisor.resultOnlyInRam());
    // service() writes it again on the same timetable.
    desk.advance(ss::JOURNAL_RETRY_MS);
    CHECK(!desk.pass(supervisor));  // and the Notecard takes the result in that pass
    CHECK_EQ(desk.saves.size(), 5);  // the first request, two refused for the second, the retry, and that the result went out
    CHECK(!supervisor.journalUnsaved());
    CHECK(!supervisor.resultOnlyInRam());
    CHECK(desk.bus.log.empty());
  }
  {
    // A run that firmware with programming left cut short, on controller 7, which waits for its
    // restart. Firmware that only calls maintain() settles none of it and keeps all of it: how
    // far the run came, the controller it talked to and the function it read it with stay in the
    // journal through a request it refuses, a withdrawal, three days of passes and its own
    // restart, and nothing goes to the controller. Firmware with programming that starts on that
    // journal looks at controller 7, asking first with that function, and sends the restart.
    const auto sameDuty = [](const ss::Journal &a, const ss::Journal &b) {
      return a.requestId == b.requestId && a.phase == b.phase && a.controller == b.controller &&
             a.readFunction == b.readFunction;
    };
    Desk desk;
    desk.bus.slave = 7;
    desk.sim.slaveId = 7;
    desk.flash = journalOf(kRequestId, ss::JOURNAL_RESTARTING);
    desk.flash.controller = 7;
    desk.flash.readFunction = MB_FC_READ_HOLDING;  // the poll reads with MB_FC_READ_INPUT
    desk.sim.regs[A_ARRAY_FAULT] = EDIT_ARRAY;
    desk.sim.regs[A_LOAD_FAULT] = EDIT_LOAD;
    const ss::Journal owed = desk.flash;
    for (uint32_t start = 0; start < 2; ++start) {
      ss::Supervisor without;
      desk.boot(without);
      CHECK(without.dutyOwed());
      const uint32_t requestId = kRequestId + 1 + start;
      CHECK(desk.ask(without, requestId, profile, 0, ss::REFUSE_NOT_BUILT));
      CHECK(!without.requestWaiting());
      CHECK_EQ(desk.reports.size(), start + 1);
      CHECK_EQ(desk.reports.back().requestId, requestId);
      CHECK_EQ(desk.reports.back().result.refusals, ss::REFUSE_NOT_BUILT);
      CHECK(!without.withdraw(ss::REFUSE_WITHDRAWN, desk.clock(), desk.millisNow()));  // nothing waits
      for (unsigned pass = 0; pass < 3 * 24 * 60; ++pass) {
        desk.advance(60000);
        without.maintain(desk.millisNow());
      }
      CHECK(without.dutyOwed());
      CHECK(sameDuty(without.journal(), owed));
      CHECK(sameDuty(desk.flash, owed));
      CHECK_EQ(desk.flash.answeredId, requestId);
      CHECK_EQ(desk.reports.size(), start + 1);  // the refusal, and nothing about the duty
      CHECK(desk.bus.log.empty());
      CHECK(editPending(desk.sim));
      CHECK_EQ(desk.sim.resets, 0);
    }
    ss::Supervisor with;
    desk.boot(with);
    CHECK(with.dutyOwed());
    CHECK_EQ(with.controllerToUse(1), 7);
    CHECK(givenFunction(with, 7, MB_FC_READ_INPUT) == std::make_pair(0, (int)MB_FC_READ_HOLDING));
    CHECK(desk.pass(with));
    CHECK(!with.dutyOwed());
    CHECK(!editPending(desk.sim));
    CHECK_EQ(desk.sim.resets, 1);
    CHECK_EQ(desk.reports.size(), 3);
    CHECK_EQ(desk.reports.back().requestId, kRequestId);
    CHECK_EQ(desk.reports.back().result.outcome, ss::OUTCOME_INTERRUPTED);
    CHECK(!desk.reports.back().result.followUp);
    CHECK_EQ(desk.flash.phase, ss::JOURNAL_IDLE);
  }
}

int main() {
  startTestTimeLimit();
  testProfile();
  testPlan();
  testQuietRun();
  testPendingBefore();
  testRefusals();
  testFirstRestart();
  testWrites();
  testFinalRestart();
  testLineNotQuiet();
  testUnsentReads();
  testRecovery();
  testSweeps();
  testLateReplies();
  testSettledLine();
  testLimitsLast();
  testCompensationOff();
  testText();
  testSmallThings();
  testRequestJson();
  testResultJson();
  testSupervisor();
  testSettledLineSupervised();
  testWantsLine();
  testHistoryLost();
  testKeptDuty();
  testBindDuty();
  testWantsPass();
  testSendTimeFirst();
  testReplayKeepsItsTime();
  testWithdraw();
  testJournalKeeps();
  testJournalMaintenance();
  testResultsApart();
  testKeptJournal();
  testLineForDuty();
  testLineTurns();
  testReadFunction();
  testSupervisorSweeps();
  testTimeLimit();
  // Most runs and looks of the suite began with a pause for the line to settle (2,659 of them).
  CHECK_MSG(gStartsHeld >= 2000, "%ld runs and looks began on a line that had yet to settle", gStartsHeld);
  CHECK_EQ(gAllocLive, 0);

  if (gFailures != 0) {
    fprintf(stderr, "sunsaver_program: %ld of %ld checks FAILED\n", gFailures, gChecks);
    return 1;
  }
  printf("sunsaver_program: all %ld checks passed\n", gChecks);
  return 0;
}
