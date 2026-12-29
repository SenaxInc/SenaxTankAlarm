// Host tests of TankAlarm-112025-Common/src/TankAlarm_ChargerWatch.h: what the client reads of the
// SunSaver MPPT beside a poll's four values, the alarms and the daily report's "chg" that come of
// it, and what the server keeps of both. The registers and bits of TankAlarm_Solar.h are held
// against OptaView's profile of the controller first.
//
//   make -C tests/host/charger_watch test ARDUINOJSON_DIR=/path/to/ArduinoJson/src    # v7.4.3
//
// charger_client_test.cpp runs the same header under the client's own code, on a simulated charger.

#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <algorithm>
#include <fstream>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <ArduinoJson.h>

#include "TankAlarm_ChargerWatch.h"

using namespace charger;

#ifndef PROFILE
#define PROFILE "../../../OptaView/profiles/sunsaver-mppt.json"
#endif
#ifndef SOLAR_HEADER
#define SOLAR_HEADER "../../../TankAlarm-112025-Common/src/TankAlarm_Solar.h"
#endif

static unsigned long gChecks = 0;
static unsigned long gFailures = 0;

#define CHECK(cond)                                                    \
  do {                                                                 \
    ++gChecks;                                                         \
    if (!(cond)) {                                                     \
      ++gFailures;                                                     \
      printf("FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);           \
    }                                                                  \
  } while (0)
#define CHECK_TEXT(got, want)                                                                               \
  do {                                                                                                      \
    ++gChecks;                                                                                              \
    const std::string got_ = (got);                                                                         \
    const std::string want_ = (want);                                                                       \
    if (got_ != want_) {                                                                                    \
      ++gFailures;                                                                                          \
      printf("FAIL %s:%d:\n  got  \"%s\"\n  want \"%s\"\n", __FILE__, __LINE__, got_.c_str(), want_.c_str()); \
    }                                                                                                       \
  } while (0)
#define CHECK_NUM(got, want)                                                                \
  do {                                                                                      \
    ++gChecks;                                                                              \
    const long long got_ = (long long)(got);                                                \
    const long long want_ = (long long)(want);                                              \
    if (got_ != want_) {                                                                    \
      ++gFailures;                                                                          \
      printf("FAIL %s:%d: %s is %lld, want %lld\n", __FILE__, __LINE__, #got, got_, want_); \
    }                                                                                       \
  } while (0)

#define COUNT_OF(a) (sizeof(a) / sizeof((a)[0]))

static std::string jsonOf(JsonVariantConst v) {
  std::string text;
  serializeJson(v, text);
  return text;
}
// A fixed sequence of pseudo-random numbers.
static uint32_t gSeed = 1;
static uint32_t randomBelow(uint32_t n) {
  gSeed = gSeed * 1664525UL + 1013904223UL;
  return (gSeed >> 8) % n;
}

// ---------------------------------------------------------------------------------------------
// The registers and bits, against OptaView's profile
// ---------------------------------------------------------------------------------------------

struct Register {
  const char *macro;
  uint16_t address;
  const char *name;  // in the profile, as in the specification
  uint8_t word;      // of the register's words, which
};
#define REGISTER(macro, name, word) {#macro, macro, name, word}
static const Register REGISTERS[] = {
    REGISTER(SS_REG_BATTERY_VOLTAGE, "adc_vb_f", 0),
    REGISTER(SS_REG_ARRAY_VOLTAGE, "adc_va_f", 0),
    REGISTER(SS_REG_LOAD_VOLTAGE, "adc_vl_f", 0),
    REGISTER(SS_REG_CHARGE_CURRENT, "adc_ic_f", 0),
    REGISTER(SS_REG_LOAD_CURRENT, "adc_il_f", 0),
    REGISTER(SS_REG_HEATSINK_TEMP, "T_hs", 0),
    REGISTER(SS_REG_BATTERY_TEMP, "T_batt", 0),
    REGISTER(SS_REG_AMBIENT_TEMP, "T_amb", 0),
    REGISTER(SS_REG_REMOTE_TEMP, "T_rts", 0),
    REGISTER(SS_REG_CHARGE_STATE, "charge_state", 0),
    REGISTER(SS_REG_ARRAY_FAULT, "array_fault", 0),
    REGISTER(SS_REG_CHARGE_AH_HI, "Ahc_t", 0),
    REGISTER(SS_REG_CHARGE_AH_LO, "Ahc_t", 1),
    REGISTER(SS_REG_LOAD_STATE, "load_state", 0),
    REGISTER(SS_REG_LOAD_FAULT, "load_fault", 0),
    REGISTER(SS_REG_LOAD_CUTOFF, "V_lvd", 0),
    REGISTER(SS_REG_LOAD_AH_HI, "Ahl_t", 0),
    REGISTER(SS_REG_LOAD_AH_LO, "Ahl_t", 1),
    REGISTER(SS_REG_HOURMETER_HI, "hourmeter", 0),
    REGISTER(SS_REG_HOURMETER_LO, "hourmeter", 1),
    REGISTER(SS_REG_ALARM_HI, "alarm", 0),
    REGISTER(SS_REG_ALARM_LO, "alarm", 1),
    REGISTER(SS_REG_SWEEP_VMP, "Sweep_Vmp", 0),
    REGISTER(SS_REG_SWEEP_PMAX, "Sweep_Pmax", 0),
    REGISTER(SS_REG_SWEEP_VOC, "Sweep_Voc", 0),
    REGISTER(SS_REG_BATTERY_V_MIN_DAILY, "Vb_min_daily", 0),
    REGISTER(SS_REG_BATTERY_V_MAX_DAILY, "Vb_max_daily", 0),
    REGISTER(SS_REG_AHC_DAILY, "Ahc_daily", 0),
    REGISTER(SS_REG_AHL_DAILY, "Ahl_daily", 0),
    REGISTER(SS_REG_ARRAY_FAULT_DAILY, "array_fault_daily", 0),
    REGISTER(SS_REG_LOAD_FAULT_DAILY, "load_fault_daily", 0),
    REGISTER(SS_REG_ALARM_DAILY_HI, "alarm_daily", 0),
    REGISTER(SS_REG_ALARM_DAILY_LO, "alarm_daily", 1),
};

struct Bit {
  uint32_t bit;
  const char *label;
};
static const Bit ARRAY_BITS[] = {
    {SS_ARRAY_FAULT_OVERCURRENT, "Overcurrent"},
    {SS_ARRAY_FAULT_FETS_SHORTED, "FETs shorted"},
    {SS_ARRAY_FAULT_SOFTWARE, "Software bug"},
    {SS_ARRAY_FAULT_BATTERY_HVD, "Battery HVD"},
    {SS_ARRAY_FAULT_ARRAY_HVD, "Array HVD"},
    {SS_ARRAY_FAULT_EEPROM_EDIT, "EEPROM setting edit (reset required)"},
    {SS_ARRAY_FAULT_RTS_SHORTED, "RTS shorted"},
    {SS_ARRAY_FAULT_RTS_DISCONNECTED, "RTS was valid, now disconnected"},
    {SS_ARRAY_FAULT_LOCAL_TEMP, "Local temperature sensor failed"},
};
static const Bit LOAD_BITS[] = {
    {SS_LOAD_FAULT_SHORT_CIRCUIT, "External short circuit"},
    {SS_LOAD_FAULT_OVERCURRENT, "Overcurrent"},
    {SS_LOAD_FAULT_FETS_SHORTED, "FETs shorted"},
    {SS_LOAD_FAULT_SOFTWARE, "Software bug"},
    {SS_LOAD_FAULT_HVD, "HVD"},
    {SS_LOAD_FAULT_HEATSINK_HOT, "Heatsink over-temperature"},
    {SS_LOAD_FAULT_EEPROM_EDIT, "EEPROM setting edit (reset required)"},
};
static const Bit ALARM_BITS[] = {
    {SS_ALARM_RTS_OPEN, "RTS open"},
    {SS_ALARM_RTS_SHORTED, "RTS shorted"},
    {SS_ALARM_RTS_DISCONNECTED, "RTS disconnected"},
    {SS_ALARM_THS_OPEN, "Ths open"},
    {SS_ALARM_THS_SHORTED, "Ths shorted"},
    {SS_ALARM_HOT, "SSMPPT hot"},
    {SS_ALARM_CURRENT_LIMIT, "Current limit"},
    {SS_ALARM_CURRENT_OFFSET, "Current offset"},
    {SS_ALARM_UNCALIBRATED, "Uncalibrated"},
    {SS_ALARM_RTS_MISWIRE, "RTS miswire"},
    {SS_ALARM_MISWIRE, "Miswire"},
    {SS_ALARM_FET_OPEN, "FET open"},
    {SS_ALARM_P12, "P12"},
    {SS_ALARM_HIGH_VA_CURRENT_LIMIT, "High Va current limit"},
};

static uint32_t bitsOf(const Bit *bits, size_t count) {
  uint32_t all = 0;
  for (size_t i = 0; i < count; ++i) {
    all |= bits[i].bit;
  }
  return all;
}

// The profile's labels of a word's bits, by their place, are the header's bits: each has its name
// there, and there is none that the header lacks.
static void checkBits(JsonArrayConst labels, const Bit *bits, size_t count) {
  CHECK(labels.size() > 0);
  uint32_t seen = 0;
  for (size_t place = 0; place < labels.size(); ++place) {
    const uint32_t bit = 1ul << place;
    const char *found = nullptr;
    for (size_t i = 0; i < count; ++i) {
      if (bits[i].bit == bit) {
        found = bits[i].label;
      }
    }
    if (labels[place].isNull()) {
      CHECK(found == nullptr);
    } else {
      CHECK_TEXT(found != nullptr ? found : "", labels[place].as<const char *>());
      seen |= bit;
    }
  }
  CHECK_NUM(seen, bitsOf(bits, count));
}

static JsonObjectConst registerNamed(JsonDocument &profile, const char *name) {
  for (JsonObjectConst r : profile["registers"].as<JsonArrayConst>()) {
    if (strcmp(r["name"] | "", name) == 0) {
      return r;
    }
  }
  return JsonObjectConst();
}

static void testRegistersAgainstTheProfile() {
  JsonDocument profile;
  std::ifstream file(PROFILE);
  CHECK(file.good());
  CHECK(deserializeJson(profile, file) == DeserializationError::Ok);

  for (const Register &r : REGISTERS) {
    const JsonObjectConst entry = registerNamed(profile, r.name);
    const uint16_t address = (uint16_t)(strtoul(entry["addr"] | "0", nullptr, 16) + r.word);
    CHECK_TEXT(std::string(r.macro) + " " + std::to_string(r.address), std::string(r.macro) + " " + std::to_string(address));
    // Of two words, the first is the high one.
    const uint8_t count = strcmp(entry["type"] | "", "u32") == 0 ? 2 : (uint8_t)(entry["words"] | 1);
    CHECK(r.word < count);
  }

  // Each register that the header names is in the list above: the client reads none that the
  // specification does not have, or has as something else.
  std::ifstream header(SOLAR_HEADER);
  CHECK(header.good());
  size_t named = 0;
  for (std::string line; std::getline(header, line);) {
    if (line.compare(0, 15, "#define SS_REG_") != 0) {
      continue;
    }
    const std::string macro = line.substr(8, line.find(' ', 8) - 8);
    bool found = false;
    for (const Register &r : REGISTERS) {
      found = found || macro == r.macro;
    }
    if (!found) {
      printf("%s is not held against the profile\n", macro.c_str());
    }
    CHECK(found);
    ++named;
  }
  CHECK_NUM(named, COUNT_OF(REGISTERS));

  // The cut-off is on the same scale as the battery's voltage, and so are the sweep's voltages and
  // the log's: the specification's n * 100 / 32768, which is the reader's and the watch's
  // (testScale()). The power has a scale of its own.
  const char *battery = registerNamed(profile, "adc_vb_f")["scale"] | "";
  CHECK(battery[0] != '\0');
  CHECK_TEXT(registerNamed(profile, "V_lvd")["scale"] | "", battery);
  CHECK_TEXT(registerNamed(profile, "Sweep_Vmp")["scale"] | "", battery);
  CHECK_TEXT(registerNamed(profile, "Sweep_Voc")["scale"] | "", battery);
  for (const char *name : {"adc_va_f", "Vb_min_daily", "Vb_max_daily"}) {
    CHECK_TEXT(registerNamed(profile, name)["scale"] | "", battery);
  }
  JsonObjectConst voltage = profile["scales"][battery];
  CHECK_NUM(voltage["num"] | 0, 100);
  CHECK_NUM(voltage["den"] | 0, 32768);
  CHECK(fabs((voltage["num"] | 0.0) / (voltage["den"] | 1.0) - (double)volts(1)) < 1e-9);
  JsonObjectConst power = profile["scales"][registerNamed(profile, "Sweep_Pmax")["scale"] | ""];
  CHECK(fabs((power["num"] | 0.0) / (power["den"] | 1.0) - (double)watts(1)) < 1e-9);
  for (const char *name : {"Ahc_t", "Ahl_t", "Ahc_daily", "Ahl_daily"}) {
    JsonObjectConst scale = profile["scales"][registerNamed(profile, name)["scale"] | ""];
    CHECK_NUM(scale["num"] | 0, 1);
    CHECK_NUM(scale["den"] | 0, 10);
  }
  for (const char *name : {"T_hs", "T_batt", "T_amb", "T_rts"}) {
    CHECK_TEXT(registerNamed(profile, name)["type"] | "", "i8");
    CHECK_TEXT(registerNamed(profile, name)["units"] | "", "C");
  }
  CHECK_NUM(strtoul(registerNamed(profile, "T_rts")["sentinel"]["raw"] | "0", nullptr, 16), SS_REMOTE_TEMP_NONE);

  // The bits of the faults and alarms, for the day as for now.
  JsonObjectConst labels = profile["labels"];
  checkBits(labels["array_fault"], ARRAY_BITS, COUNT_OF(ARRAY_BITS));
  checkBits(labels["load_fault"], LOAD_BITS, COUNT_OF(LOAD_BITS));
  checkBits(labels["alarm"], ALARM_BITS, COUNT_OF(ALARM_BITS));
  CHECK_NUM(SS_ARRAY_FAULT_KNOWN, bitsOf(ARRAY_BITS, COUNT_OF(ARRAY_BITS)));
  CHECK_NUM(SS_LOAD_FAULT_KNOWN, bitsOf(LOAD_BITS, COUNT_OF(LOAD_BITS)));
  CHECK_NUM(SS_ALARM_KNOWN, bitsOf(ALARM_BITS, COUNT_OF(ALARM_BITS)));
  CHECK_TEXT(registerNamed(profile, "array_fault")["labels"] | "", "array_fault");
  CHECK_TEXT(registerNamed(profile, "array_fault_daily")["labels"] | "", "array_fault");
  CHECK_TEXT(registerNamed(profile, "load_fault")["labels"] | "", "load_fault");
  CHECK_TEXT(registerNamed(profile, "load_fault_daily")["labels"] | "", "load_fault");
  CHECK_TEXT(registerNamed(profile, "alarm")["labels"] | "", "alarm");
  CHECK_TEXT(registerNamed(profile, "alarm_daily")["labels"] | "", "alarm");

  // The states.
  CHECK_TEXT(jsonOf(labels["load_state"]), "[\"START\",\"LOAD_ON\",\"LVD_WARNING\",\"LVD\",\"FAULT\",\"DISCONNECT\"]");
  CHECK_NUM(LOAD_STATE_START, 0);
  CHECK_NUM(LOAD_STATE_ON, 1);
  CHECK_NUM(LOAD_STATE_LVD_WARNING, 2);
  CHECK_NUM(LOAD_STATE_LVD, 3);
  CHECK_NUM(LOAD_STATE_FAULT, 4);
  CHECK_NUM(LOAD_STATE_DISCONNECT, 5);
}

// The scale of every voltage that is read: the specification's, n * 100 * 2^-15, for the reader
// (charger_client_test.cpp reads a controller by it) as for the watch and the log.
static void testScale() {
  CHECK(SS_SCALE_VOLTAGE_12V == 100.0f);
  CHECK(SS_SCALE_DIVISOR == 32768.0f);
  // The specification's own example of a voltage: 0x0F96 is 12.18 V.
  CHECK(fabsf(volts(0x0F96) - 12.18f) < 0.005f);
  // What the controller at the Silas site gave in December 2026, which settled it. The cut-off in
  // effect is the factory's 11.50 V. By the scale of up to v2.7.1 it was shown as 11.12 V.
  CHECK(fabsf(volts(3768) - 11.50f) < 0.002f);
  CHECK(fabsf(3768.0f * 96.667f / 32768.0f - 11.12f) < 0.005f);
  // The lowest voltage in its log of a day on which it switched LOAD off is one count under that.
  CHECK(volts(3767) < 11.50f && volts(3767) > 11.49f);
  // The power's scale holds the same 100 V: n * 989.5 * 2^-16, and 989.5 is 100 V x 79.16 A / 8.
  CHECK(fabs(2.0 * (double)SS_SCALE_POWER_12V - 100.0 * (double)SS_SCALE_CURRENT_12V / 8.0) < 1e-3);
  CHECK(fabs((double)watts(1) - 989.5 / 65536.0) < 1e-9);
}

// ---------------------------------------------------------------------------------------------
// Faults and alarms by name
// ---------------------------------------------------------------------------------------------

static const uint32_t EVERY_CONDITION = CONDITION_COUNT == 32 ? 0xFFFFFFFFul : (1ul << CONDITION_COUNT) - 1;

static void testConditions() {
  // Each bit of the specification is of one condition, or says nothing of a fault.
  Words used = words(0, 0, 0);
  std::set<std::string> names;
  std::string reportOnly;
  for (const Condition &c : CONDITIONS) {
    const Words own = words(c.array, c.load, c.alarms);
    CHECK(any(own));
    CHECK(!any(shared(used, own)));
    used = joined(used, own);
    CHECK(names.insert(c.name).second);
    CHECK(strchr(c.name, ',') == nullptr);  // a text puts them between the names
    if (!c.alert) {
      reportOnly += std::string(c.name) + "; ";
    }
  }
  CHECK_NUM(used.array, bitsOf(ARRAY_BITS, COUNT_OF(ARRAY_BITS)));
  CHECK_NUM(used.load, bitsOf(LOAD_BITS, COUNT_OF(LOAD_BITS)));
  CHECK_NUM(used.alarms, bitsOf(ALARM_BITS, COUNT_OF(ALARM_BITS)) & ~(SS_ALARM_RTS_OPEN | SS_ALARM_RTS_SHORTED | SS_ALARM_CURRENT_LIMIT |
                                                                      SS_ALARM_HIGH_VA_CURRENT_LIMIT | SS_ALARM_P12));
  CHECK_TEXT(reportOnly, "charger hot; restart due for new settings; not calibrated; current reading off; ");

  // A site without a remote sensor, whose alarm "RTS open" may be on all the time, has no fault, nor
  // has one where the charger limits its current.
  CHECK_NUM(conditionsOf(words(0, 0, SS_ALARM_RTS_OPEN), false), 0);
  CHECK_NUM(conditionsOf(words(0, 0, SS_ALARM_CURRENT_LIMIT | SS_ALARM_HIGH_VA_CURRENT_LIMIT), false), 0);
  // Should the two words of the alarms turn out to be the other way round, no alarm, and no two of
  // them, are taken for a fault that they do not say.
  for (const Bit &one : ALARM_BITS) {
    for (const Bit &other : ALARM_BITS) {
      const uint32_t alarms = one.bit | other.bit;
      Words turned = words(0, 0, (alarms << 16) | (alarms >> 16));
      keepKnown(&turned);
      CHECK_NUM(conditionsOf(turned, false), 0);
    }
  }

  // The same trouble in more than one word is one condition.
  char named[200];
  for (uint16_t fault : {SS_ARRAY_FAULT_RTS_SHORTED, SS_ARRAY_FAULT_RTS_DISCONNECTED}) {
    nameConditions(conditionsOf(words(fault, 0, SS_ALARM_RTS_DISCONNECTED), true), named, sizeof(named));
    CHECK_TEXT(named, "battery temperature sensor lost");
    nameConditions(conditionsOf(words(fault, 0, 0), true), named, sizeof(named));
    CHECK_TEXT(named, "battery temperature sensor lost");
  }
  nameConditions(conditionsOf(words(SS_ARRAY_FAULT_BATTERY_HVD, SS_LOAD_FAULT_HVD, 0), true), named, sizeof(named));
  CHECK_TEXT(named, "battery voltage too high");
  nameConditions(conditionsOf(words(SS_ARRAY_FAULT_LOCAL_TEMP, 0, SS_ALARM_THS_OPEN | SS_ALARM_HOT), true), named, sizeof(named));
  CHECK_TEXT(named, "charger temperature sensor failed");
  nameConditions(conditionsOf(words(SS_ARRAY_FAULT_LOCAL_TEMP, 0, SS_ALARM_THS_OPEN | SS_ALARM_HOT), false), named, sizeof(named));
  CHECK_TEXT(named, "charger temperature sensor failed, charger hot");
  nameConditions(conditionsOf(words(0, SS_LOAD_FAULT_OVERCURRENT, 0), true), named, sizeof(named));
  CHECK_TEXT(named, "overload on LOAD");

  // And back: of some words, the bits of a set of conditions.
  const Words full = words(SS_ARRAY_FAULT_KNOWN, SS_LOAD_FAULT_KNOWN, SS_ALARM_KNOWN);
  CHECK(!any(charger::bitsOf(0, full)));
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    const Words own = charger::bitsOf(1ul << i, full);
    CHECK(own.array == CONDITIONS[i].array && own.load == CONDITIONS[i].load && own.alarms == CONDITIONS[i].alarms);
    CHECK(!any(charger::bitsOf(1ul << i, without(full, own))));
    CHECK_NUM(conditionsOf(charger::bitsOf(EVERY_CONDITION & ~(1ul << i), full), false), EVERY_CONDITION & ~(1ul << i));
  }

  // A word with a bit that has no meaning is not a word of faults; the other two still are.
  Words w = words(SS_ARRAY_FAULT_SOFTWARE | 0x0200, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_HOT);
  CHECK_NUM(keepKnown(&w), WORD_LOAD | WORD_ALARMS);
  CHECK_NUM(w.array, 0);
  CHECK_NUM(w.load, SS_LOAD_FAULT_OVERCURRENT);
  CHECK_NUM(w.alarms, SS_ALARM_HOT);
  w = words(SS_ARRAY_FAULT_SOFTWARE, SS_LOAD_FAULT_OVERCURRENT | 0x0080, SS_ALARM_HOT);
  CHECK_NUM(keepKnown(&w), WORD_ARRAY | WORD_ALARMS);
  CHECK_NUM(w.array, SS_ARRAY_FAULT_SOFTWARE);
  CHECK_NUM(w.load, 0);
  w = words(SS_ARRAY_FAULT_SOFTWARE, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_HOT | (1ul << 18));
  CHECK_NUM(keepKnown(&w), WORD_ARRAY | WORD_LOAD);
  CHECK_NUM(w.load, SS_LOAD_FAULT_OVERCURRENT);
  CHECK_NUM(w.alarms, 0);
  w = words(SS_ARRAY_FAULT_KNOWN, SS_LOAD_FAULT_KNOWN, SS_ALARM_KNOWN);
  CHECK_NUM(keepKnown(&w), ALL_WORDS);
  CHECK_NUM(w.array, SS_ARRAY_FAULT_KNOWN);
  CHECK_NUM(w.load, SS_LOAD_FAULT_KNOWN);
  CHECK_NUM(w.alarms, SS_ALARM_KNOWN);
  // Any of those bits beside one that is a fault, also the ones between the alarms' own (8, 9, 12, 13).
  const uint32_t arrayKnown = bitsOf(ARRAY_BITS, COUNT_OF(ARRAY_BITS)), loadKnown = bitsOf(LOAD_BITS, COUNT_OF(LOAD_BITS)),
                 alarmsKnown = bitsOf(ALARM_BITS, COUNT_OF(ALARM_BITS));
  for (uint8_t place = 0; place < 32; ++place) {
    const uint32_t bit = 1ul << place;
    w = words(0, 0, SS_ALARM_MISWIRE | bit);
    CHECK_NUM(keepKnown(&w), (alarmsKnown & bit) != 0 ? ALL_WORDS : WORD_ARRAY | WORD_LOAD);
    CHECK_NUM(w.alarms, (alarmsKnown & bit) != 0 ? SS_ALARM_MISWIRE | bit : 0);
    if (place < 16) {
      w = words((uint16_t)(SS_ARRAY_FAULT_ARRAY_HVD | bit), 0, 0);
      CHECK_NUM(keepKnown(&w), (arrayKnown & bit) != 0 ? ALL_WORDS : WORD_LOAD | WORD_ALARMS);
      CHECK_NUM(w.array, (arrayKnown & bit) != 0 ? SS_ARRAY_FAULT_ARRAY_HVD | bit : 0);
      w = words(0, (uint16_t)(SS_LOAD_FAULT_OVERCURRENT | bit), 0);
      CHECK_NUM(keepKnown(&w), (loadKnown & bit) != 0 ? ALL_WORDS : WORD_ARRAY | WORD_ALARMS);
      CHECK_NUM(w.load, (loadKnown & bit) != 0 ? SS_LOAD_FAULT_OVERCURRENT | bit : 0);
    }
  }
}

// The names in every room, of every set of one and two conditions and of random ones: whole names
// in their order, then how many are missing, and never past the room.
static void checkNames(uint32_t set, size_t size) {
  char out[480];
  memset(out, '#', sizeof(out));
  nameConditions(set, out, size);
  if (size == 0) {
    CHECK(out[0] == '#');
    return;
  }
  bool ended = false;
  for (size_t i = 0; i < size; ++i) {
    ended = ended || out[i] == '\0';
  }
  CHECK(ended);
  for (size_t i = size; i < sizeof(out); ++i) {
    if (out[i] != '#') {
      CHECK(out[i] == '#');
      return;
    }
  }
  unsigned total = 0;
  std::string whole;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if ((set >> i) & 1u) {
      whole += (total > 0 ? ", " : "") + std::string(CONDITIONS[i].name);
      ++total;
    }
  }
  const std::string got = out;
  if (whole.size() < size) {
    CHECK_TEXT(got, whole);
    return;
  }
  // Names that are the beginning of all of them, then the count of the rest.
  std::string want;
  unsigned given = 0;
  bool right = got == std::to_string(total) + " faults" || (got.empty() && size <= (std::to_string(total) + " faults").size());
  for (uint8_t i = 0; i < CONDITION_COUNT && !right; ++i) {
    if ((set >> i) & 1u) {
      want += (given > 0 ? ", " : "") + std::string(CONDITIONS[i].name);
      ++given;
      right = got == want + ", +" + std::to_string(total - given) + " more";
    }
  }
  if (!right) {
    printf("set %08lx in %zu: \"%s\"\n", (unsigned long)set, size, got.c_str());
  }
  CHECK(right);
}

static void testNamesInAnyRoom() {
  for (size_t size = 0; size <= CONDITION_NAMES_MAX + 8; ++size) {
    checkNames(0, size);
    checkNames(EVERY_CONDITION, size);
    for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
      checkNames(1ul << i, size);
      checkNames((1ul << i) | (1ul << ((i + 1) % CONDITION_COUNT)), size);
    }
    for (int n = 0; n < 30; ++n) {
      checkNames(((randomBelow(0x10000) << 16) | randomBelow(0x10000)) & EVERY_CONDITION, size);
    }
  }
  char named[200];
  nameConditions(EVERY_CONDITION, named, 60);
  CHECK_TEXT(named, "short circuit on LOAD, overload on LOAD, +16 more");
  nameConditions(3, named, 5);
  CHECK_TEXT(named, "");
  nameConditions(3, named, 9);
  CHECK_TEXT(named, "2 faults");

  // CONDITION_NAMES_MAX is the room for all of them at once, to the character: every set of them is
  // named whole in it, and in one less the last of all of them is counted.
  size_t lengths[32], room = 1;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    lengths[i] = strlen(CONDITIONS[i].name);
    room += lengths[i] + (i > 0 ? 2 : 0);
  }
  CHECK_NUM(CONDITION_NAMES_MAX, room);
  char all[CONDITION_NAMES_MAX + 1];
  int cut = 0;
  for (uint32_t set = 0; set <= EVERY_CONDITION; ++set) {
    size_t whole = 0;
    for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
      whole += ((set >> i) & 1u) != 0 ? lengths[i] + (whole > 0 ? 2 : 0) : 0;
    }
    all[CONDITION_NAMES_MAX] = '#';
    nameConditions(set, all, CONDITION_NAMES_MAX);
    cut += strlen(all) != whole || strchr(all, '+') != nullptr || all[CONDITION_NAMES_MAX] != '#' ? 1 : 0;
  }
  CHECK_NUM(cut, 0);
  nameConditions(EVERY_CONDITION, all, CONDITION_NAMES_MAX);
  CHECK(strlen(all) == CONDITION_NAMES_MAX - 1 && strstr(all, CONDITIONS[CONDITION_COUNT - 1].name) != nullptr);
  nameConditions(EVERY_CONDITION, all, CONDITION_NAMES_MAX - 1);
  CHECK(strstr(all, ", +1 more") == all + strlen(all) - 9 && strstr(all, CONDITIONS[CONDITION_COUNT - 1].name) == nullptr);
}

// ---------------------------------------------------------------------------------------------
// Which registers are read, and when
// ---------------------------------------------------------------------------------------------

struct FakeBus {
  std::map<uint16_t, uint16_t> words;
  std::set<uint16_t> refused;
  std::set<uint16_t> silent;                    // registers that never answer
  int missAt = -1;                              // the request that gets no answer, from 0
  std::map<int, std::map<uint16_t, uint16_t>> after;  // what changes after a request, by its number
  std::vector<uint16_t> asked;
  bool unanswered = false;                      // a request of this round got no answer
  int makes = -1;                               // the requests that it still makes; -1: every one
  int notMade = 0;                              // the calls for which it made none

  SolarManager::ExtraRead readExtra(uint16_t address, uint16_t *word) {
    if (makes == 0) {
      ++notMade;
      return SolarManager::EXTRA_READ_NOT_ASKED;  // as the reader, once its requests have taken their time
    }
    makes -= makes > 0 ? 1 : 0;
    const int number = (int)asked.size();
    asked.push_back(address);
    if (number == missAt || silent.count(address)) {
      unanswered = true;
      return SolarManager::EXTRA_READ_MISSED;
    }
    if (refused.count(address)) {
      return SolarManager::EXTRA_READ_REFUSED;
    }
    *word = words.count(address) ? words[address] : (uint16_t)0;
    if (after.count(number)) {
      for (const auto &change : after[number]) {
        words[change.first] = change.second;
      }
    }
    return SolarManager::EXTRA_READ_OK;
  }
  std::string takeAsked() {
    std::string text;
    char one[8];
    for (uint16_t address : asked) {
      snprintf(one, sizeof(one), "%s%02X", text.empty() ? "" : " ", (unsigned)address);
      text += one;
    }
    asked.clear();
    return text;
  }
};

// The registers of each group. Those of the faults and of the temperatures count one by one, and the
// group begins with another of them each time it comes round (`lap`).
static const std::vector<uint16_t> OF_GROUP[Rounds::GROUPS] = {{0x12, 0x1B, 0x23, 0x24}, {0x2F, 0x30, 0x31, 0x32}, {0x28, 0x29, 0x2A, 0x28, 0x29, 0x2A},
                                                               {0x0D, 0x0F, 0x10},       {0x17, 0x18, 0x17},       {0x1F, 0x20, 0x1F}};
static bool oneByOne(int group) { return group == 0 || group == 1 || group == 3; }
static uint16_t asksFor(int lap, int group, size_t place) {
  const std::vector<uint16_t> &all = OF_GROUP[group];
  return all[(place + (oneByOne(group) ? lap : 0)) % all.size()];
}
static std::string roundOf(int lap, int group) {
  std::string text = "1A 1C";
  char one[8];
  for (size_t i = 0; i < OF_GROUP[group].size(); ++i) {
    snprintf(one, sizeof(one), " %02X", (unsigned)asksFor(lap, group, i));
    text += one;
  }
  return text;
}

static Reads nothingRead() {
  Reads r;
  memset(&r, 0, sizeof(r));
  return r;
}
// Of a poll's reads, those of the first part: LOAD's state, and its cut-off, which at the controller's
// own warning is left to the second.
static bool cutoffIsLeft(const Reads &r) { return r.hasState && r.state == LOAD_STATE_LVD_WARNING; }
static Reads loadPart(const Reads &r) {
  Reads part = nothingRead();
  part.hasState = r.hasState;
  part.state = r.state;
  if (!cutoffIsLeft(r)) {
    part.hasCutoff = r.hasCutoff;
    part.cutoff = r.cutoff;
  }
  return part;
}
// And of the second.
static Reads groupPart(const Reads &r) {
  Reads part = r;
  part.hasState = false;
  part.state = 0;
  if (!cutoffIsLeft(r)) {
    part.hasCutoff = false;
    part.cutoff = 0;
  }
  return part;
}
// The reads after a poll, as the client makes them: LOAD's, and then the group whose turn it is,
// unless one of LOAD's got no answer. The two as one, after a look that each has only its own.
static Reads readRound(Rounds *rounds, FakeBus *bus) {
  bus->unanswered = false;
  const Reads load = rounds->readLoad(*bus);
  const Reads group = bus->unanswered ? nothingRead() : rounds->readGroup(*bus);
  Reads both = group;
  both.hasState = load.hasState;
  both.state = load.state;
  both.hasCutoff = load.hasCutoff || group.hasCutoff;
  both.cutoff = load.hasCutoff ? load.cutoff : group.cutoff;
  const Reads first = loadPart(both), second = groupPart(both);
  CHECK(memcmp(&load, &first, sizeof(load)) == 0);
  CHECK(memcmp(&group, &second, sizeof(group)) == 0);
  return both;
}

static void fill(FakeBus *bus) {
  bus->words = {{0x1A, 1},      {0x1C, 0x0E89}, {0x12, 0x0001}, {0x1B, 0x0002}, {0x23, 0x0001}, {0x24, 0x0021},
                {0x2F, 0x0101}, {0x30, 0x0042}, {0x31, 0x0002}, {0x32, 0x0004}, {0x28, 0x1700}, {0x29, 0x0B00},
                {0x2A, 0x1C00}, {0x0D, 0x0017}, {0x0F, 0xAAF6}, {0x10, 0x0080}, {0x17, 0x0001}, {0x18, 0x0203},
                {0x1F, 0x0000}, {0x20, 0xFFFF}};
}

static void testRounds() {
  FakeBus bus;
  fill(&bus);
  Rounds rounds;
  CHECK_TEXT(roundOf(0, 0), "1A 1C 12 1B 23 24");
  CHECK_TEXT(roundOf(3, 1), "1A 1C 32 2F 30 31");
  CHECK_TEXT(roundOf(4, 3), "1A 1C 0F 10 0D");
  CHECK_TEXT(roundOf(5, 2), "1A 1C 28 29 2A 28 29 2A");
  for (int turn = 0; turn < 300 * Rounds::GROUPS; ++turn) {
    const int group = turn % Rounds::GROUPS;
    const Reads r = readRound(&rounds, &bus);
    CHECK_TEXT(bus.takeAsked(), roundOf((turn / Rounds::GROUPS) % 256, group));
    CHECK(r.hasState && r.hasCutoff);
    CHECK_NUM(r.state, 1);
    CHECK_NUM(r.cutoff, 0x0E89);
    CHECK(r.hasSweep == (group == 2) && r.hasCharge == (group == 4) && r.hasLoad == (group == 5));
    CHECK(r.hasHeatsink == (group == 3) && r.hasAmbient == (group == 3) && r.hasRemote == (group == 3));
    CHECK_NUM(r.liveRead, group == 0 ? ALL_WORDS : 0);
    CHECK_NUM(r.dayRead, group == 1 ? ALL_WORDS : 0);
    if (group == 0) {
      CHECK_NUM(r.live.array, 0x0001);
      CHECK_NUM(r.live.load, 0x0002);
      CHECK_NUM(r.live.alarms, 0x00010021);
    }
    if (group == 1) {
      CHECK_NUM(r.day.array, 0x0101);
      CHECK_NUM(r.day.load, 0x0042);
      CHECK_NUM(r.day.alarms, 0x00020004);
    }
    if (r.hasSweep) {
      CHECK_NUM(r.vmp, 0x1700);
      CHECK_NUM(r.pmax, 0x0B00);
      CHECK_NUM(r.voc, 0x1C00);
    }
    if (group == 3) {
      CHECK_NUM(r.heatsink, 0x17);
      CHECK_NUM(r.ambient, 0xF6);  // the low byte alone
      CHECK_NUM(r.remote, 0x80);
    }
    if (r.hasCharge) {
      CHECK_NUM(r.chargeTenths, 0x00010203);
    }
    if (r.hasLoad) {
      CHECK_NUM(r.loadTenths, 0x0000FFFF);
    }
  }
}

// Whether all of a group was given.
static bool hasGroup(const Reads &r, int group) {
  const bool has[Rounds::GROUPS] = {r.liveRead == ALL_WORDS, r.dayRead == ALL_WORDS, r.hasSweep,
                                    r.hasHeatsink && r.hasAmbient && r.hasRemote, r.hasCharge, r.hasLoad};
  return has[group];
}

// A request without an answer is the last one of its poll, and the turn goes on all the same.
static void testRoundsStopAtAMiss() {
  for (int turns = 0; turns < 5 * Rounds::GROUPS; ++turns) {
    const int group = turns % Rounds::GROUPS;
    const std::string all = roundOf(turns / Rounds::GROUPS, group);
    const size_t count = (all.size() + 1) / 3;
    for (size_t miss = 0; miss < count; ++miss) {
      FakeBus bus;
      fill(&bus);
      Rounds rounds;
      for (int turn = 0; turn < turns; ++turn) {
        readRound(&rounds, &bus);
      }
      bus.asked.clear();
      bus.missAt = (int)miss;
      const Reads r = readRound(&rounds, &bus);
      CHECK_TEXT(bus.takeAsked(), all.substr(0, miss * 3 + 2));
      CHECK(r.hasState == (miss > 0) && r.hasCutoff == (miss > 1));
      CHECK(!hasGroup(r, group) && !r.hasSweep && !r.hasCharge && !r.hasLoad);
      // Next time: the same group where its turn had not come yet, the next one where it had.
      bus.missAt = -1;
      readRound(&rounds, &bus);
      const int next = miss < 2 ? turns : turns + 1;
      CHECK_TEXT(bus.takeAsked(), roundOf(next / Rounds::GROUPS, next % Rounds::GROUPS));
    }
  }
}

// A register that the controller refuses costs its own figure: that of the whole group where its
// registers count only together, and then the rest of them is not asked for.
static void testRoundsPassOverARefusal() {
  static const uint16_t ALL[] = {0x1A, 0x1C, 0x12, 0x1B, 0x23, 0x24, 0x2F, 0x30, 0x31, 0x32, 0x28,
                                 0x29, 0x2A, 0x0D, 0x0F, 0x10, 0x17, 0x18, 0x1F, 0x20};
  for (uint16_t refused : ALL) {
    FakeBus bus;
    fill(&bus);
    bus.refused.insert(refused);
    Rounds rounds;
    for (int group = 0; group < Rounds::GROUPS; ++group) {
      const Reads r = readRound(&rounds, &bus);
      const std::string asked = bus.takeAsked();
      char name[8];
      snprintf(name, sizeof(name), "%02X", (unsigned)refused);
      const std::string all = roundOf(0, group);
      const size_t at = refused == 0x1A || refused == 0x1C ? std::string::npos : all.find(name);
      CHECK_TEXT(asked, at == std::string::npos || oneByOne(group) ? all : all.substr(0, at + 2));
      CHECK(r.hasState == (refused != 0x1A) && r.hasCutoff == (refused != 0x1C));
      CHECK(hasGroup(r, group) == (at == std::string::npos));
    }
  }
}

// The words of faults and the temperatures count one by one: neither a register that is refused nor
// one that gets no answer takes away what another one gave. The two halves of the alarms count
// together.
static void testRoundsTakeWhatWasGiven() {
  for (int turns = 0; turns < 5 * Rounds::GROUPS; ++turns) {
    const int group = turns % Rounds::GROUPS, lap = turns / Rounds::GROUPS;
    const int count = (int)OF_GROUP[group].size();
    for (unsigned refused = 0; oneByOne(group) && refused < 1u << count; ++refused) {
      for (int miss = 0; miss <= count; ++miss) {
        FakeBus bus;
        fill(&bus);
        Rounds rounds;
        for (int turn = 0; turn < turns; ++turn) {
          readRound(&rounds, &bus);
        }
        bus.asked.clear();
        bus.missAt = miss < count ? 2 + miss : -1;
        bool given[4] = {false, false, false, false};
        for (int place = 0; place < count; ++place) {
          const uint16_t address = asksFor(lap, group, (size_t)place);
          const size_t i = std::find(OF_GROUP[group].begin(), OF_GROUP[group].end(), address) - OF_GROUP[group].begin();
          if (((refused >> i) & 1u) != 0) {
            bus.refused.insert(address);
          }
          given[i] = ((refused >> i) & 1u) == 0 && place < miss;
        }
        const Reads r = readRound(&rounds, &bus);
        CHECK_NUM(bus.asked.size(), miss < count ? 3 + miss : 2 + count);
        CHECK(!r.hasSweep && !r.hasCharge && !r.hasLoad);
        const uint8_t set = (uint8_t)((given[0] ? WORD_ARRAY : 0) | (given[1] ? WORD_LOAD : 0) | (given[2] && given[3] ? WORD_ALARMS : 0));
        CHECK_NUM(r.liveRead, group == 0 ? set : 0);
        CHECK_NUM(r.dayRead, group == 1 ? set : 0);
        CHECK(r.hasHeatsink == (group == 3 && given[0]) && r.hasAmbient == (group == 3 && given[1]) &&
              r.hasRemote == (group == 3 && given[2]));
        // A word that was not given is empty.
        const Words &got = group == 1 ? r.day : r.live;
        const Words want = only(group == 1 ? words(0x0101, 0x0042, 0x00020004) : words(0x0001, 0x0002, 0x00010021), group == 3 ? 0 : set);
        CHECK(got.array == want.array && got.load == want.load && got.alarms == want.alarms);
        CHECK(!any(group == 1 ? r.live : r.day));
        CHECK(!r.hasHeatsink || r.heatsink == 0x17);
        CHECK(!r.hasAmbient || r.ambient == 0xF6);
        CHECK(!r.hasRemote || r.remote == 0x80);
      }
    }
  }
}

// A register that never answers ends its round, but keeps nothing else from being read: LOAD's
// state or its cut-off, which come first, is left out of most rounds then.
static void testRoundsWithASilentRegister() {
  CHECK_NUM(Rounds::SILENT_ROUNDS, 3);
  struct Case {
    std::set<uint16_t> silent;
    const char *asked;
  };
  static const Case CASES[] = {
      {{0x1C}, "1A 1C|1A 1C|1A 1C|1A 12 1B 23 24|1A 2F 30 31 32|1A 28 29 2A 28 29 2A|1A 0D 0F 10|1A 17 18 17|"
               "1A 1C|1A 1F 20 1F|1A 1B 23 24 12|1A 30 31 32 2F|1A 28 29 2A 28 29 2A|1A 0F 10 0D|1A 1C|"},
      {{0x1A}, "1A|1A|1A|1C 12 1B 23 24|1C 2F 30 31 32|1C 28 29 2A 28 29 2A|1C 0D 0F 10|1C 17 18 17|"
               "1A|1C 1F 20 1F|1C 1B 23 24 12|1C 30 31 32 2F|1C 28 29 2A 28 29 2A|1C 0F 10 0D|1A|"},
      {{0x1A, 0x1C}, "1A|1A|1A|1C|1C|1C|12 1B 23 24|2F 30 31 32|1A|28 29 2A 28 29 2A|0D 0F 10|17 18 17|1C|1F 20 1F|1A|"},
  };
  for (const Case &c : CASES) {
    FakeBus bus;
    fill(&bus);
    bus.silent = c.silent;
    Rounds rounds;
    std::string asked;
    for (int round = 0; round < 15; ++round) {
      const Reads r = readRound(&rounds, &bus);
      asked += bus.takeAsked() + "|";
      CHECK(!r.hasState || !c.silent.count(0x1A));
      CHECK(!r.hasCutoff || !c.silent.count(0x1C));
    }
    CHECK_TEXT(asked, c.asked);
    // It answers again: read at its next turn, and in every round from then on.
    bus.silent.clear();
    for (int round = 0; round < 30; ++round) {
      const Reads r = readRound(&rounds, &bus);
      CHECK(round < Rounds::GROUPS || (r.hasState && r.hasCutoff));
    }
    bus.takeAsked();
  }

  // Whichever it is, every group that it is not in comes as often as its figures are to be used, and
  // so do the others of its own group, where they count one by one.
  static const uint16_t FIRST[] = {0x1A, 0x1C};
  std::vector<std::set<uint16_t>> all = {{0x1A, 0x1C}};
  for (uint16_t first : FIRST) {
    all.push_back({first});
  }
  for (const auto &group : OF_GROUP) {
    for (uint16_t address : group) {
      all.push_back({address});
      all.push_back({0x1A, 0x1C, address});
    }
  }
  for (const std::set<uint16_t> &silent : all) {
    FakeBus bus;
    fill(&bus);
    bus.silent = silent;
    Rounds rounds;
    int last[Rounds::GROUPS] = {0, 0, 0, 0, 0, 0};
    int lastGiven[9] = {0, 0, 0, 0, 0, 0, 0, 0, 0};
    for (int round = 1; round <= 300; ++round) {
      const Reads r = readRound(&rounds, &bus);
      for (int group = 0; group < Rounds::GROUPS; ++group) {
        bool lost = false;
        for (uint16_t address : OF_GROUP[group]) {
          lost = lost || silent.count(address) != 0;
        }
        CHECK(!lost || !hasGroup(r, group));
        last[group] = lost || hasGroup(r, group) ? round : last[group];
        CHECK(round - last[group] < FRESH_POLLS || round <= 2 * Rounds::SILENT_ROUNDS + FRESH_POLLS);
      }
      // The words of faults now and of the day, and the three temperatures.
      const bool given[9] = {(r.liveRead & WORD_ARRAY) != 0, (r.liveRead & WORD_LOAD) != 0, (r.liveRead & WORD_ALARMS) != 0,
                             (r.dayRead & WORD_ARRAY) != 0,  (r.dayRead & WORD_LOAD) != 0,  (r.dayRead & WORD_ALARMS) != 0,
                             r.hasHeatsink,                  r.hasAmbient,                  r.hasRemote};
      static const uint16_t FROM[9][2] = {{0x12, 0x12}, {0x1B, 0x1B}, {0x23, 0x24}, {0x2F, 0x2F}, {0x30, 0x30}, {0x31, 0x32},
                                          {0x0D, 0x0D}, {0x0F, 0x0F}, {0x10, 0x10}};
      for (int i = 0; i < 9; ++i) {
        const bool lost = silent.count(FROM[i][0]) != 0 || silent.count(FROM[i][1]) != 0;
        CHECK(!lost || !given[i]);
        lastGiven[i] = lost || given[i] ? round : lastGiven[i];
        CHECK(round - lastGiven[i] < FAULTS_FRESH_POLLS);
      }
    }
  }

  // One that answers now and then is asked for in every round: only three in a row cost it any. A
  // refusal is an answer.
  for (bool refusal : {false, true}) {
    for (uint16_t address : FIRST) {
      FakeBus bus;
      fill(&bus);
      Rounds rounds;
      for (int round = 0; round < 60; ++round) {
        bus.silent.clear();
        bus.refused.clear();
        if (round % 3 != 2) {
          bus.silent.insert(address);
        } else if (refusal) {
          bus.refused.insert(address);
        }
        readRound(&rounds, &bus);
        char name[8];
        snprintf(name, sizeof(name), "%02X", (unsigned)address);
        CHECK(bus.takeAsked().find(name) != std::string::npos);
      }
    }
  }
}

// A request that the reader does not make (SolarManager::EXTRA_READ_NOT_ASKED: the answers before it
// took all the time that the reads beside a poll have) ends the round as one without an answer does.
// But it says nothing of its register: it is no round without an answer, and a group of which nothing
// was asked for keeps its turn.
static void testRoundsWithRequestsNotMade() {
  // The reader makes `made` requests in each of `slow` rounds, after `before` whole ones, and then
  // every one again: all of them are asked for at once, and the group is the one whose turn it was.
  // A part of a round asks the reader for nothing more once it has made no request: of LOAD's two the
  // first part, and of the group the second.
  for (int made = 0; made <= 2; ++made) {
    for (int before = 0; before <= Rounds::GROUPS + 1; ++before) {
      for (int slow : {1, 2, 3, 4, 7, 20}) {
        FakeBus bus;
        fill(&bus);
        Rounds rounds;
        for (int round = 0; round < before; ++round) {
          readRound(&rounds, &bus);
        }
        bus.takeAsked();
        for (int round = 0; round < slow; ++round) {
          bus.makes = made;
          bus.notMade = 0;
          const Reads r = readRound(&rounds, &bus);
          CHECK_NUM(bus.notMade, made == 2 ? 1 : 2);
          CHECK_TEXT(bus.takeAsked(), made == 0 ? "" : made == 1 ? "1A" : "1A 1C");
          CHECK(r.hasState == (made >= 1) && r.hasCutoff == (made >= 2));
          CHECK(r.liveRead == 0 && r.dayRead == 0 && !r.hasSweep && !r.hasHeatsink && !r.hasAmbient && !r.hasRemote &&
                !r.hasCharge && !r.hasLoad);
        }
        bus.makes = -1;
        for (int round = 0; round < 2 * Rounds::GROUPS; ++round) {
          const int turn = before + round;
          const Reads r = readRound(&rounds, &bus);
          CHECK_TEXT(bus.takeAsked(), roundOf(turn / Rounds::GROUPS, turn % Rounds::GROUPS));
          CHECK(r.hasState && r.hasCutoff && hasGroup(r, turn % Rounds::GROUPS));
        }
      }
    }
  }
  // A group that was asked for one register or more had its turn, as after a request without an
  // answer: one that takes long does not keep the others from being read.
  for (int made = 3; made <= 8; ++made) {
    FakeBus bus;
    fill(&bus);
    Rounds rounds;
    for (int round = 0; round < 3 * Rounds::GROUPS; ++round) {
      bus.makes = made;
      bus.notMade = 0;
      const Reads r = readRound(&rounds, &bus);
      const std::string all = roundOf(round / Rounds::GROUPS, round % Rounds::GROUPS);
      CHECK_NUM(bus.notMade, all.size() <= (size_t)(3 * made - 1) ? 0 : 1);
      CHECK_TEXT(bus.takeAsked(), all.substr(0, std::min(all.size(), (size_t)(3 * made - 1))));
      CHECK(r.hasState && r.hasCutoff);
      CHECK(hasGroup(r, round % Rounds::GROUPS) == (all.size() <= (size_t)(3 * made - 1)));
    }
  }
  // A register that gives no answer where it is asked for: only those rounds count, three in a row
  // of them, whatever lies between. Here every other round has LOAD's state alone, and the cut-off is
  // silent: left out after its third request, for five rounds, in which the groups are read where
  // they are asked for.
  {
    FakeBus bus;
    fill(&bus);
    bus.silent.insert(0x1C);
    Rounds rounds;
    std::string asked;
    for (int round = 0; round < 12; ++round) {
      bus.makes = round % 2 == 1 ? 1 : -1;
      const Reads r = readRound(&rounds, &bus);
      asked += bus.takeAsked() + "|";
      CHECK(r.hasState && !r.hasCutoff);
    }
    CHECK_TEXT(asked, "1A 1C|1A|1A 1C|1A|1A 1C|1A|1A 12 1B 23 24|1A|1A 2F 30 31 32|1A|1A 1C|1A|");
  }
  // ... and one that answers is never left out for the rounds in which it was not asked for, however
  // many they are. (LOAD's state, of a reader that makes no request at all, and the cut-off.)
  for (int made = 0; made <= 1; ++made) {
    FakeBus bus;
    fill(&bus);
    Rounds rounds;
    for (int round = 0; round < 40; ++round) {
      bus.makes = round % 8 == 7 ? -1 : made;
      const Reads r = readRound(&rounds, &bus);
      const std::string all = roundOf(0, round / 8);
      CHECK_TEXT(bus.takeAsked(), round % 8 == 7 ? all : made == 0 ? "" : "1A");
      CHECK(r.hasCutoff == (round % 8 == 7));
    }
  }
  // At the controller's own warning the cut-off is left to the second part, and is not asked for
  // there: the same, and the group keeps its turn.
  for (int made = 1; made <= 2; ++made) {
    FakeBus bus;
    fill(&bus);
    bus.words[0x1A] = LOAD_STATE_LVD_WARNING;
    Rounds rounds;
    for (int round = 0; round < 10; ++round) {
      bus.makes = made;
      bus.notMade = 0;
      const Reads r = readRound(&rounds, &bus);
      CHECK_NUM(bus.notMade, 1);
      CHECK_TEXT(bus.takeAsked(), made == 1 ? "1A" : "1A 1C");
      CHECK(r.hasState && r.hasCutoff == (made == 2) && !hasGroup(r, 0));
    }
    bus.makes = -1;
    for (int round = 0; round < Rounds::GROUPS + 1; ++round) {
      const Reads r = readRound(&rounds, &bus);
      CHECK_TEXT(bus.takeAsked(), roundOf(round / Rounds::GROUPS, round % Rounds::GROUPS));
      CHECK(r.hasState && r.hasCutoff && hasGroup(r, round % Rounds::GROUPS));
    }
  }
}

// The controller's own warning goes out before anything else is asked for: LOAD's cut-off is then left
// to the second part, and comes before the group there.
static void testRoundsLeaveTheCutoff() {
  // What the two parts of a poll ask for, "<first>, <second>".
  const auto poll = [](Rounds *rounds, FakeBus *bus, Reads *load, Reads *group) {
    *load = rounds->readLoad(*bus);
    const std::string first = bus->takeAsked();
    *group = rounds->readGroup(*bus);
    return first + ", " + bus->takeAsked();
  };
  Reads load, group;
  {
    FakeBus bus;
    fill(&bus);
    Rounds rounds;
    for (uint8_t state = LOAD_STATE_START; state <= LOAD_STATE_DISCONNECT; ++state) {  // one for each group
      bus.words[0x1A] = state;
      const bool left = state == LOAD_STATE_LVD_WARNING;
      CHECK_TEXT(poll(&rounds, &bus, &load, &group), (left ? "1A, 1C " : "1A 1C, ") + roundOf(0, state).substr(6));
      CHECK(load.hasState && load.state == state && load.hasCutoff == !left);
      CHECK_NUM(load.cutoff, left ? 0 : 0x0E89);
      CHECK(!group.hasState && group.hasCutoff == left && hasGroup(group, state));
      CHECK_NUM(group.cutoff, left ? 0x0E89 : 0);
    }
  }
  // A cut-off that gets no answer there ends the round, and the group keeps its turn. After three such
  // rounds it is left out for a while, as in the first part, and the groups have theirs.
  {
    FakeBus bus;
    fill(&bus);
    bus.words[0x1A] = LOAD_STATE_LVD_WARNING;
    bus.silent.insert(0x1C);
    Rounds rounds;
    std::string asked;
    for (int round = 0; round < 10; ++round) {
      asked += poll(&rounds, &bus, &load, &group) + "|";
      CHECK(load.hasState && !load.hasCutoff && !group.hasCutoff);
    }
    CHECK_TEXT(asked, "1A, 1C|1A, 1C|1A, 1C|1A, 12 1B 23 24|1A, 2F 30 31 32|1A, 28 29 2A 28 29 2A|1A, 0D 0F 10|1A, 17 18 17|1A, 1C|1A, 1F 20 1F|");
  }
  // Refused, it costs nothing.
  {
    FakeBus bus;
    fill(&bus);
    bus.words[0x1A] = LOAD_STATE_LVD_WARNING;
    bus.refused.insert(0x1C);
    Rounds rounds;
    CHECK_TEXT(poll(&rounds, &bus, &load, &group), "1A, 1C 12 1B 23 24");
    CHECK(!group.hasCutoff && group.cutoff == 0 && hasGroup(group, 0));
  }
  // What one round left is not asked for twice in the next, whose state is another one, or none.
  for (bool refused : {false, true}) {
    FakeBus bus;
    fill(&bus);
    bus.words[0x1A] = LOAD_STATE_LVD_WARNING;
    Rounds rounds;
    rounds.readLoad(bus);
    CHECK_TEXT(bus.takeAsked(), "1A");
    bus.words[0x1A] = LOAD_STATE_ON;
    if (refused) {
      bus.refused.insert(0x1A);
    }
    CHECK_TEXT(poll(&rounds, &bus, &load, &group), "1A 1C, 12 1B 23 24");
  }
}

// What changes while its words are read is not taken: a sweep that comes in between, and a total
// whose low word runs over.
static void testRoundsHoldWhatBelongsTogether() {
  FakeBus bus;
  fill(&bus);
  Rounds rounds;
  readRound(&rounds, &bus);
  readRound(&rounds, &bus);
  bus.asked.clear();
  bus.after[2] = {{0x28, 0x1600}, {0x29, 0x0C00}, {0x2A, 0x1B00}};  // after the first of the three
  CHECK(!readRound(&rounds, &bus).hasSweep);
  readRound(&rounds, &bus);
  // So after any of the group's six requests, which are the round's third to eighth, whatever the new
  // sweep gave anew: its voltage, its power, the voltage without load, or some of them. A figure
  // that changes between its two reads tells of it. The others are the new sweep's both times,
  // or the old one's, and so the three that are taken are always those of one sweep.
  const auto sweepWith = [](int request, const std::map<uint16_t, uint16_t> &change) {
    FakeBus line;
    fill(&line);
    Rounds turns;
    readRound(&turns, &line);
    readRound(&turns, &line);
    line.asked.clear();
    line.after[request] = change;
    return readRound(&turns, &line);
  };
  static const uint16_t kOld[3] = {0x1700, 0x0B00, 0x1C00}, kNew[3] = {0x1600, 0x0C00, 0x1B00};
  int taken = 0, left = 0;
  for (int request = 2; request <= 7; ++request) {
    for (unsigned changed = 1; changed < 8; ++changed) {
      std::map<uint16_t, uint16_t> change;
      uint16_t sweepAfter[3], want[3];
      bool differs = false;
      for (int i = 0; i < 3; ++i) {
        const bool changes = ((changed >> i) & 1u) != 0;
        if (changes) {
          change[(uint16_t)(0x28 + i)] = kNew[i];
        }
        sweepAfter[i] = changes ? kNew[i] : kOld[i];
        // Its two reads are the round's requests 2 + i and 5 + i, from 0.
        differs = differs || (changes && request >= 2 + i && request < 5 + i);
        want[i] = changes && request < 2 + i ? kNew[i] : kOld[i];
      }
      const Reads r = sweepWith(request, change);
      CHECK(r.hasSweep == !differs);
      if (r.hasSweep) {
        const uint16_t got[3] = {r.vmp, r.pmax, r.voc};
        CHECK(memcmp(got, want, sizeof(got)) == 0);
        CHECK(memcmp(got, kOld, sizeof(got)) == 0 || memcmp(got, sweepAfter, sizeof(got)) == 0);
      }
      ++(r.hasSweep ? taken : left);
    }
    // A sweep that gave what the one before it gave is that one again.
    const Reads same = sweepWith(request, {{0x28, 0x1700}, {0x29, 0x0B00}, {0x2A, 0x1C00}});
    CHECK(same.hasSweep && same.vmp == 0x1700 && same.pmax == 0x0B00 && same.voc == 0x1C00);
  }
  // Taken where the new sweep changes none of the figures that were read once by then: all of them
  // after the last request, and before that those that are yet to be read, or were read twice.
  CHECK_NUM(taken, 15);
  CHECK_NUM(left, 27);
  bus.asked.clear();
  bus.after.clear();
  bus.words[0x17] = 0;
  bus.words[0x18] = 0xFFFF;
  bus.after[2] = {{0x17, 1}, {0x18, 0}};  // 65535 to 65536 after the high word: 0 would be read
  CHECK(!readRound(&rounds, &bus).hasCharge);
  bus.asked.clear();
  bus.after.clear();
  bus.words[0x1F] = 0;
  bus.words[0x20] = 0xFFFF;
  bus.after[3] = {{0x1F, 1}, {0x20, 0}};  // after the low word: 65535 was right, but who knows
  CHECK(!readRound(&rounds, &bus).hasLoad);
  // A state that the specification does not have is none.
  bus.after.clear();
  for (unsigned state = 0; state <= 0xFFFF; state = state < 16 ? state + 1 : state * 2 + 1) {
    bus.words[0x1A] = (uint16_t)state;
    const Reads r = readRound(&rounds, &bus);
    CHECK(r.hasState == (state <= 5));
    CHECK(r.hasCutoff);
    CHECK_NUM(r.state, state <= 5 ? state : 0);
  }
}

// ---------------------------------------------------------------------------------------------
// LOAD's cut-off
// ---------------------------------------------------------------------------------------------

static uint16_t rawVolts(float v) { return (uint16_t)lroundf(v * SS_SCALE_DIVISOR / SS_SCALE_VOLTAGE_12V); }
static uint16_t rawWatts(float w) { return (uint16_t)lroundf(w * SS_SCALE_DIVISOR / SS_SCALE_POWER_12V); }

// A client's watch, fed poll by poll, and what it tells.
struct Bench {
  Watch watch;
  uint32_t ms = 0;
  uint32_t stepMs = 60000UL;
  float amps = 0.08f;    // out of LOAD: what a TankAlarm takes
  Chemistry kind = CHEMISTRY_UNKNOWN;  // what the client's settings say of the battery
  bool sends = true;     // false: the notes cannot be made
  std::string told;

  void add(float battery, const Reads &r) {
    ms += stepMs;
    watch.addLoad(battery, amps, loadPart(r), kind, ms);
    tell();
    watch.addGroup(groupPart(r));
    tell();
  }
  void miss() {
    ms += stepMs;
    watch.missed();
    tell();
  }
  void tell() {
    for (int i = 0; sends && watch.owed() != EVENT_NONE; ++i) {
      CHECK(i < 2);  // of the cut-off and of the faults, one each
      if (i == 2) {
        return;
      }
      const Event event = watch.owed();
      told += EVENT_NAMES[event];
      told += ' ';
      watch.told(event);
    }
  }
  // LOAD's state and its cut-off, as after each poll (0: the register was not given).
  void poll(float battery, uint8_t state, float cutoff) {
    Reads r = nothingRead();
    r.hasState = true;
    r.state = state;
    r.hasCutoff = cutoff > 0.0f;
    r.cutoff = rawVolts(cutoff);
    add(battery, r);
  }
  void polls(int count, float battery, uint8_t state, float cutoff) {
    for (int i = 0; i < count; ++i) {
      poll(battery, state, cutoff);
    }
  }
  std::string take() {
    std::string text;
    text.swap(told);
    return text;
  }
};
// With polls a minute apart, so many of them in which the battery is clear of the cut-off, or LOAD is on
// again, are the hour that this has to last before it is told (CLEAR_SEC).
static const int LASTS = 61;

static const uint8_t ON = LOAD_STATE_ON;
static const uint8_t WARNING = LOAD_STATE_LVD_WARNING;
static const uint8_t OFF = LOAD_STATE_LVD;

static Reads liveFaults(uint16_t array, uint16_t load, uint32_t alarms) {
  Reads r = nothingRead();
  r.liveRead = ALL_WORDS;
  r.live = words(array, load, alarms);
  return r;
}
static Reads dayFaults(uint16_t array, uint16_t load, uint32_t alarms) {
  Reads r = nothingRead();
  r.dayRead = ALL_WORDS;
  r.day = words(array, load, alarms);
  return r;
}
// The note of an event as it leaves the client and reaches the server: through its JSON text.
static Alert sentAlert(Event event, const Watch &watch) {
  JsonDocument doc;
  writeAlert(event, watch, doc.to<JsonObject>());
  const std::string text = jsonOf(doc);
  JsonDocument arrived;
  CHECK(deserializeJson(arrived, text) == DeserializationError::Ok);
  Alert alert;
  CHECK(readAlert(arrived.as<JsonObjectConst>(), &alert));
  CHECK_NUM(alert.event, event);
  return alert;
}
// The daily report's block, and the day that begins with it.
static const char *const NOTHING = "{\"chg\":{}}";  // the block where nothing was read
static std::string blockOf(const Bench &b, bool linkUp = true) {
  Watch watch = b.watch;
  JsonDocument doc;
  watch.writeDay(doc.to<JsonObject>(), linkUp);
  return jsonOf(doc);
}
static std::string report(Bench *b, bool linkUp = true) {
  JsonDocument doc;
  b->watch.writeDay(doc.to<JsonObject>(), linkUp);
  b->watch.finishDay();
  return jsonOf(doc);
}

static void testNearByVoltage() {
  Bench b;
  b.polls(30, 12.60f, ON, 11.50f);
  b.polls(30, 11.72f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  CHECK_NUM(b.watch.cut(), CUT_NONE);
  CHECK(fabsf(b.watch.cutoffVolts() - 11.50f) < 0.003f);
  // One poll close to it, as when a pump starts: nothing. Two in a row: the warning, once.
  b.poll(11.60f, ON, 11.50f);
  b.poll(11.90f, ON, 11.50f);
  b.poll(11.60f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  b.poll(11.60f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  CHECK_NUM(b.watch.cut(), CUT_NEAR);
  b.polls(600, 11.55f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  // Over with an hour at half a volt above it, and not before.
  CHECK_NUM(CLEAR_SEC, 3600);
  b.polls(200, 11.98f, ON, 11.50f);
  b.polls(LASTS - 2, 12.02f, ON, 11.50f);
  b.poll(11.95f, ON, 11.50f);
  b.polls(LASTS - 1, 12.02f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  b.poll(12.02f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_clear ");
  CHECK_NUM(b.watch.cut(), CUT_NONE);
  // And it can begin again.
  b.polls(2, 11.60f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_near ");

  // The bounds, on the voltage that the register gives.
  const float cutoff = volts(rawVolts(11.50f));
  Bench edge;
  edge.polls(10, cutoff + 0.205f, ON, 11.50f);
  CHECK_TEXT(edge.take(), "");
  edge.polls(2, cutoff + 0.195f, ON, 11.50f);
  CHECK_TEXT(edge.take(), "load_cut_near ");
  edge.polls(100, cutoff + 0.495f, ON, 11.50f);
  CHECK_TEXT(edge.take(), "");
  edge.polls(LASTS, cutoff + 0.505f, ON, 11.50f);
  CHECK_TEXT(edge.take(), "load_cut_clear ");
}

// Polls that come fast: a warning needs NEAR_SEC between the first and the last of those that show the
// battery near, and all of them in between. So it does where one comes right after another, as a
// change of the settings makes it.
static void testNearByFastPolls() {
  CHECK_NUM(NEAR_SEC, 30);
  struct Case {
    uint32_t stepMs;
    int polls;  // as many that show it make a warning
  };
  for (const Case &c : {Case{5000, 7}, Case{7000, 6}, Case{15000, 3}, Case{29999, 3}, Case{30000, 2}, Case{60000, 2}, Case{3600000, 2}}) {
    for (uint32_t start : {0ul, 0xFFFFFFFFul - 12000ul}) {  // also over the wrap of millis()
      Bench b;
      b.stepMs = c.stepMs;
      b.ms = start - 3 * c.stepMs;
      b.polls(3, 12.6f, ON, 11.5f);
      for (int round = 0; round < 3; ++round) {
        b.polls(c.polls - 1, 11.6f, ON, 11.5f);
        CHECK_TEXT(b.take(), "");
        b.poll(11.9f, ON, 11.5f);  // a pump stops, and the count starts over
      }
      b.polls(c.polls - 1, 11.6f, ON, 11.5f);
      CHECK_TEXT(b.take(), "");
      b.poll(11.6f, ON, 11.5f);
      CHECK_TEXT(b.take(), "load_cut_near ");
    }
  }
  // Two at the same moment.
  Bench twice;
  twice.poll(12.6f, ON, 11.5f);
  twice.poll(11.6f, ON, 11.5f);
  twice.stepMs = 0;
  twice.polls(5, 11.6f, ON, 11.5f);
  CHECK_TEXT(twice.take(), "");
  CHECK_NUM(twice.watch.cut(), CUT_NONE);
  twice.stepMs = 60000UL;
  twice.poll(11.6f, ON, 11.5f);
  CHECK_TEXT(twice.take(), "load_cut_near ");
}

// The controller's own warning counts at once, whatever the voltages say.
static void testNearByState() {
  Bench b;
  b.poll(12.50f, ON, 11.50f);
  b.poll(11.75f, WARNING, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  b.polls(5, 11.75f, WARNING, 11.50f);
  // The warning taken back, with the battery not clear of it yet: still near.
  b.polls(100, 11.80f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  CHECK_NUM(b.watch.cut(), CUT_NEAR);
  b.polls(LASTS, 12.40f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_clear ");
  // A warning within the hour of being clear begins it anew.
  b.poll(11.75f, WARNING, 11.50f);
  b.polls(40, 12.40f, ON, 11.50f);
  b.poll(12.40f, WARNING, 11.50f);
  b.polls(LASTS - 1, 12.40f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  b.poll(12.40f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_clear ");

  // Without a cut-off to compare with, LOAD's state alone counts: on without a warning is clear of
  // it after the same hour, and no voltage says that it is near.
  Bench blind;
  blind.polls(50, 11.0f, ON, 0.0f);
  CHECK_TEXT(blind.take(), "");
  blind.poll(11.0f, WARNING, 0.0f);
  CHECK_TEXT(blind.take(), "load_cut_near ");
  blind.polls(LASTS - 1, 11.0f, ON, 0.0f);
  CHECK_TEXT(blind.take(), "");
  blind.poll(11.0f, ON, 0.0f);
  CHECK_TEXT(blind.take(), "load_cut_clear ");
}

static void testCutAndOnAgain() {
  Bench b;
  b.polls(3, 11.55f, ON, 11.50f);
  b.poll(11.45f, WARNING, 11.50f);
  b.polls(3, 11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_near load_cut ");
  CHECK_NUM(b.watch.cut(), CUT_OFF);
  b.polls(500, 12.30f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "");
  // On again: the watch knows it at once, and tells it once it has lasted an hour.
  b.poll(12.70f, ON, 11.50f);
  CHECK_NUM(b.watch.cut(), CUT_NONE);
  b.polls(LASTS - 2, 12.70f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  b.poll(12.70f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_on ");

  // A battery that is worn out, behind a panel in the sun: LOAD goes off with every cloud, and comes on
  // again after it. That is told once, and nothing more until LOAD has been on for an hour.
  for (int cloud = 0; cloud < 20; ++cloud) {
    b.polls(1 + cloud % 3, 11.30f, OFF, 11.50f);
    CHECK_TEXT(b.take(), cloud == 0 ? "load_cut " : "");
    b.polls(LASTS - 1 - 3 * (cloud % 7), 12.70f, ON, 11.50f);
    CHECK_TEXT(b.take(), "");
  }
  b.polls(LASTS, 12.70f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_on ");

  // On again while the battery is still low, by its voltage or by the controller's word: that is told
  // after the same hour, in place of "on again". LOAD that goes off after that is told at once.
  for (uint8_t low : {ON, WARNING}) {
    Bench again;
    again.polls(2, 11.60f, ON, 11.50f);
    again.poll(11.40f, OFF, 11.50f);
    CHECK_TEXT(again.take(), "load_cut_near load_cut ");
    again.polls(LASTS - 1, 11.60f, low, 11.50f);
    CHECK_TEXT(again.take(), "");
    CHECK_NUM(again.watch.cut(), CUT_NEAR);
    again.poll(11.60f, low, 11.50f);
    CHECK_TEXT(again.take(), "load_cut_near ");
    again.poll(11.40f, OFF, 11.50f);
    CHECK_TEXT(again.take(), "load_cut ");
  }

  // The hour goes by the time and not by the polls, over the wrap of millis() too, and begins at the
  // first poll that shows LOAD on: nobody saw how long before it that began, which matters where the
  // polls are far apart.
  for (uint32_t stepMs : {5000u, 60000u, 420000u, 3599999u, 3600000u, 14400000u}) {
    for (uint32_t start : {0u, 0xFFFFFFFFu - 1800000u}) {
      Bench t;
      t.stepMs = stepMs;
      t.ms = start;
      t.poll(11.40f, OFF, 11.50f);
      CHECK_TEXT(t.take(), "load_cut ");
      t.polls((int)((3600000u + stepMs - 1) / stepMs), 12.70f, ON, 11.50f);
      CHECK_TEXT(t.take(), "");
      t.poll(12.70f, ON, 11.50f);
      CHECK_TEXT(t.take(), "load_on ");
    }
  }
  // Up to three polls together that bring nothing, or that do not show LOAD's state, do not make it
  // longer. After more it starts over: nobody saw what LOAD did meanwhile.
  for (int gap = 0; gap <= 100; gap = gap < 8 ? gap + 1 : gap + 23) {
    for (int before : {0, 1, 30, 58}) {
      for (bool failed : {true, false}) {
        Bench t;
        t.poll(11.40f, OFF, 11.50f);
        CHECK_TEXT(t.take(), "load_cut ");
        t.polls(before, 12.70f, ON, 11.50f);
        for (int i = 0; i < gap; ++i) {
          if (failed) {
            t.miss();
          } else {
            t.add(12.70f, nothingRead());
          }
        }
        CHECK_TEXT(t.take(), "");
        int more = 0;
        while (t.take().empty() && more < 200) {
          t.poll(12.70f, ON, 11.50f);
          ++more;
        }
        CHECK_NUM(more, gap > 3 || before == 0 ? LASTS : std::max(LASTS - before - gap, 1));
      }
    }
  }

  // A cut that the client missed, all of it: the client was away, and finds LOAD on.
  Bench away;
  away.polls(2, 11.60f, ON, 11.50f);
  for (int i = 0; i < 1000; ++i) {
    away.miss();
  }
  CHECK_TEXT(away.take(), "load_cut_near ");
  away.polls(LASTS, 12.80f, ON, 11.50f);
  CHECK_TEXT(away.take(), "load_cut_clear ");

  // Found off at the client's start, before anything was seen to run from it: its return is told where
  // something draws from it by then, as what runs from it was off. Not where nothing does, nor later,
  // when something is connected.
  for (bool draws : {true, false}) {
    Bench found;
    found.amps = 0.0f;
    found.polls(5, 11.40f, OFF, 11.50f);
    CHECK_TEXT(found.take(), "");
    found.amps = draws ? 0.08f : 0.0f;
    found.poll(12.70f, ON, 11.50f);
    found.amps = 0.08f;
    found.polls(LASTS - 2, 12.70f, ON, 11.50f);
    CHECK_TEXT(found.take(), "");
    found.poll(12.70f, ON, 11.50f);
    CHECK_TEXT(found.take(), draws ? "load_on " : "");
    found.polls(100, 12.70f, ON, 11.50f);
    CHECK_TEXT(found.take(), "");
  }

  // LOAD off for another reason, by a command or for a fault, or a controller that starts up: no
  // cut, and no warning ends or begins by it.
  static const uint8_t OTHERS[] = {LOAD_STATE_START, LOAD_STATE_FAULT, LOAD_STATE_DISCONNECT};
  for (uint8_t other : OTHERS) {
    Bench o;
    o.polls(10, 11.52f, other, 11.50f);
    CHECK_TEXT(o.take(), "");
    o.poll(11.60f, ON, 11.50f);
    o.poll(11.60f, other, 11.50f);
    o.poll(11.60f, ON, 11.50f);
    CHECK_TEXT(o.take(), "");
    o.poll(11.60f, ON, 11.50f);
    CHECK_TEXT(o.take(), "load_cut_near ");
    o.polls(100, 12.80f, other, 11.50f);
    CHECK_TEXT(o.take(), "");
    CHECK_NUM(o.watch.cut(), CUT_NEAR);
    o.polls(40, 12.80f, ON, 11.50f);
    o.poll(12.80f, other, 11.50f);
    o.polls(LASTS - 1, 12.80f, ON, 11.50f);
    CHECK_TEXT(o.take(), "");
    o.poll(12.80f, ON, 11.50f);
    CHECK_TEXT(o.take(), "load_cut_clear ");
    // On again after a cut: off for another reason meanwhile, the hour begins anew.
    o.poll(11.40f, OFF, 11.50f);
    CHECK_TEXT(o.take(), "load_cut ");
    o.polls(40, 12.80f, ON, 11.50f);
    o.poll(12.80f, other, 11.50f);
    o.polls(LASTS - 1, 12.80f, ON, 11.50f);
    CHECK_TEXT(o.take(), "");
    o.poll(12.80f, ON, 11.50f);
    CHECK_TEXT(o.take(), "load_on ");
  }
}

// The daily report says how LOAD is, too. After one that has it on, in the hour before that is told, LOAD
// that goes off once more is told again: the server would show it on until the next report.
static void testCutAfterReport() {
  Bench b;
  b.poll(11.40f, OFF, 11.50f);
  b.polls(10, 12.70f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut ");
  CHECK_TEXT(report(&b), "{\"chg\":{\"ls\":1,\"lvd\":11.5}}");
  b.polls(10, 12.70f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  b.poll(11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "load_cut ");
  // Once for a report.
  b.polls(10, 12.70f, ON, 11.50f);
  b.poll(11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "");
  // One that has it off is no news to the server.
  CHECK_TEXT(report(&b), "{\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.5}}");
  b.polls(10, 11.40f, OFF, 11.50f);
  b.polls(10, 12.70f, ON, 11.50f);
  b.poll(11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "");
  // Nor is one that does not say how LOAD is: without a link, or where its state was not read for a
  // while. Nor is a day that ends without a report.
  for (int way = 0; way < 3; ++way) {
    b.polls(10, 12.70f, ON, 11.50f);
    if (way == 0) {
      CHECK_TEXT(report(&b, false), NOTHING);
    } else if (way == 1) {
      for (int i = 0; i < 12; ++i) {
        b.add(12.70f, nothingRead());
      }
      CHECK_TEXT(report(&b), "{\"chg\":{\"lvd\":11.5}}");
    } else {
      b.watch.finishDay();
    }
    b.poll(11.40f, OFF, 11.50f);
    CHECK_TEXT(b.take(), "");
  }
  // Nor is a report that had it on and went out without the charger's part, or not at all
  // (holdDayOver()): what it would have said was said to nobody, also for a later day that ends without
  // a report. The day's figures go on.
  for (int ends = 0; ends < 3; ++ends) {
    b.polls(10, 12.70f, ON, 11.50f);
    JsonDocument held;
    b.watch.writeDay(held.to<JsonObject>(), true);
    CHECK_TEXT(jsonOf(held), "{\"chg\":{\"ls\":1,\"lvd\":11.5}}");
    b.watch.holdDayOver();
    b.poll(11.40f, OFF, 11.50f);
    CHECK_TEXT(b.take(), "");
    b.polls(10, 12.70f, ON, 11.50f);
    if (ends == 0) {
      b.watch.finishDay();
    } else if (ends == 1) {
      CHECK_TEXT(report(&b, false), NOTHING);
    }
    b.poll(11.40f, OFF, 11.50f);
    CHECK_TEXT(b.take(), "");
  }
  // One that has it on by the controller's own warning is news, and not once more after the next day,
  // which ends without a report.
  b.poll(11.60f, WARNING, 11.50f);
  CHECK_TEXT(report(&b), "{\"chg\":{\"ls\":2,\"cut\":1,\"lvd\":11.5}}");
  b.poll(11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "load_cut ");
  b.polls(10, 12.70f, ON, 11.50f);
  b.watch.finishDay();
  b.poll(11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "");
  // One that has it off for another reason is none: then it did not come on again.
  b.poll(12.70f, LOAD_STATE_FAULT, 11.50f);
  report(&b);
  b.poll(11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "");
  // The hour runs on through a report, with nothing told before its end.
  for (float battery : {12.70f, 11.60f}) {
    b.polls(30, battery, ON, 11.50f);
    report(&b);
    b.polls(LASTS - 1 - 30, battery, ON, 11.50f);
    CHECK_TEXT(b.take(), "");
    b.poll(battery, ON, 11.50f);
    CHECK_TEXT(b.take(), battery > 12.0f ? "load_on " : "load_cut_near ");
    b.poll(11.40f, OFF, 11.50f);
    CHECK_TEXT(b.take(), "load_cut ");
  }
  // After it, a report changes nothing: neither for a LOAD that is on, nor for a battery that is near.
  b.polls(LASTS, 12.70f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_on ");
  report(&b);
  b.polls(2, 11.60f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  report(&b);
  b.polls(200, 11.60f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
}

// Nothing hangs on LOAD: no warning of it. The faults do not ask for a load.
static void testLoadNotUsed() {
  Bench b;
  b.amps = 0.04f;
  b.polls(5, 11.55f, ON, 11.50f);
  b.polls(5, 11.40f, OFF, 11.50f);
  b.amps = NAN;
  b.polls(5, 11.55f, ON, 11.50f);
  CHECK_TEXT(b.take(), "");
  CHECK_NUM(b.watch.cut(), CUT_NEAR);
  // It is told as soon as something does.
  b.amps = 0.05f;
  b.poll(11.55f, ON, 11.50f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  // Seen once, it is used, also when it takes nothing for a while: with LOAD off it cannot.
  b.amps = 0.0f;
  b.poll(11.40f, OFF, 11.50f);
  CHECK_TEXT(b.take(), "load_cut ");

  Bench f;
  f.amps = 0.0f;
  Reads r = nothingRead();
  r.liveRead = ALL_WORDS;
  r.live = words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0);
  f.add(12.6f, r);
  CHECK_TEXT(f.take(), "charger_fault ");
}

// A 24 V bank has twice the margins, and a lithium battery half of them: where the client's settings
// say that it is one, or where they do not tell and the cut-off is one of a lithium battery's. Where
// they say that it is a lead-acid one, the margins are that one's at any cut-off.
static void testMarginsByBank() {
  struct Case {
    float cutoff;
    Chemistry kind;
    float nearV, clearV;
  };
  static const Chemistry UNKNOWN = CHEMISTRY_UNKNOWN, LEAD = CHEMISTRY_LEAD_ACID, LITHIUM = CHEMISTRY_LITHIUM;
  static const Case CASES[] = {
      {11.5f, UNKNOWN, 0.2f, 0.5f},  {12.28f, UNKNOWN, 0.2f, 0.5f}, {12.32f, UNKNOWN, 0.1f, 0.25f}, {12.8f, UNKNOWN, 0.1f, 0.25f},
      {13.1f, UNKNOWN, 0.1f, 0.25f}, {11.5f, LITHIUM, 0.1f, 0.25f}, {13.1f, LITHIUM, 0.1f, 0.25f},  {23.0f, UNKNOWN, 0.4f, 1.0f},
      {24.56f, UNKNOWN, 0.4f, 1.0f}, {24.64f, UNKNOWN, 0.2f, 0.5f}, {26.2f, UNKNOWN, 0.2f, 0.5f},   {23.0f, LITHIUM, 0.2f, 0.5f},
      {26.2f, LITHIUM, 0.2f, 0.5f},  {11.5f, LEAD, 0.2f, 0.5f},     {12.28f, LEAD, 0.2f, 0.5f},     {12.32f, LEAD, 0.2f, 0.5f},
      {13.1f, LEAD, 0.2f, 0.5f},     {23.0f, LEAD, 0.4f, 1.0f},     {24.64f, LEAD, 0.4f, 1.0f},     {26.2f, LEAD, 0.4f, 1.0f}};
  for (const Case &c : CASES) {
    const float cutoff = volts(rawVolts(c.cutoff));
    Bench b;
    b.kind = c.kind;
    b.polls(10, cutoff + c.nearV + 0.01f, ON, c.cutoff);
    CHECK_TEXT(b.take(), "");
    b.polls(2, cutoff + c.nearV - 0.01f, ON, c.cutoff);
    CHECK_TEXT(b.take(), "load_cut_near ");
    b.polls(100, cutoff + c.clearV - 0.01f, ON, c.cutoff);
    CHECK_TEXT(b.take(), "");
    b.polls(LASTS, cutoff + c.clearV + 0.01f, ON, c.cutoff);
    CHECK_TEXT(b.take(), "load_cut_clear ");
  }
}

// A cut-off that cannot be one is not taken. One that was read counts until another one is.
static void testCutoffTaken() {
  Bench b;
  b.polls(5, 12.6f, ON, 5.0f);
  CHECK(b.watch.cutoffVolts() == 0.0f);
  b.polls(5, 12.6f, ON, 40.0f);
  CHECK(b.watch.cutoffVolts() == 0.0f);
  b.polls(5, 12.6f, ON, 23.0f);  // of a 24 V bank, with a battery of 12 V
  CHECK(b.watch.cutoffVolts() == 0.0f);
  b.polls(5, 25.6f, ON, 11.5f);  // and the other way round
  CHECK(b.watch.cutoffVolts() == 0.0f);
  struct Bound {
    float battery, cutoff;
    bool taken;
  };
  for (const Bound &c : {Bound{12.6f, 7.9f, false}, Bound{12.6f, 8.1f, true}, Bound{25.6f, 31.9f, true}, Bound{25.6f, 32.1f, false},
                         Bound{17.0f, 11.5f, true}, Bound{17.1f, 11.5f, false}, Bound{17.1f, 23.0f, true}}) {
    Bench one;
    one.poll(c.battery, ON, c.cutoff);
    CHECK((one.watch.cutoffVolts() > 0.0f) == c.taken);
  }
  // Nor does it take the place of the one before. The warning still comes by that one, and is not over
  // while the battery is as low as before, whatever the time.
  for (uint16_t none : {(uint16_t)0, (uint16_t)1, rawVolts(3.0f), rawVolts(7.9f), rawVolts(32.1f), rawVolts(40.0f), (uint16_t)0xFFFF,
                        rawVolts(23.0f)}) {
    const auto polls = [none](Bench *k, int count, float battery) {
      for (int i = 0; i < count; ++i) {
        Reads r = nothingRead();
        r.hasState = r.hasCutoff = true;
        r.state = ON;
        r.cutoff = none;
        k->add(battery, r);
        CHECK(fabsf(k->watch.cutoffVolts() - 11.5f) < 0.003f);
      }
    };
    Bench kept;
    kept.poll(12.6f, ON, 11.5f);
    polls(&kept, 5, 12.6f);
    polls(&kept, 2, 11.6f);
    CHECK_TEXT(kept.take(), "load_cut_near ");
    polls(&kept, 100, 11.9f);
    CHECK_TEXT(kept.take(), "");
    CHECK_NUM(kept.watch.cut(), CUT_NEAR);
    polls(&kept, LASTS - 1, 12.1f);
    CHECK_TEXT(kept.take(), "");
    polls(&kept, 1, 12.1f);
    CHECK_TEXT(kept.take(), "load_cut_clear ");
  }
  // The charger stops to give it. The warning still comes by the last one, and is not over while the
  // battery is as low as before, whatever the time.
  Bench silent;
  silent.poll(12.6f, ON, 11.5f);
  silent.polls(1000, 12.6f, ON, 0.0f);
  silent.polls(2, 11.6f, ON, 0.0f);
  CHECK_TEXT(silent.take(), "load_cut_near ");
  silent.polls(1000, 11.9f, ON, 0.0f);
  CHECK_TEXT(silent.take(), "");
  CHECK_NUM(silent.watch.cut(), CUT_NEAR);
  CHECK(fabsf(silent.watch.cutoffVolts() - 11.5f) < 0.003f);
  silent.polls(LASTS - 1, 12.1f, ON, 0.0f);
  CHECK_TEXT(silent.take(), "");
  silent.poll(12.1f, ON, 0.0f);
  CHECK_TEXT(silent.take(), "load_cut_clear ");

  // LOAD's state does grow old, while the polls fail or without that register. It is asked for at every
  // poll: up to GAP_POLLS of them that did not bring it leave it the present one, and after one more it
  // is not known, long before what a group brings is old (FRESH_POLLS).
  CHECK_NUM(FRESH_POLLS, 2 * 6);
  CHECK_NUM(GAP_POLLS, 3);
  for (bool failed : {true, false}) {
    Bench old;
    old.poll(12.6f, ON, 11.5f);
    for (int i = 0; i <= GAP_POLLS; ++i) {
      CHECK(old.watch.stateKnown());
      if (failed) {
        old.miss();
      } else {
        old.add(12.6f, nothingRead());
      }
    }
    CHECK(!old.watch.stateKnown());
    // The cut-off does not grow old, but after a poll that failed it does not stand until the next one
    // (testCutoffAfterAFailedPoll()).
    CHECK((old.watch.cutoffVolts() > 0.0f) == !failed);
    old.poll(12.6f, ON, 0.0f);
    CHECK(old.watch.stateKnown());
    CHECK(old.watch.cutoffVolts() > 0.0f);
  }
  CHECK(!Watch().stateKnown());
}

// A cut-off that was read stands only for a battery of its own bank, of 12 V or of 24 V: the
// controller can be put on the other one while the client goes on, and the cut-off is not read at
// every poll. Until it is read again the battery is neither near the one from before nor clear of it,
// and that one is not told as LOAD's cut-off. The controller's own word counts all the same.
static void testCutoffOfAnotherBank() {
  // From 24 V to 12 V: every voltage of the new battery is below the old cut-off, and two polls of a
  // battery that is well would be a warning.
  Bench down;
  down.poll(25.6f, ON, 23.0f);
  CHECK(fabsf(down.watch.cutoffVolts() - 23.0f) < 0.01f);
  CHECK_TEXT(blockOf(down), "{\"chg\":{\"ls\":1,\"lvd\":23}}");
  for (float battery : {12.6f, 14.4f, 11.6f, 16.9f, 17.0f}) {
    down.polls(5, battery, ON, 0.0f);
    CHECK_TEXT(down.take(), "");
    CHECK(down.watch.cutoffVolts() == 0.0f);
    CHECK_NUM(down.watch.cut(), CUT_NONE);
    CHECK_TEXT(blockOf(down), "{\"chg\":{\"ls\":1}}");
  }
  // Once the new bank's cut-off is read, the battery is held against that one.
  down.polls(5, 12.6f, ON, 11.5f);
  CHECK_TEXT(down.take(), "");
  CHECK(fabsf(down.watch.cutoffVolts() - 11.5f) < 0.003f);
  CHECK_TEXT(blockOf(down), "{\"chg\":{\"ls\":1,\"lvd\":11.5}}");
  down.poll(11.6f, ON, 0.0f);
  CHECK_TEXT(down.take(), "");
  down.poll(11.6f, ON, 0.0f);
  CHECK_TEXT(down.take(), "load_cut_near ");

  // From 12 V to 24 V while a warning stands: every voltage of the new battery is far above the old
  // cut-off, and an hour of polls would be the all-clear, also of a battery that is within the
  // margin of its own bank's cut-off.
  Bench up;
  up.poll(12.6f, ON, 11.5f);
  up.polls(2, 11.6f, ON, 0.0f);
  CHECK_TEXT(up.take(), "load_cut_near ");
  up.polls(LASTS + 5, 23.1f, ON, 0.0f);
  CHECK_TEXT(up.take(), "");
  CHECK_NUM(up.watch.cut(), CUT_NEAR);
  CHECK(up.watch.cutoffVolts() == 0.0f);
  CHECK_TEXT(blockOf(up), "{\"chg\":{\"ls\":1,\"cut\":1}}");
  // Its own cut-off is read: 0.1 V above that the warning stands, and an hour 1.1 V above it is over.
  up.polls(LASTS + 5, 23.1f, ON, 23.0f);
  CHECK_TEXT(up.take(), "");
  CHECK_NUM(up.watch.cut(), CUT_NEAR);
  up.polls(LASTS - 1, 24.1f, ON, 0.0f);
  CHECK_TEXT(up.take(), "");
  up.poll(24.1f, ON, 0.0f);
  CHECK_TEXT(up.take(), "load_cut_clear ");

  // The bank is that of the poll's own battery voltage, with the mark where a cut-off that a poll
  // reads is held against it (testCutoffTaken()). At a later poll of its own bank the cut-off stands
  // again: it is the last one that was read.
  struct Bound {
    float cutoff, battery;
    bool stands;
  };
  const float justOver = nextafterf(SOLAR_24V_SYSTEM_MIN_V, 100.0f);  // the least voltage of a 24 V bank
  CHECK_NUM(SOLAR_24V_SYSTEM_MIN_V, 17.0f);
  for (const Bound &c : {Bound{11.5f, 17.0f, true}, Bound{11.5f, justOver, false}, Bound{11.5f, 17.1f, false}, Bound{11.5f, 25.6f, false},
                         Bound{23.0f, 17.1f, true}, Bound{23.0f, justOver, true}, Bound{23.0f, 17.0f, false}, Bound{23.0f, 12.6f, false}}) {
    const float own = c.cutoff > 17.0f ? 25.6f : 12.6f;
    Bench one;
    one.poll(own, ON, c.cutoff);
    CHECK(fabsf(one.watch.cutoffVolts() - c.cutoff) < 0.01f);
    one.poll(c.battery, ON, 0.0f);
    CHECK(fabsf(one.watch.cutoffVolts() - (c.stands ? c.cutoff : 0.0f)) < 0.01f);
    one.poll(own, ON, 0.0f);
    CHECK(fabsf(one.watch.cutoffVolts() - c.cutoff) < 0.01f);
    CHECK_TEXT(one.take(), "");
    // For its own bank's battery at another current it does not stand either (testCutoffWithItsCurrent()).
    one.amps += 1.5f;
    one.poll(own, ON, 0.0f);
    CHECK(one.watch.cutoffVolts() == 0.0f);
  }

  // A poll's own reading is held against its battery as well: where the controller gives the old
  // bank's cut-off still, at a battery that reads as the other bank's, no cut-off stands. LOAD's own
  // state is the word then, and its note names no cut-off.
  Bench low;
  low.poll(25.6f, ON, 23.0f);
  low.polls(5, 16.9f, ON, 23.5f);
  CHECK(low.watch.cutoffVolts() == 0.0f);
  CHECK_TEXT(low.take(), "");
  low.sends = false;
  low.poll(16.9f, WARNING, 23.5f);
  CHECK_NUM(low.watch.owed(), EVENT_NEAR);
  CHECK(sentAlert(EVENT_NEAR, low.watch).cutoffVolts == 0.0f);
  CHECK(fabsf(sentAlert(EVENT_NEAR, low.watch).batteryVolts - 16.9f) < 0.01f);
  low.poll(16.9f, OFF, 23.5f);
  CHECK_NUM(low.watch.owed(), EVENT_CUT);
  CHECK(sentAlert(EVENT_CUT, low.watch).cutoffVolts == 0.0f);
}

// The cut-off can move with the current that LOAD gives. One that an earlier poll read stands for
// about the current that it was read with, and for no other: the battery is then neither near it nor
// clear of it, and it is not told as LOAD's cut-off. The controller's own word counts all the same.
static void testCutoffWithItsCurrent() {
  struct Case {
    float amps;
    bool stands;
  };
  for (const Case &c : {Case{3.0f, true}, Case{4.0f, true}, Case{4.01f, false}, Case{2.0f, true}, Case{1.99f, false}, Case{0.0f, false},
                        Case{NAN, false}}) {
    Bench b;
    b.amps = 3.0f;
    b.poll(12.6f, ON, 11.5f);
    b.amps = c.amps;
    b.polls(5, 11.6f, ON, 0.0f);
    CHECK_TEXT(b.take(), c.stands ? "load_cut_near " : "");
    CHECK_NUM(b.watch.cut(), c.stands ? CUT_NEAR : CUT_NONE);
    CHECK((b.watch.cutoffVolts() > 0.0f) == c.stands);
    CHECK_TEXT(blockOf(b), c.stands ? "{\"chg\":{\"ls\":1,\"cut\":1,\"lvd\":11.5}}" : "{\"chg\":{\"ls\":1}}");
    b.poll(11.6f, WARNING, 0.0f);
    CHECK_TEXT(b.take(), c.stands ? "" : "load_cut_near ");
    JsonDocument note;
    writeAlert(EVENT_NEAR, b.watch, note.to<JsonObject>());
    CHECK_TEXT(jsonOf(note), c.stands ? "{\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.6}" : "{\"alert\":\"load_cut_near\",\"bv\":11.6}");
    // Clear of it by the voltage only where that can be told.
    b.polls(100, 12.6f, ON, 0.0f);
    CHECK_TEXT(b.take(), c.stands ? "load_cut_clear " : "");
    if (!c.stands) {
      b.amps = 3.0f;
      b.polls(LASTS - 1, 12.6f, ON, 0.0f);
      CHECK_TEXT(b.take(), "");
      b.poll(12.6f, ON, 0.0f);
      CHECK_TEXT(b.take(), "load_cut_clear ");
    }
    // LOAD off at it, and on again, are the controller's word.
    b.amps = c.amps;
    b.poll(11.4f, OFF, 0.0f);
    b.polls(LASTS - 1, 12.7f, ON, 0.0f);
    CHECK_TEXT(b.take(), "load_cut ");
    b.poll(12.7f, ON, 0.0f);
    CHECK_TEXT(b.take(), "load_on ");
  }

  // One that the poll itself read counts whatever the current is, also where the poll did not read
  // that: it then stands for no other poll.
  Bench now;
  now.poll(12.6f, ON, 11.5f);
  now.amps = 9.0f;
  now.poll(11.6f, ON, 11.5f);
  now.amps = 4.0f;
  now.poll(11.6f, ON, 11.5f);
  CHECK_TEXT(now.take(), "load_cut_near ");
  now.amps = NAN;
  now.poll(11.6f, ON, 11.5f);
  CHECK(now.watch.cutoffVolts() > 0.0f);
  for (float amps : {NAN, 0.0f, 0.08f, 4.0f}) {
    now.amps = amps;
    now.poll(11.6f, ON, 0.0f);
    CHECK(now.watch.cutoffVolts() == 0.0f);
  }
  // Without a cut-off at all, LOAD's state alone counts, whatever the current.
  Bench none;
  none.amps = 5.0f;
  none.poll(11.6f, WARNING, 0.0f);
  none.polls(LASTS, 11.6f, ON, 0.0f);
  CHECK_TEXT(none.take(), "load_cut_near load_cut_clear ");

  // A controller that lowers it by 0.2 V for an ampere, and gives it now and then: what the battery's
  // voltage decides is right by the cut-off that is in effect, to what 1 A changes about it.
  unsigned long nears = 0, clears = 0;
  for (int walk = 0; walk < 3000; ++walk) {
    Bench b;
    b.stepMs = 5 * 60000UL;
    float battery = 11.0f + 0.01f * (float)randomBelow(150);
    for (int poll = 0; poll < 200; ++poll) {
      battery += ((float)randomBelow(21) - 10.0f) * 0.01f;
      battery = battery < 10.6f ? 10.6f : battery > 12.6f ? 12.6f : battery;
      b.amps = randomBelow(4) == 0 ? 0.1f * (float)(1 + randomBelow(50)) : b.amps;  // never without one: LOAD is in use
      const float cutoff = 11.5f - 0.2f * b.amps;
      if (battery < cutoff) {
        continue;  // here the controller warns, and switches LOAD off
      }
      b.poll(battery, ON, randomBelow(5) == 0 ? cutoff : 0.0f);
      const std::string told = b.take();
      CHECK(told.empty() || told == "load_cut_near " || told == "load_cut_clear ");
      CHECK(told != "load_cut_near " || battery - cutoff < 0.2f + 0.2f + 0.01f);
      CHECK(told != "load_cut_clear " || battery - cutoff > 0.5f - 0.2f - 0.01f);
      nears += told == "load_cut_near " ? 1 : 0;
      clears += told == "load_cut_clear " ? 1 : 0;
    }
  }
  CHECK(nears > 1000 && clears > 500);
  if (nears <= 1000 || clears <= 500) {
    printf("moving cut-off: %lu near, %lu clear\n", nears, clears);
  }
}

// A poll that failed, or after which nothing more was read, has no current of LOAD's: the cut-off that
// was read before stands no more, and a daily report in between names none. The next poll shows whether
// it stands, by its current, or reads another. An alarm has the cut-off of the poll that showed it.
static void testCutoffAfterAFailedPoll() {
  struct Case {
    float amps;    // of the poll after the failed ones
    float cutoff;  // what that poll reads of it, 0: nothing
    float stands;  // the cut-off after it, 0: none
  };
  for (const Case &c : {Case{3.0f, 0.0f, 11.5f}, Case{4.0f, 0.0f, 11.5f}, Case{4.01f, 0.0f, 0.0f}, Case{NAN, 0.0f, 0.0f}, Case{9.0f, 11.3f, 11.3f},
                        Case{NAN, 11.3f, 11.3f}}) {
    for (int failed = 0; failed <= GAP_POLLS + 2; ++failed) {
      Bench b;
      b.amps = 3.0f;
      b.polls(2, 12.6f, ON, 11.5f);
      CHECK(fabsf(b.watch.cutoffVolts() - 11.5f) < 0.003f);
      CHECK_TEXT(blockOf(b), "{\"chg\":{\"ls\":1,\"lvd\":11.5}}");
      for (int i = 1; i <= failed; ++i) {
        b.miss();
        CHECK(b.watch.cutoffVolts() == 0.0f);
        CHECK_TEXT(blockOf(b), i <= GAP_POLLS ? "{\"chg\":{\"ls\":1}}" : NOTHING);
        CHECK_TEXT(blockOf(b, false), NOTHING);
      }
      b.amps = c.amps;
      b.poll(12.6f, ON, c.cutoff);
      CHECK(fabsf(b.watch.cutoffVolts() - c.stands) < 0.003f);
      char with[48];
      snprintf(with, sizeof(with), "{\"chg\":{\"ls\":1,\"lvd\":%.1f}}", (double)c.stands);
      CHECK_TEXT(blockOf(b), c.stands > 0.0f ? with : "{\"chg\":{\"ls\":1}}");
      CHECK_TEXT(b.take(), "");
    }
  }
  // A warning that waits for its second poll is not put off by one that failed in between, and its
  // note has the cut-off though a poll failed since.
  Bench b;
  b.poll(12.6f, ON, 11.5f);
  b.poll(11.6f, ON, 11.5f);
  b.miss();
  CHECK_TEXT(b.take(), "");
  b.sends = false;
  b.poll(11.6f, ON, 0.0f);
  CHECK_NUM(b.watch.owed(), EVENT_NEAR);
  b.miss();
  CHECK(b.watch.cutoffVolts() == 0.0f);
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ls\":1,\"cut\":1}}");
  JsonDocument note;
  writeAlert(EVENT_NEAR, b.watch, note.to<JsonObject>());
  CHECK_TEXT(jsonOf(note), "{\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.6}");
}

// Polls that do not show how the battery stands to the cut-off, because they failed, or did not get
// LOAD's state, or have a cut-off that does not stand: a few together change nothing about "in a row"
// and "kept", and after more both start over.
static void testGaps() {
  CHECK_NUM(GAP_POLLS, 3);
  for (int kind = 0; kind < 3; ++kind) {
    const auto blind = [kind](Bench *b, int polls, float battery) {
      for (int i = 0; i < polls; ++i) {
        if (kind == 0) {
          b->miss();
        } else if (kind == 1) {
          Reads r = nothingRead();
          r.hasCutoff = true;
          r.cutoff = rawVolts(11.5f);
          b->add(battery, r);
        } else {
          const float amps = b->amps;
          b->amps = 5.0f;
          b->poll(battery, ON, 0.0f);
          b->amps = amps;
        }
      }
    };
    for (int gap = 0; gap <= 262; gap += gap == 20 ? 230 : 1) {
      const bool over = gap > 3;
      Bench n;
      n.poll(11.6f, ON, 11.5f);
      blind(&n, gap, 11.6f);
      CHECK_TEXT(n.take(), "");  // they say nothing by themselves, whatever the battery reads
      n.poll(11.6f, ON, 11.5f);
      CHECK_TEXT(n.take(), over ? "" : "load_cut_near ");
      n.poll(11.6f, ON, 11.5f);
      CHECK_TEXT(n.take(), over ? "load_cut_near " : "");

      // An hour clear of it, with the gap after the first ten minutes.
      blind(&n, gap, 12.6f);
      n.polls(10, 12.6f, ON, 11.5f);
      blind(&n, gap, 12.6f);
      CHECK_TEXT(n.take(), "");
      int more = 0;
      while (n.told.empty() && more < 100) {
        n.poll(12.6f, ON, 11.5f);
        ++more;
      }
      CHECK_TEXT(n.take(), "load_cut_clear ");
      CHECK_NUM(more, over ? LASTS : LASTS - 10 - gap);
    }

    // A poor line, which loses three of every four: the same hour, up to the next poll.
    Bench poor;
    poor.polls(2, 11.6f, ON, 11.5f);
    CHECK_TEXT(poor.take(), "load_cut_near ");
    for (int minute = 0; minute <= 60; minute += 4) {
      CHECK_TEXT(poor.take(), "");
      poor.poll(12.6f, ON, 11.5f);
      blind(&poor, 3, 12.6f);
    }
    CHECK_TEXT(poor.take(), "load_cut_clear ");
  }
}

// The hour of being clear runs on through the wrap of a 32-bit millis(), and a slow client's polls make
// it longer, not shorter.
static void testClearTime() {
  Bench b;
  b.ms = 0xFFFFFFFFul - 20ul * 60000ul;
  b.polls(2, 11.6f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  b.polls(LASTS - 1, 12.6f, ON, 11.5f);
  CHECK_TEXT(b.take(), "");
  b.poll(12.6f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_cut_clear ");

  Bench slow;
  slow.stepMs = 25ul * 60000ul;
  slow.polls(2, 11.6f, ON, 11.5f);
  slow.polls(3, 12.6f, ON, 11.5f);
  CHECK_TEXT(slow.take(), "load_cut_near ");
  slow.poll(12.6f, ON, 11.5f);
  CHECK_TEXT(slow.take(), "load_cut_clear ");
}

// The two parts of a poll's reads are taken one after the other: LOAD's alarm is owed before the group
// is read, and neither part takes what belongs to the other.
static void testTwoParts() {
  Reads all = nothingRead();
  all.hasState = all.hasCutoff = all.hasSweep = all.hasHeatsink = all.hasAmbient = all.hasRemote = all.hasCharge = all.hasLoad = true;
  all.state = OFF;
  all.cutoff = rawVolts(11.5f);
  all.liveRead = all.dayRead = ALL_WORDS;
  all.live = all.day = words(0, SS_LOAD_FAULT_OVERCURRENT, 0);
  all.heatsink = all.ambient = all.remote = 9;
  all.chargeTenths = 80;
  all.loadTenths = 70;
  Bench load;
  load.watch.addLoad(11.4f, 0.08f, all, CHEMISTRY_UNKNOWN, 0);
  CHECK_TEXT(blockOf(load), "{\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.5}}");
  CHECK_NUM(load.watch.owed(), EVENT_CUT);
  load.watch.told(EVENT_CUT);
  CHECK_NUM(load.watch.owed(), EVENT_NONE);
  load.watch.addGroup(groupPart(all));
  CHECK_NUM(load.watch.owed(), EVENT_FAULT);
  const std::string head = "{\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":[0,2,0]", tail = ",\"ta\":[9,9],\"th\":9,\"tb\":[9,9]}}";
  CHECK_TEXT(blockOf(load), head + tail);
  Bench group;
  group.watch.addGroup(groupPart(all));
  CHECK_NUM(group.watch.owed(), EVENT_FAULT);
  CHECK_TEXT(blockOf(group), "{\"chg\":{\"flt\":[0,2,0]" + tail);
  // The totals two hours later: of the second part too.
  all.chargeTenths = 95;
  all.loadTenths = 73;
  load.watch.addLoad(11.4f, 0.08f, all, CHEMISTRY_UNKNOWN, 7200000UL);
  CHECK_TEXT(blockOf(load), head + tail);
  load.watch.addGroup(groupPart(all));
  CHECK_TEXT(blockOf(load), head + ",\"ai\":15,\"aih\":2,\"ao\":3,\"aoh\":2" + tail);
}

// The controller's own warning is owed before its cut-off is read, with the one that an earlier poll
// read where that stands, and else without one. What the second part then brings is of this poll too:
// for a note that is lost, for the daily report and for the polls after it.
static void testWarningBeforeItsCutoff() {
  struct Case {
    float before, beforeAmps;  // the cut-off that the poll before it read, and LOAD's current then
    const char *first;         // the note before the second part, ...
    float then;                // the cut-off that this one gives (0: none)
    const char *second;        // ... and the one after it
    bool clears;               // whether an hour at 12.05 V is clear of it
  };
  static const char *const WITHOUT = "{\"alert\":\"load_cut_near\",\"bv\":11.7}";
  static const char *const OLD = "{\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.7}";
  static const char *const NEW = "{\"alert\":\"load_cut_near\",\"lvd\":11.6,\"bv\":11.7}";
  static const Case CASES[] = {
      {0.0f, 2.0f, WITHOUT, 11.6f, NEW, false},   {0.0f, 2.0f, WITHOUT, 0.0f, WITHOUT, true},   {11.5f, 2.0f, OLD, 11.6f, NEW, false},
      {11.5f, 2.0f, OLD, 0.0f, OLD, true},        {11.5f, 5.0f, WITHOUT, 11.6f, NEW, false},    {11.5f, 5.0f, WITHOUT, 0.0f, WITHOUT, false},
      {11.5f, 2.0f, OLD, 3.0f, OLD, true},        {11.5f, 2.0f, OLD, 23.0f, OLD, true},
  };
  for (const Case &c : CASES) {
    Bench b;
    b.sends = false;
    b.amps = c.beforeAmps;
    b.poll(12.6f, ON, c.before);
    b.amps = 2.0f;
    Reads warning = nothingRead(), rest = nothingRead();
    warning.hasState = true;
    warning.state = WARNING;
    rest.hasCutoff = c.then > 0.0f;
    rest.cutoff = rawVolts(c.then);
    b.watch.addLoad(11.7f, b.amps, warning, CHEMISTRY_UNKNOWN, 120000UL);
    const auto note = [&b]() {
      CHECK_NUM(b.watch.owed(), EVENT_NEAR);
      JsonDocument doc;
      writeAlert(EVENT_NEAR, b.watch, doc.to<JsonObject>());
      CHECK_NUM(b.watch.sightOf(EVENT_NEAR).ms, 120000);
      return jsonOf(doc);
    };
    CHECK_TEXT(note(), c.first);
    b.watch.addGroup(rest);
    CHECK_TEXT(note(), c.second);
    CHECK((b.watch.cutoffVolts() > 0.0f) == (strcmp(c.second, WITHOUT) != 0));
    // The next polls go by it.
    b.watch.told(EVENT_NEAR);
    b.sends = true;
    b.polls(LASTS, 12.05f, ON, 0.0f);
    CHECK_TEXT(b.take(), c.clears ? "load_cut_clear " : "");
  }
}

// The last poll that showed what an event says, as "<seconds> <battery> <cut-off>".
static std::string sightOf(const Bench &b, Event event) {
  const Watch::Sight &sight = b.watch.sightOf(event);
  char text[48];
  snprintf(text, sizeof(text), "%u %.2f %.2f", (unsigned)(sight.ms / 1000u), (double)sight.batteryVolts, (double)sight.cutoffVolts);
  return text;
}
// The daily report says how LOAD is where one of the last polls read that, and nothing of it after
// more than GAP_POLLS that did not: the server takes what a report says for how LOAD is at the report's
// time. The alarms go on by the state that was read last, and so does the rest of the block.
static void testStateInTheReport() {
  for (const uint8_t state : {ON, WARNING, OFF}) {
    for (bool failed : {true, false}) {
      Bench b;
      b.sends = false;
      b.polls(2, state == ON ? 12.6f : 11.55f, state, 11.5f);
      const Event owed = state == OFF ? EVENT_CUT : state == WARNING ? EVENT_NEAR : EVENT_NONE;
      const std::string stateAlone = std::string("{\"chg\":{\"ls\":") + std::to_string(state) +
                                     (state == OFF ? ",\"cut\":2" : state == WARNING ? ",\"cut\":1" : "");
      const std::string with = stateAlone + ",\"lvd\":11.5}}";
      const std::string sight = sightOf(b, owed);
      for (int without = 0; without <= 2 * FRESH_POLLS; ++without) {
        // The cut-off stands by LOAD's current, which a poll that failed does not have.
        const bool stands = without == 0 || !failed;
        CHECK_TEXT(blockOf(b), without <= GAP_POLLS ? (stands ? with : stateAlone + "}}") : stands ? "{\"chg\":{\"lvd\":11.5}}" : NOTHING);
        CHECK_NUM(b.watch.state(), state);
        CHECK_NUM(b.watch.cut(), state == OFF ? CUT_OFF : state == WARNING ? CUT_NEAR : CUT_NONE);
        CHECK_NUM(b.watch.owed(), owed);
        CHECK_TEXT(sightOf(b, owed), sight);
        if (failed) {
          b.miss();
        } else {
          b.add(state == ON ? 12.6f : 11.55f, nothingRead());
        }
      }
      // The next poll that reads it has it in the report again.
      b.poll(state == ON ? 12.6f : 11.55f, state, 11.5f);
      CHECK_TEXT(blockOf(b), with);
    }
  }
  // A report that does not say that LOAD is on leaves what was told of it: LOAD that went off, came
  // on and goes off once more is news only after a report that had it on (testCutAfterReport()).
  for (const int without : {(int)GAP_POLLS, GAP_POLLS + 1}) {
    Bench b;
    b.poll(12.6f, ON, 11.5f);
    b.poll(11.4f, OFF, 11.5f);
    CHECK_TEXT(b.take(), "load_cut ");
    b.poll(12.2f, ON, 11.5f);
    for (int i = 0; i < without; ++i) {
      b.add(12.2f, nothingRead());
    }
    const bool said = without <= GAP_POLLS;
    CHECK_TEXT(report(&b), said ? "{\"chg\":{\"ls\":1,\"lvd\":11.5}}" : "{\"chg\":{\"lvd\":11.5}}");
    b.poll(11.4f, OFF, 11.5f);
    CHECK_TEXT(b.take(), said ? "load_cut " : "");
  }
}

// An event goes by the last poll that showed it: a note that goes out late says when that was, and how
// the battery stood, whatever came since, or did not.
static void testSights() {
  Bench b;
  b.sends = false;
  b.poll(12.00f, ON, 11.5f);
  b.poll(11.60f, ON, 11.5f);
  CHECK_TEXT(sightOf(b, EVENT_CLEAR), "60 12.00 11.50");  // the first poll near it: it may be over at the next
  b.poll(11.58f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_NEAR);
  CHECK_TEXT(sightOf(b, EVENT_NEAR), "180 11.58 11.50");
  // No word of it: a poll that failed, one that did not get LOAD's state, and one whose cut-off is of
  // another current.
  b.miss();
  b.add(11.55f, nothingRead());
  b.amps = 3.0f;
  b.poll(11.50f, ON, 0.0f);
  b.amps = 0.08f;
  CHECK_NUM(b.watch.owed(), EVENT_NEAR);
  CHECK_TEXT(sightOf(b, EVENT_NEAR), "180 11.58 11.50");
  // Shown again, also by the cut-off that was read before.
  b.poll(11.70f, ON, 0.0f);
  CHECK_TEXT(sightOf(b, EVENT_NEAR), "420 11.70 11.50");
  b.poll(12.10f, ON, 11.6f);  // on its way to be clear
  CHECK_TEXT(sightOf(b, EVENT_NEAR), "420 11.70 11.50");
  b.poll(11.80f, ON, 11.6f);
  CHECK_TEXT(sightOf(b, EVENT_NEAR), "540 11.80 11.60");
  b.poll(12.30f, WARNING, 0.0f);
  CHECK_TEXT(sightOf(b, EVENT_NEAR), "600 12.30 11.60");
  b.watch.told(EVENT_NEAR);
  // The cut, for as long as LOAD is off at it, and not while it is off for another reason.
  b.poll(11.40f, OFF, 0.0f);
  CHECK_NUM(b.watch.owed(), EVENT_CUT);
  CHECK_TEXT(sightOf(b, EVENT_CUT), "660 11.40 11.60");
  b.poll(11.30f, OFF, 11.5f);
  CHECK_TEXT(sightOf(b, EVENT_CUT), "720 11.30 11.50");
  b.watch.told(EVENT_CUT);
  b.poll(11.20f, LOAD_STATE_FAULT, 11.5f);
  CHECK_TEXT(sightOf(b, EVENT_CUT), "720 11.30 11.50");
  // On again, once that has lasted, and up to the poll that is near the cut-off for the first time.
  b.polls(LASTS - 1, 12.80f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_NONE);
  b.poll(12.80f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_ON);
  CHECK_TEXT(sightOf(b, EVENT_ON), "4440 12.80 11.50");
  b.poll(12.90f, ON, 11.5f);
  b.poll(11.60f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_ON);
  CHECK_TEXT(sightOf(b, EVENT_ON), "4500 12.90 11.50");
  // Clear of it: of the poll that ended the hour, and of those after it.
  b.sends = true;
  b.polls(2, 11.60f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_cut_near ");  // which is the news by now
  b.sends = false;
  b.polls(LASTS, 12.70f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_CLEAR);
  CHECK_TEXT(sightOf(b, EVENT_CLEAR), std::to_string(b.ms / 1000) + " 12.70 11.50");
  b.poll(12.75f, ON, 11.5f);
  CHECK_TEXT(sightOf(b, EVENT_CLEAR), std::to_string(b.ms / 1000) + " 12.75 11.50");
  // The note has them, and not those of the last poll.
  const Alert late = sentAlert(EVENT_CLEAR, b.watch);
  b.miss();
  b.add(11.0f, nothingRead());
  CHECK(sentAlert(EVENT_CLEAR, b.watch).batteryVolts == late.batteryVolts && fabsf(late.batteryVolts - 12.75f) < 0.001f);
  // On again is of the last poll that showed LOAD on, also where the cut-off says nothing of the
  // battery any more: it was read at another current of LOAD's, and is not given since. With the
  // time of the first of those polls, an hour before, the note could be older than what the server
  // heard in between.
  Bench other;
  other.sends = false;
  other.poll(12.00f, ON, 11.5f);
  other.poll(11.40f, OFF, 11.5f);
  other.watch.told(EVENT_CUT);
  other.amps = 3.0f;
  other.polls(LASTS - 1, 12.80f, ON, 0.0f);
  CHECK_NUM(other.watch.owed(), EVENT_NONE);
  other.poll(12.85f, ON, 0.0f);
  CHECK_NUM(other.watch.owed(), EVENT_ON);
  CHECK_TEXT(sightOf(other, EVENT_ON), "3780 12.85 0.00");
  other.poll(12.90f, ON, 0.0f);
  CHECK_TEXT(sightOf(other, EVENT_ON), "3840 12.90 0.00");
  // Not of a poll that did not get LOAD's state, or failed.
  other.add(12.95f, nothingRead());
  other.miss();
  CHECK_NUM(other.watch.owed(), EVENT_ON);
  CHECK_TEXT(sightOf(other, EVENT_ON), "3840 12.90 0.00");
  // A warning that waits is of the poll that showed the battery near the cut-off, as before: these
  // polls say nothing of that.
  Bench warned;
  warned.sends = false;
  warned.poll(11.60f, ON, 11.5f);
  warned.poll(11.58f, ON, 11.5f);
  CHECK_NUM(warned.watch.owed(), EVENT_NEAR);
  warned.amps = 3.0f;
  warned.polls(3, 12.80f, ON, 0.0f);
  CHECK_NUM(warned.watch.owed(), EVENT_NEAR);
  CHECK_TEXT(sightOf(warned, EVENT_NEAR), "120 11.58 11.50");
  // Without a cut-off, on without a warning is clear of it once the hour is over, and not before.
  Bench blind;
  blind.sends = false;
  blind.poll(11.60f, WARNING, 0.0f);
  blind.polls(LASTS - 1, 11.70f, ON, 0.0f);
  CHECK_TEXT(sightOf(blind, EVENT_NEAR), "60 11.60 0.00");
  blind.poll(11.70f, ON, 0.0f);
  CHECK_TEXT(sightOf(blind, EVENT_CLEAR), "3720 11.70 0.00");
  blind.poll(11.71f, ON, 0.0f);
  CHECK_TEXT(sightOf(blind, EVENT_CLEAR), "3780 11.71 0.00");

  // The faults: the last poll that showed one that is still to be told, now or of the day, also where it
  // is over since. LOAD's reads have no part in it.
  Bench f;
  f.sends = false;
  f.poll(12.70f, ON, 11.5f);
  f.add(12.60f, liveFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "120 12.60 11.50");
  f.poll(12.55f, ON, 11.5f);
  f.miss();
  f.add(12.50f, liveFaults(0x8000, 0x8000, 0));  // words that are not understood
  CHECK_NUM(f.watch.owed(), EVENT_FAULT);
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "120 12.60 11.50");
  f.add(12.45f, liveFaults(0, 0, 0));
  CHECK_NUM(f.watch.owed(), EVENT_FAULT);
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "120 12.60 11.50");
  f.add(12.40f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_NUM(f.watch.owed(), EVENT_FAULT);
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "420 12.40 11.50");
  f.add(12.35f, liveFaults(0, 0, SS_ALARM_HOT));  // raises none
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "420 12.40 11.50");
  f.watch.told(EVENT_FAULT);
  f.add(12.30f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));  // told
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "420 12.40 11.50");
  Reads both = liveFaults(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0);
  both.dayRead = ALL_WORDS;
  both.day = words(0, SS_LOAD_FAULT_OVERCURRENT, 0);
  f.add(12.20f, both);
  CHECK_NUM(f.watch.owed(), EVENT_FAULT);
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "600 12.20 11.50");
  f.watch.told(EVENT_FAULT);
  f.add(12.10f, liveFaults(0, 0, 0));
  f.add(12.00f, liveFaults(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));  // over, and back
  CHECK_TEXT(sightOf(f, EVENT_FAULT), "720 12.00 11.50");
}

// The same on batteries that sink and rise by a fixed pseudo-random sequence, against the rule in other
// words: a poll shows how LOAD stands where the watch goes over to it, or finds it so once more.
static void testSightsByWalks() {
  unsigned long late = 0, shown = 0;
  for (int walk = 0; walk < 4000; ++walk) {
    Bench b;
    b.sends = false;
    b.stepMs = 5 * 60000UL;
    float battery = 11.2f + 0.01f * (float)randomBelow(150), cutoffAmps = 0.0f;
    bool known = false;
    bool wentOff = false;  // LOAD, at the cut-off, since the last of its events that was told
    uint8_t cut = CUT_NONE;
    std::string want = "0 0.00 0.00";
    for (int poll = 0; poll < 100; ++poll) {
      battery += ((float)randomBelow(21) - 10.0f) * 0.012f;
      battery = battery < 11.2f ? 11.2f : battery > 12.6f ? 12.6f : battery;
      if (randomBelow(8) == 0) {
        b.amps = 0.1f * (float)(1 + randomBelow(20));
      }
      const uint32_t kind = randomBelow(20);
      if (kind == 0) {
        b.miss();
        CHECK_TEXT(sightOf(b, EVENT_NEAR), want);
        continue;
      }
      const bool given = randomBelow(3) != 0;
      const uint8_t state = battery < 11.4f ? OFF : battery < 11.55f ? WARNING : kind == 1 ? (uint8_t)LOAD_STATE_FAULT : ON;
      Reads r = nothingRead();
      r.hasState = kind != 2;
      r.state = r.hasState ? state : (uint8_t)0;
      r.hasCutoff = given;
      r.cutoff = given ? rawVolts(11.5f) : (uint16_t)0;
      b.add(battery, r);
      known = known || given;
      cutoffAmps = given ? b.amps : cutoffAmps;
      const bool stands = known && fabsf(b.amps - cutoffAmps) <= 1.0f;
      const uint8_t now = b.watch.cut();
      wentOff = wentOff || now == CUT_OFF;
      bool shows = false;
      if (r.hasState && (state == OFF || state == WARNING)) {
        shows = true;
      } else if (r.hasState && state == ON) {
        const float above = battery - volts(rawVolts(11.5f));
        shows = now != cut || (!known && now == CUT_NONE) || (stands && (now == CUT_NONE ? above > 0.2f : above < 0.5f)) ||
                (known && !stands && now == CUT_NONE && wentOff);  // on again, which needs no cut-off
      }
      if (shows) {
        char text[48];
        snprintf(text, sizeof(text), "%u %.2f %.2f", (unsigned)(b.ms / 1000u), (double)battery, stands ? 11.5 : 0.0);
        want = text;
        ++shown;
      }
      late += b.watch.owed() != EVENT_NONE && !shows ? 1 : 0;
      cut = now;
      CHECK_TEXT(sightOf(b, EVENT_NEAR), want);
      if (gFailures > 20) {
        return;
      }
      if (randomBelow(20) == 0) {
        const Event event = b.watch.owed();
        b.watch.told(event);
        wentOff = event == EVENT_NONE ? wentOff : now == CUT_OFF;
      }
    }
  }
  CHECK(shown > 100000 && late > 3000);
  if (shown <= 100000 || late <= 3000) {
    printf("sights: %lu shown, %lu owed at a poll that did not show them\n", shown, late);
  }
}

// A note that could not be made stays owed, as what is true when it can be.
static void testOwedUntilTold() {
  Bench b;
  b.sends = false;
  b.polls(3, 11.6f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_NEAR);
  b.poll(11.4f, OFF, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_CUT);
  // On again, and nobody was told that it was off: that is told, once it has lasted, until it is known,
  // or until the battery is near the cut-off again, which matters more.
  b.polls(LASTS - 1, 12.8f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_NONE);
  b.poll(12.8f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_ON);
  b.polls(2, 11.6f, ON, 11.5f);
  b.sends = true;
  b.poll(11.6f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  b.sends = false;
  b.polls(5, 11.4f, OFF, 11.5f);
  // Not "clear of the cut-off again", which is for a LOAD that stayed on.
  b.polls(LASTS, 12.8f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_ON);
  b.polls(100, 12.8f, ON, 11.5f);
  CHECK_NUM(b.watch.owed(), EVENT_ON);
  b.sends = true;
  b.poll(12.8f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_on ");
  b.polls(100, 12.8f, ON, 11.5f);
  CHECK_TEXT(b.take(), "");
  // The next warning that ends without LOAD off ends as ever.
  b.polls(2, 11.6f, ON, 11.5f);
  b.polls(LASTS, 12.8f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_cut_near load_cut_clear ");
  // Near when LOAD comes on, as it was told before it went off: nothing new, and the rest once it is
  // clear of the cut-off.
  b.polls(2, 11.6f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_cut_near ");
  b.sends = false;
  b.poll(11.4f, OFF, 11.5f);
  b.polls(LASTS, 11.6f, ON, 11.5f);
  b.sends = true;
  b.poll(11.6f, ON, 11.5f);
  CHECK_TEXT(b.take(), "");
  b.polls(LASTS - 1, 12.8f, ON, 11.5f);
  CHECK_TEXT(b.take(), "");
  b.poll(12.8f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_on ");
  // Told that it went off, it is on again as ever, however late that is told.
  b.poll(11.4f, OFF, 11.5f);
  CHECK_TEXT(b.take(), "load_cut ");
  b.sends = false;
  b.polls(100, 12.8f, ON, 11.5f);
  b.sends = true;
  b.poll(12.8f, ON, 11.5f);
  CHECK_TEXT(b.take(), "load_on ");
  // A warning that did not get out before the battery is clear of the cut-off waits: it is of use
  // only where the battery sinks back within the hour.
  Bench up;
  up.sends = false;
  up.polls(2, 11.6f, ON, 11.5f);
  CHECK_NUM(up.watch.owed(), EVENT_NEAR);
  up.poll(11.9f, ON, 11.5f);
  CHECK_NUM(up.watch.owed(), EVENT_NEAR);
  up.poll(12.1f, ON, 11.5f);
  CHECK_NUM(up.watch.owed(), EVENT_NONE);
  CHECK_NUM(up.watch.cut(), CUT_NEAR);
  up.poll(11.9f, ON, 11.5f);
  CHECK_NUM(up.watch.owed(), EVENT_NEAR);
  up.polls(LASTS, 12.1f, ON, 11.5f);
  CHECK_NUM(up.watch.owed(), EVENT_NONE);
  CHECK_NUM(up.watch.cut(), CUT_NONE);
  // While LOAD is off for another reason, or starts up, nothing of the cut-off is told: the server
  // would take LOAD to be on, or to be off at the cut-off. A fault is.
  for (uint8_t other : {LOAD_STATE_START, LOAD_STATE_FAULT, LOAD_STATE_DISCONNECT}) {
    struct Case {
      float before;     // of the battery, at two polls ...
      uint8_t state;    // ... with this state of LOAD
      Event owed;
    };
    for (const Case &c : {Case{11.6f, ON, EVENT_NEAR}, Case{11.6f, WARNING, EVENT_NEAR}, Case{11.4f, OFF, EVENT_CUT}}) {
      Bench o;
      o.sends = false;
      o.polls(2, c.before, c.state, 11.5f);
      CHECK_NUM(o.watch.owed(), c.owed);
      o.poll(c.before, other, 11.5f);
      CHECK_NUM(o.watch.owed(), EVENT_NONE);
      o.add(c.before, liveFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
      CHECK_NUM(o.watch.owed(), EVENT_FAULT);
      o.watch.told(EVENT_FAULT);
      CHECK_NUM(o.watch.owed(), EVENT_NONE);
      o.poll(c.before, c.state, 11.5f);
      CHECK_NUM(o.watch.owed(), c.owed);
    }
    // The end of a warning, and of a cut, that came just before it. After a LOAD that was off, for this
    // reason too, that it is on again waits for its hour.
    for (uint8_t before : {ON, OFF}) {
      Bench o;
      o.polls(2, before == ON ? 11.6f : 11.4f, before, 11.5f);
      CHECK_TEXT(o.take(), before == ON ? "load_cut_near " : "load_cut ");
      o.sends = false;
      o.polls(LASTS, 12.8f, ON, 11.5f);
      CHECK_NUM(o.watch.owed(), before == ON ? EVENT_CLEAR : EVENT_ON);
      o.poll(12.8f, other, 11.5f);
      CHECK_NUM(o.watch.owed(), EVENT_NONE);
      o.poll(12.8f, ON, 11.5f);
      CHECK_NUM(o.watch.owed(), before == ON ? EVENT_CLEAR : EVENT_NONE);
      o.polls(LASTS - 1, 12.8f, ON, 11.5f);
      CHECK_NUM(o.watch.owed(), before == ON ? EVENT_CLEAR : EVENT_ON);
    }
  }

  // The cut-off first, then the faults.
  b.sends = false;
  Reads r = nothingRead();
  r.hasState = true;
  r.state = OFF;
  r.liveRead = ALL_WORDS;
  r.live = words(0, SS_LOAD_FAULT_OVERCURRENT, 0);
  b.add(11.4f, r);
  CHECK_NUM(b.watch.owed(), EVENT_CUT);
  b.watch.told(EVENT_CUT);
  CHECK_NUM(b.watch.owed(), EVENT_FAULT);
  b.watch.told(EVENT_FAULT);
  CHECK_NUM(b.watch.owed(), EVENT_NONE);
  b.watch.told(EVENT_NONE);
  CHECK_NUM(b.watch.owed(), EVENT_NONE);
}

// Batteries that sink and rise by a fixed pseudo-random sequence, behind a controller that warns,
// cuts and puts LOAD on again as the manual has it, with polls that fail and clients that restart.
// What is told always follows from what was told before, a cut that comes slowly is never the first word
// of it, and after a cut nothing is told until LOAD has been on for an hour. So no four alarms come
// within an hour, however the battery behaves.
static void testCutByWalks() {
  unsigned long cuts = 0, warned = 0, clears = 0, ons = 0, quick = 0, waited = 0, gaps = 0;
  for (int walk = 0; walk < 4000; ++walk) {
    const float bank = walk % 4 == 3 ? 2.0f : 1.0f;
    const float cutoff = (walk % 5 == 4 ? 12.9f : 11.0f + 0.1f * (float)randomBelow(8)) * bank;
    const float margin = (cutoff > 12.3f * bank ? 0.1f : 0.2f) * bank;
    Bench b;
    b.stepMs = (1 + randomBelow(10)) * 60000ul;
    float battery = cutoff + (float)(20 + randomBelow(200)) * 0.01f * bank;
    uint8_t state = ON;
    int warningPolls = 0, nearPolls = 0;
    Cut said = CUT_NONE;
    uint32_t onMs = 0;        // the first poll that found LOAD on, after one that did not or more than three lost ones
    bool wasOff = true;
    int lost = 0;             // polls together that failed, just before this one: more of them on a poor line
    const uint32_t losesPercent = walk % 7 == 6 ? 45 : 5;
    std::vector<uint32_t> toldMs;
    float drift = 0.0f;
    for (int poll = 0; poll < 400; ++poll) {
      if (poll % 25 == 0) {
        drift = ((float)randomBelow(41) - 22.0f) * 0.002f * bank;
      }
      battery += drift + ((float)randomBelow(11) - 5.0f) * 0.002f * bank;
      battery = battery < cutoff - 0.6f * bank ? cutoff - 0.6f * bank : battery > cutoff + 2.5f * bank ? cutoff + 2.5f * bank : battery;
      // The controller: a warning at the cut-off, LOAD off two polls later, on again 1.1 V above.
      if (state == OFF) {
        state = battery >= cutoff + 1.1f * bank ? ON : OFF;
      } else if (battery <= cutoff) {
        warningPolls = state == WARNING ? warningPolls + 1 : 0;
        state = warningPolls >= 2 ? OFF : WARNING;
      } else {
        state = ON;
      }
      if (randomBelow(100) < losesPercent) {
        b.miss();
        CHECK_TEXT(b.take(), "");
        nearPolls = 0;  // the count below is of polls in a row
        ++lost;
        continue;
      }
      const Cut before = said;
      b.poll(battery, state, cutoff);
      const std::string told = b.take();
      onMs = state == OFF || wasOff || lost > 3 ? b.ms : onMs;
      wasOff = state == OFF;
      gaps += lost > 3 && said == CUT_OFF && state != OFF ? 1 : 0;
      lost = 0;
      const bool lasts = b.ms - onMs >= 3600000ul;
      if (!told.empty()) {
        CHECK(toldMs.size() < 3 || b.ms - toldMs[toldMs.size() - 3] >= 3600000ul);
        toldMs.push_back(b.ms);
      }
      if (told == "load_cut_near ") {
        CHECK(before != CUT_NEAR && (before != CUT_OFF || lasts));
        // Near at this poll; or since one in the hour after the cut, and not clear of it at this one.
        CHECK(state == WARNING || (state == ON && battery <= cutoff + (before == CUT_OFF ? 2.5f : 1.0f) * margin + 0.01f));
        said = CUT_NEAR;
        ++warned;
      } else if (told == "load_cut ") {
        CHECK(before != CUT_OFF && state == OFF);
        // Two polls in a row in the margin before it, or one with the warning, are told of.
        CHECK(before == CUT_NEAR || nearPolls < 2);
        quick += before != CUT_NEAR && losesPercent < 10 ? 1 : 0;
        said = CUT_OFF;
        ++cuts;
      } else if (told == "load_cut_clear ") {
        CHECK(before == CUT_NEAR && state == ON && battery > cutoff + 0.2f * bank);
        said = CUT_NONE;
        ++clears;
      } else if (told == "load_on ") {
        CHECK(before == CUT_OFF && state == ON && lasts);
        said = CUT_NONE;
        ++ons;
      } else {
        CHECK_TEXT(told, "");
      }
      // On again and not told yet: within the hour, or with a battery that was near the cut-off at the
      // end of it and is on its way to be clear of it.
      const bool waits = said == CUT_OFF && state != OFF;
      CHECK(!waits || !lasts || b.watch.cut() == CUT_NEAR);
      CHECK(waits || b.watch.cut() == said);
      CHECK(state != OFF || said == CUT_OFF);
      CHECK(state != WARNING || said == CUT_NEAR || (waits && !lasts));
      waited += waits ? 1 : 0;
      nearPolls = state == WARNING ? 2 : state == ON && battery <= cutoff + margin - 0.01f ? nearPolls + 1 : 0;
    }
  }
  CHECK(cuts > 500 && warned > 1000 && clears > 300 && ons > 300 && waited > 5000 && gaps > 30);
  CHECK(quick * 20 < cuts);  // on a good line only where a poll failed at just that time
  if (cuts <= 500 || warned <= 1000 || clears <= 300 || ons <= 300 || waited <= 5000 || gaps <= 30 || quick * 20 >= cuts) {
    printf("walks: %lu cuts (%lu without a warning), %lu warnings, %lu clear again, %lu on again, %lu polls before that, %lu gaps\n",
           cuts, quick, warned, clears, ons, waited, gaps);
  }
}

// ---------------------------------------------------------------------------------------------
// Faults and alarms
// ---------------------------------------------------------------------------------------------

static void testFaults() {
  Bench b;
  b.add(12.6f, liveFaults(0, 0, SS_ALARM_RTS_OPEN));
  b.add(12.6f, dayFaults(0, 0, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(b.take(), "");
  // Told once while it is on, now or in the controller's day.
  b.add(12.6f, liveFaults(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(b.take(), "charger_fault ");
  b.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_RTS_OPEN));
  b.add(12.6f, liveFaults(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_RTS_OPEN));
  b.add(12.6f, liveFaults(0, 0, SS_ALARM_RTS_OPEN));
  b.add(12.6f, liveFaults(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(b.take(), "");
  // Another one beside it.
  b.add(12.6f, liveFaults(SS_ARRAY_FAULT_ARRAY_HVD, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(b.take(), "charger_fault ");
  // Over, with the controller's day; when it comes back it is told again.
  b.add(12.6f, liveFaults(0, 0, SS_ALARM_RTS_OPEN));
  b.add(12.6f, dayFaults(0, 0, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(b.take(), "");
  b.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(b.take(), "charger_fault ");
  // Each alarm names those that no alarm has named yet, and not the ones beside them that one has, or
  // that raise none. The daily report has them all.
  Bench n;
  n.sends = false;
  const auto note = [&n]() {
    JsonDocument doc;
    writeAlert(EVENT_FAULT, n.watch, doc.to<JsonObject>());
    return jsonOf(doc["flt"]);
  };
  n.add(12.6f, liveFaults(0, SS_LOAD_FAULT_SHORT_CIRCUIT, SS_ALARM_HOT));
  CHECK_TEXT(note(), "[0,1,0]");
  n.add(12.6f, dayFaults(SS_ARRAY_FAULT_ARRAY_HVD, SS_LOAD_FAULT_SHORT_CIRCUIT, SS_ALARM_HOT));
  CHECK_TEXT(note(), "[16,1,0]");  // the first one's note was lost
  n.watch.told(EVENT_FAULT);
  CHECK_TEXT(note(), "[0,0,0]");
  n.add(12.6f, liveFaults(SS_ARRAY_FAULT_SOFTWARE, SS_LOAD_FAULT_SHORT_CIRCUIT, SS_ALARM_HOT | SS_ALARM_THS_OPEN));
  CHECK_NUM(n.watch.owed(), EVENT_FAULT);
  CHECK_TEXT(note(), "[4,0,8]");
  // The same trouble in another word is no other fault.
  n.watch.told(EVENT_FAULT);
  n.add(12.6f, liveFaults(SS_ARRAY_FAULT_SOFTWARE | SS_ARRAY_FAULT_LOCAL_TEMP, SS_LOAD_FAULT_SOFTWARE, SS_ALARM_THS_SHORTED));
  CHECK_NUM(n.watch.owed(), EVENT_NONE);
  CHECK_TEXT(note(), "[0,0,0]");
  CHECK_TEXT(blockOf(n), "{\"chg\":{\"flt\":[276,9,56]}}");
  // What is for the report only raises no alarm.
  Bench quiet;
  quiet.add(12.6f, liveFaults(SS_ARRAY_FAULT_EEPROM_EDIT, SS_LOAD_FAULT_EEPROM_EDIT, SS_ALARM_HOT | SS_ALARM_UNCALIBRATED));
  CHECK_TEXT(quiet.take(), "");
  CHECK_TEXT(blockOf(quiet), "{\"chg\":{\"flt\":[32,64,1056],\"fltp\":1}}");
  // A word that is none, as at a register that holds something else (0x2C, which the reader took
  // for the faults before, is a voltage), is no fault.
  Bench wrong;
  wrong.add(12.6f, liveFaults(0x1183, 0x1183, 0x11831183ul));
  wrong.add(12.6f, dayFaults(0x1183, 0x1183, 0x11831183ul));
  CHECK_TEXT(wrong.take(), "");
  CHECK_TEXT(blockOf(wrong), NOTHING);
}

// A fault whose alarm cannot go out, and that is over by then, also in the controller's day: the alarm
// tells of it all the same, once, with the time and the voltage of the last poll that showed it. When it
// comes back it has an alarm of its own.
static void testFaultOverBeforeTold() {
  const auto note = [](const Bench &b) {
    const Alert a = sentAlert(EVENT_FAULT, b.watch);
    char text[200], named[160];
    nameConditions(a.faults, named, sizeof(named));
    snprintf(text, sizeof(text), "%s %s", sightOf(b, EVENT_FAULT).c_str(), named);
    return std::string(text);
  };
  for (const bool ofDay : {false, true}) {
    const auto shows = [ofDay](uint16_t array, uint16_t load, uint32_t alarms) {
      return ofDay ? dayFaults(array, load, alarms) : liveFaults(array, load, alarms);
    };
    Bench b;
    b.sends = false;
    b.add(12.60f, shows(0, SS_LOAD_FAULT_OVERCURRENT, 0));
    b.add(12.50f, shows(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_HOT));  // which raises none
    for (int poll = 0; poll < 300; ++poll) {
      b.add(12.40f, shows(0, 0, 0));
      CHECK_NUM(b.watch.owed(), EVENT_FAULT);
      if (poll % 100 == 50) {
        CHECK_TEXT(note(b), "120 12.50 0.00 overload on LOAD");
        report(&b);  // which has it, and is no alarm
      }
    }
    CHECK(!any(b.watch.faultsNow()));
    // Another one beside it: one alarm for the two.
    b.add(12.30f, shows(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
    CHECK_TEXT(note(b), "18180 12.30 0.00 overload on LOAD, panel voltage too high");
    b.sends = true;
    b.add(12.20f, shows(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
    CHECK_TEXT(b.take(), "charger_fault ");
    CHECK(!any(b.watch.faultsOwed()));
    b.add(12.10f, shows(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
    CHECK_TEXT(b.take(), "");
    // The one that is on still was told. The one that was over by then is news again.
    b.sends = false;
    b.add(12.00f, shows(SS_ARRAY_FAULT_ARRAY_HVD, SS_LOAD_FAULT_OVERCURRENT, 0));
    CHECK_TEXT(note(b), "18360 12.00 0.00 overload on LOAD");
    b.add(11.90f, shows(0, 0, 0));
    CHECK_TEXT(note(b), "18360 12.00 0.00 overload on LOAD");
    b.sends = true;
    b.add(11.80f, shows(0, 0, 0));
    CHECK_TEXT(b.take(), "charger_fault ");
    b.polls(20, 12.60f, ON, 11.50f);
    CHECK_TEXT(b.take(), "");
  }
  // Each condition by itself: whether it raises an alarm, and that it is the one that the alarm names.
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    const Condition &c = CONDITIONS[i];
    Bench one;
    one.sends = false;
    one.add(12.60f, liveFaults(c.array, c.load, c.alarms));
    one.add(12.50f, liveFaults(0, 0, 0));
    CHECK_NUM(one.watch.owed(), alertsOf(1ul << i) != 0 ? EVENT_FAULT : EVENT_NONE);
    CHECK_NUM(conditionsOf(one.watch.faultsOwed(), false), alertsOf(1ul << i));
  }
}

// The faults of the time between two reports. The controller's day ends after dark and the
// report's in the night, so its words of a day are read after two reports.
static void testFaultsOfADay() {
  Bench b;
  // Not told of as none before both of the controller's words were read. What was seen is told, with
  // the mark that there may be others.
  CHECK_TEXT(blockOf(b), NOTHING);
  b.add(12.6f, liveFaults(0, 0, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"flt\":[0,0,1],\"fltp\":1}}");
  b.add(12.6f, dayFaults(0, 0, SS_ALARM_RTS_OPEN));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"flt\":[0,0,1]}}");
  Bench none;
  none.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(blockOf(none), NOTHING);
  none.add(12.6f, dayFaults(0, 0, 0));
  CHECK_TEXT(report(&none), "{\"chg\":{\"flt\":[0,0,0]}}");
  CHECK_TEXT(report(&none), NOTHING);  // nothing was read since
  none.add(12.6f, liveFaults(0, 0, 0));
  none.add(12.6f, dayFaults(0x8000, 0, 0));
  CHECK_TEXT(report(&none), NOTHING);  // one of the words is none
  none.add(12.6f, dayFaults(0, 0, 0));
  none.add(12.6f, liveFaults(0x8000, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(report(&none), "{\"chg\":{\"flt\":[0,2,0],\"fltp\":1}}");  // the other two are taken

  // A short overload in the morning, over before the live words were read.
  Bench d;
  d.add(12.6f, liveFaults(0, 0, 0));
  d.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(report(&d), "{\"chg\":{\"flt\":[0,2,0]}}");
  // The controller's day goes on after the report: not told of a second time.
  d.add(12.6f, liveFaults(0, 0, 0));
  d.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(blockOf(d), "{\"chg\":{\"flt\":[0,0,0]}}");
  // It ends, and the same comes again on the next: told of.
  d.add(12.6f, dayFaults(0, 0, 0));
  CHECK_TEXT(blockOf(d), "{\"chg\":{\"flt\":[0,0,0]}}");
  d.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(report(&d), "{\"chg\":{\"flt\":[0,2,0]}}");
  // Another fault, while the first still stands in the controller's day.
  d.add(12.6f, dayFaults(SS_ARRAY_FAULT_ARRAY_HVD, SS_LOAD_FAULT_OVERCURRENT, 0));
  d.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&d), "{\"chg\":{\"flt\":[16,0,0]}}");
  // One that stays on is of every day.
  for (int day = 0; day < 3; ++day) {
    d.add(12.6f, liveFaults(SS_ARRAY_FAULT_FETS_SHORTED, 0, 0));
    d.add(12.6f, dayFaults(SS_ARRAY_FAULT_FETS_SHORTED, 0, 0));
    CHECK_TEXT(report(&d), "{\"chg\":{\"flt\":[2,0,0]}}");
  }
  // And of the time without a link, what came before it.
  d.add(12.6f, liveFaults(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0));
  d.add(12.6f, dayFaults(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0));
  CHECK_TEXT(report(&d, false), "{\"chg\":{\"flt\":[0,1,0],\"fltp\":1}}");
  d.add(12.6f, liveFaults(0, 0, 0));
  d.add(12.6f, dayFaults(0, 0, 0));
  CHECK_TEXT(report(&d, false), NOTHING);

  // A report has the words that were read since the one before it. Here the first of the new day show
  // that yesterday's overload is over, before the live ones, which had it at the last, come round.
  Bench over;
  over.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  over.add(12.6f, liveFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(report(&over), "{\"chg\":{\"flt\":[0,2,0]}}");
  over.add(12.6f, dayFaults(0, 0, 0));
  CHECK_TEXT(blockOf(over), NOTHING);
  over.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&over), "{\"chg\":{\"flt\":[0,0,0]}}");
  // And the other way round: one that the live words alone had shown before the report is not told
  // again when the controller's day comes to show it, until that day is over.
  over.add(12.6f, dayFaults(0, 0, 0));
  over.add(12.6f, liveFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(report(&over), "{\"chg\":{\"flt\":[0,2,0]}}");
  over.add(12.6f, liveFaults(0, 0, 0));
  over.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(report(&over), "{\"chg\":{\"flt\":[0,0,0]}}");
  over.add(12.6f, liveFaults(0, 0, 0));
  over.add(12.6f, dayFaults(0, 0, 0));
  over.add(12.6f, dayFaults(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  CHECK_TEXT(report(&over), "{\"chg\":{\"flt\":[0,2,0]}}");

  // A fault that the controller's day showed, and showed no more when it was last read before the
  // report: that day of the controller's was over. The same in its next day is told of, also where it
  // comes before the day's words are read again, which takes six polls. Once a fault that only the
  // day's words ever showed (the charger was hot for a moment, which raises no alarm of its own), once
  // one that was on at a read too and off at the next, and once one that was on when the live words
  // were last read before the report: they come round once in six polls as well, and the day's words
  // had it over after that. While that next day goes on it is not told of a second time.
  enum { IN_THE_DAY_ONLY, ON_AND_OFF, ON_WHEN_LAST_READ, ENDED_WAYS };
  for (int way = 0; way < ENDED_WAYS; ++way) {
    Bench ended;
    ended.add(12.6f, liveFaults(0, 0, way == IN_THE_DAY_ONLY ? 0 : SS_ALARM_HOT));
    ended.add(12.6f, dayFaults(0, 0, SS_ALARM_HOT));
    if (way != ON_WHEN_LAST_READ) {
      ended.add(12.6f, liveFaults(0, 0, 0));
    }
    ended.add(12.6f, dayFaults(0, 0, 0));
    CHECK_TEXT(report(&ended), "{\"chg\":{\"flt\":[0,0,32]}}");
    ended.add(12.6f, liveFaults(0, 0, 0));
    ended.add(12.6f, dayFaults(0, 0, SS_ALARM_HOT));
    CHECK_TEXT(report(&ended), "{\"chg\":{\"flt\":[0,0,32]}}");
    ended.add(12.6f, liveFaults(0, 0, 0));
    ended.add(12.6f, dayFaults(0, 0, SS_ALARM_HOT));
    CHECK_TEXT(report(&ended), "{\"chg\":{\"flt\":[0,0,0]}}");
  }
  // The day's words were not read between the fault and the report, and show it after: told once. Nor
  // does what was on before a report count for more than that one report: here the day's words are not
  // read for a whole day more, and what they show then is of a day of the controller's that began since.
  Bench unread;
  unread.add(12.6f, dayFaults(0, 0, 0));
  unread.add(12.6f, liveFaults(0, 0, SS_ALARM_HOT));
  unread.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&unread), "{\"chg\":{\"flt\":[0,0,32]}}");
  unread.add(12.6f, liveFaults(0, 0, 0));
  unread.add(12.6f, dayFaults(0, 0, SS_ALARM_HOT));
  CHECK_TEXT(report(&unread), "{\"chg\":{\"flt\":[0,0,0]}}");
  unread.add(12.6f, dayFaults(0, 0, 0));
  unread.add(12.6f, liveFaults(0, 0, SS_ALARM_HOT));
  unread.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&unread), "{\"chg\":{\"flt\":[0,0,32]}}");
  unread.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&unread), NOTHING);
  unread.add(12.6f, liveFaults(0, 0, 0));
  unread.add(12.6f, dayFaults(0, 0, SS_ALARM_HOT));
  CHECK_TEXT(report(&unread), "{\"chg\":{\"flt\":[0,0,32]}}");

  // Words that were read an hour before the report do not say that there was no fault since.
  CHECK_NUM(FAULTS_FRESH_POLLS, 60);
  for (uint16_t seen : {(uint16_t)0, (uint16_t)SS_LOAD_FAULT_OVERCURRENT}) {
    const std::string flt = "{\"chg\":{\"flt\":[0," + std::to_string(seen) + ",0]";
    for (const Reads &again : {nothingRead(), liveFaults(0, 0, 0), dayFaults(0, 0, 0)}) {
      Bench old;
      old.add(12.6f, liveFaults(0, seen, 0));
      old.add(12.6f, dayFaults(0, seen, 0));
      const int left = again.liveRead != 0 ? FAULTS_FRESH_POLLS - 1 : FAULTS_FRESH_POLLS - 2;  // of the older one of the rest
      for (int i = 0; i < left; ++i) {
        old.add(12.6f, again);
      }
      CHECK_TEXT(blockOf(old), flt + "}}");
      old.add(12.6f, again);
      CHECK_TEXT(blockOf(old), seen != 0 ? flt + ",\"fltp\":1}}" : NOTHING);
    }
    Bench down;
    down.add(12.6f, liveFaults(0, seen, 0));
    down.add(12.6f, dayFaults(0, seen, 0));
    for (int i = 0; i < FAULTS_FRESH_POLLS - 1; ++i) {
      CHECK_TEXT(blockOf(down), flt + "}}");
      down.miss();
    }
    CHECK_TEXT(blockOf(down), seen != 0 ? flt + ",\"fltp\":1}}" : NOTHING);
  }
}

// Of the words now, or of the controller's day, those of a set.
static Reads someFaults(bool day, uint8_t set, uint16_t array, uint16_t load, uint32_t alarms) {
  Reads r = nothingRead();
  (day ? r.dayRead : r.liveRead) = set;
  (day ? r.day : r.live) = only(words(array, load, alarms), set);
  return r;
}

// Each word of faults counts by itself: one that the poll did not get takes nothing away from the
// others, and stays as it was.
static void testFaultsWordByWord() {
  const uint16_t OVERLOAD = SS_LOAD_FAULT_OVERCURRENT;
  for (bool day : {false, true}) {
    Bench b;
    b.add(12.6f, someFaults(day, WORD_ARRAY | WORD_LOAD, 0, OVERLOAD, 0));
    CHECK_TEXT(b.take(), "charger_fault ");
    CHECK_TEXT(blockOf(b), "{\"chg\":{\"flt\":[0,2,0],\"fltp\":1}}");
    b.add(12.6f, someFaults(day, WORD_ARRAY | WORD_ALARMS, 0, 0, 0));
    CHECK_NUM(b.watch.faultsNow().load, OVERLOAD);
    b.add(12.6f, someFaults(day, WORD_LOAD, 0, OVERLOAD, 0));
    CHECK_TEXT(b.take(), "");
    // Over with its own word, and told again when it comes back.
    b.add(12.6f, someFaults(day, WORD_LOAD, 0, 0, 0));
    CHECK(!any(b.watch.faultsNow()));
    b.add(12.6f, someFaults(day, WORD_LOAD, 0, OVERLOAD, 0));
    CHECK_TEXT(b.take(), "charger_fault ");
    // One that is not understood says nothing of its faults either: the overload is neither over nor,
    // when the word can be read again, a new one. Nor is one that was still to be told lost with it.
    for (int garbled = 0; garbled < 3; ++garbled) {
      b.add(12.6f, someFaults(day, ALL_WORDS, 0, 0x8000 | SS_LOAD_FAULT_HVD, 0));
      CHECK_NUM(b.watch.faultsNow().load, OVERLOAD);
      b.add(12.6f, someFaults(day, WORD_LOAD, 0, OVERLOAD, 0));
    }
    CHECK_TEXT(b.take(), "");
    b.sends = false;
    b.add(12.6f, someFaults(day, WORD_ARRAY, SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
    b.add(12.6f, someFaults(day, ALL_WORDS, 0x8000, 0x8000, 1ul << 31));
    CHECK_NUM(b.watch.owed(), EVENT_FAULT);
    CHECK_NUM(b.watch.faultsNow().array, SS_ARRAY_FAULT_ARRAY_HVD);
    // Over with its word it is told of all the same, and alone.
    b.add(12.6f, someFaults(day, ALL_WORDS, 0, OVERLOAD, 0));
    CHECK_NUM(b.watch.owed(), EVENT_FAULT);
    CHECK_NUM(b.watch.faultsNow().array, 0);
    CHECK(b.watch.faultsOwed().array == SS_ARRAY_FAULT_ARRAY_HVD && b.watch.faultsOwed().load == 0);
    b.sends = true;
    b.add(12.6f, someFaults(day, ALL_WORDS, 0, OVERLOAD, 0));
    CHECK_TEXT(b.take(), "charger_fault ");
  }
  // A fault of the controller's day that a report has told is not another one after such a word.
  Bench told;
  told.add(12.6f, dayFaults(0, OVERLOAD, 0));
  told.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&told), "{\"chg\":{\"flt\":[0,2,0]}}");
  told.add(12.6f, dayFaults(0, 0x8000, 0));
  told.add(12.6f, dayFaults(0, OVERLOAD, 0));
  told.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&told), "{\"chg\":{\"flt\":[0,0,0]}}");
  told.add(12.6f, dayFaults(0, 0, 0));
  told.add(12.6f, dayFaults(0, OVERLOAD, 0));
  told.add(12.6f, liveFaults(0, 0, 0));
  CHECK_TEXT(report(&told), "{\"chg\":{\"flt\":[0,2,0]}}");

  // One that was on at a read, and that the report told, is the same one when its word of the
  // controller's day comes to show it. The other words of that day say nothing of it, and nor does its
  // own where it cannot be one.
  Bench late;
  late.add(12.6f, dayFaults(0, 0, 0));
  late.add(12.6f, liveFaults(0, OVERLOAD, 0));
  late.add(12.6f, someFaults(true, WORD_ARRAY | WORD_ALARMS, 0, 0, 0));
  late.add(12.6f, dayFaults(0, 0x8000, 0));
  late.take();
  CHECK_TEXT(report(&late), "{\"chg\":{\"flt\":[0,2,0],\"fltp\":1}}");
  late.add(12.6f, liveFaults(0, 0, 0));
  late.add(12.6f, dayFaults(0, OVERLOAD, 0));
  CHECK_TEXT(report(&late), "{\"chg\":{\"flt\":[0,0,0]}}");
  // And one that was on at a read after its word of the day showed it no more is told with the next
  // report, as it is on, and counts as told from there: only that word's own read ends that.
  late.add(12.6f, dayFaults(0, 0, 0));
  late.add(12.6f, liveFaults(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
  late.add(12.6f, someFaults(true, WORD_LOAD | WORD_ALARMS, 0, 0, 0));
  late.take();
  CHECK_TEXT(report(&late), "{\"chg\":{\"flt\":[16,0,0]}}");
  late.add(12.6f, liveFaults(0, 0, 0));
  late.add(12.6f, dayFaults(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
  CHECK_TEXT(report(&late), "{\"chg\":{\"flt\":[0,0,0]}}");

  // The rounds read the words of now and those of the day at two polls. Where one read has both, what
  // is on counts as told from that read on all the same: the day's words of the same read can be from
  // the moment before, and show it at their next.
  Bench both;
  Reads atOnce = liveFaults(0, OVERLOAD, 0);
  atOnce.dayRead = ALL_WORDS;
  both.add(12.6f, atOnce);
  both.take();
  CHECK_TEXT(report(&both), "{\"chg\":{\"flt\":[0,2,0]}}");
  both.add(12.6f, liveFaults(0, 0, 0));
  both.add(12.6f, dayFaults(0, OVERLOAD, 0));
  CHECK_TEXT(report(&both), "{\"chg\":{\"flt\":[0,0,0]}}");

  // "None" needs each of the six, read within the last FAULTS_FRESH_POLLS polls: here one of them
  // first, then the other five, again and again.
  for (int first = 0; first < 6; ++first) {
    Bench b;
    const auto read = [&b](int one) { b.add(12.6f, someFaults(one >= 3, (uint8_t)(1u << (one % 3)), 0, 0, 0)); };
    read(first);
    for (int poll = 1; poll < 6; ++poll) {
      CHECK_TEXT(blockOf(b), NOTHING);
      read((first + poll) % 6);
    }
    for (int poll = 6; poll < FAULTS_FRESH_POLLS; ++poll) {
      CHECK_TEXT(blockOf(b), "{\"chg\":{\"flt\":[0,0,0]}}");
      read((first + 1 + poll % 5) % 6);
    }
    CHECK_TEXT(blockOf(b), "{\"chg\":{\"flt\":[0,0,0]}}");
    read((first + 1) % 6);
    CHECK_TEXT(blockOf(b), NOTHING);
    read(first);
    CHECK_TEXT(blockOf(b), "{\"chg\":{\"flt\":[0,0,0]}}");
  }

  // By chance, beside the same rules told of one word at a time.
  static const uint32_t KNOWN[3] = {SS_ARRAY_FAULT_KNOWN, SS_LOAD_FAULT_KNOWN, SS_ALARM_KNOWN};
  struct One {
    uint32_t live = 0, day = 0, since = 0, reported = 0;
    uint32_t on = 0;  // at a read since the last report, with no read of the controller's day after it
    int liveAge = 1000, dayAge = 1000;  // polls since it was read, if it was understood then
  };
  unsigned long whole = 0, inPart = 0, unread = 0;
  for (int run = 0; run < 2000; ++run) {
    Bench b;
    One one[3];
    for (int poll = 0; poll < 150; ++poll) {
      for (One &w : one) {
        ++w.liveAge;
        ++w.dayAge;
      }
      if (randomBelow(5) == 0) {
        b.miss();
      } else {
        const bool day = randomBelow(2) == 1;
        const uint8_t set = (uint8_t)(run % 2 == 0 && randomBelow(4) != 0 ? (uint32_t)ALL_WORDS : randomBelow(8));
        uint32_t value[3];
        for (int i = 0; i < 3; ++i) {
          const uint32_t bit = 1ul << randomBelow(i == 2 ? 17 : 9);
          value[i] = randomBelow(4) != 0 ? 0 : randomBelow(20) == 0 ? KNOWN[i] + 1 : bit & KNOWN[i];
          if (((set >> i) & 1u) == 0) {
            continue;
          }
          if ((value[i] & ~KNOWN[i]) != 0) {
            (day ? one[i].dayAge : one[i].liveAge) = 1000;
          } else if (day) {
            one[i].day = value[i];
            one[i].reported &= value[i];
            one[i].since |= value[i] & ~one[i].reported;
            one[i].on = 0;
            one[i].dayAge = 0;
          } else {
            one[i].live = value[i];
            one[i].since |= value[i];
            one[i].on |= value[i];
            one[i].liveAge = 0;
          }
        }
        b.add(12.6f, someFaults(day, set, (uint16_t)value[0], (uint16_t)value[1], value[2]));
      }
      bool all = true;
      for (const One &w : one) {
        all = all && w.liveAge < FAULTS_FRESH_POLLS && w.dayAge < FAULTS_FRESH_POLLS;
      }
      const std::string since =
          std::to_string(one[0].since) + "," + std::to_string(one[1].since) + "," + std::to_string(one[2].since);
      const bool none = since == "0,0,0";
      const std::string want = !all && none ? NOTHING : "{\"chg\":{\"flt\":[" + since + (all ? "]}}" : "],\"fltp\":1}}");
      CHECK_TEXT(blockOf(b), want);
      const Words now = b.watch.faultsNow();
      CHECK(now.array == (one[0].live | one[0].day) && now.load == (one[1].live | one[1].day) && now.alarms == (one[2].live | one[2].day));
      ++(all ? whole : none ? unread : inPart);
      if (randomBelow(40) == 0) {
        CHECK_TEXT(report(&b), want);
        for (One &w : one) {
          w.reported = w.day | w.on;
          w.since = w.on = 0;
          w.liveAge = w.dayAge = 1000;
        }
      }
      if (gFailures > 20) {
        return;
      }
    }
  }
  CHECK(whole > 50000 && inPart > 25000 && unread > 5000);
  if (whole <= 50000 || inPart <= 25000 || unread <= 5000) {
    printf("words: %lu whole, %lu in part, %lu unread\n", whole, inPart, unread);
  }
}

// ---------------------------------------------------------------------------------------------
// Totals, sweep and temperatures, and the whole block
// ---------------------------------------------------------------------------------------------

static Reads chargeTotal(uint32_t tenths) {
  Reads r = nothingRead();
  r.hasCharge = true;
  r.chargeTenths = tenths;
  return r;
}
static Reads loadTotal(uint32_t tenths) {
  Reads r = nothingRead();
  r.hasLoad = true;
  r.loadTenths = tenths;
  return r;
}
static Reads sweep(float vmp, float pmax, float voc) {
  Reads r = nothingRead();
  r.hasSweep = true;
  r.vmp = rawVolts(vmp);
  r.pmax = rawWatts(pmax);
  r.voc = rawVolts(voc);
  return r;
}
static Reads temps(uint8_t heatsink, uint8_t ambient, uint8_t remote) {
  Reads r = nothingRead();
  r.hasHeatsink = r.hasAmbient = r.hasRemote = true;
  r.heatsink = heatsink;
  r.ambient = ambient;
  r.remote = remote;
  return r;
}

// What came to the controller's totals from read to read since the last report, with the hours of it.
static void testAmpHours() {
  Bench b;
  b.stepMs = 1800000UL;  // half an hour
  b.add(12.6f, chargeTotal(123456));
  CHECK_TEXT(blockOf(b), NOTHING);  // one read does not say what came
  b.add(12.6f, chargeTotal(123470));
  CHECK_TEXT(blockOf(b), NOTHING);  // and half an hour is no day
  b.add(12.6f, chargeTotal(123471));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ai\":15,\"aih\":1}}");  // each by itself: a charger may give only one
  b.add(12.6f, loadTotal(98765));
  b.add(12.6f, loadTotal(98765));
  b.add(12.6f, loadTotal(98766));
  b.miss();
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ai\":15,\"aih\":1,\"ao\":1,\"aoh\":1}}");
  // The day had them, whether there is a link now or not.
  CHECK_TEXT(blockOf(b, false), "{\"chg\":{\"ai\":15,\"aih\":1,\"ao\":1,\"aoh\":1}}");
  b.add(12.6f, chargeTotal(123471));  // 2.5 hours after the one before it: 3.5 in all
  CHECK_TEXT(report(&b), "{\"chg\":{\"ai\":15,\"aih\":4,\"ao\":1,\"aoh\":1}}");
  CHECK_TEXT(blockOf(b), NOTHING);
  // The next day goes on from the last read, and has what came while nobody read: 40 hours.
  for (int i = 0; i < 79; ++i) {
    b.miss();
  }
  b.add(12.6f, chargeTotal(123591));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ai\":120,\"aih\":40}}");
  b.add(12.6f, chargeTotal(123591));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ai\":120,\"aih\":41}}");  // 40.5: to the nearest
  // A day with less than an hour of one of them: that is part of the next one.
  b.add(12.6f, loadTotal(98780));
  CHECK_TEXT(report(&b), "{\"chg\":{\"ai\":120,\"aih\":41,\"ao\":14,\"aoh\":42}}");
  b.add(12.6f, chargeTotal(123601));
  b.stepMs = 1799000UL;
  b.add(12.6f, loadTotal(98783));
  CHECK_TEXT(report(&b), "{\"chg\":{\"ai\":10,\"aih\":1}}");
  b.add(12.6f, loadTotal(98785));
  CHECK_TEXT(report(&b), "{\"chg\":{\"ao\":5,\"aoh\":1}}");

  // A step that the controller cannot have made is none: its total was cleared, or another one
  // answers. The day keeps what it had, and goes on from the new total.
  Bench swapped;
  swapped.stepMs = 3600000UL;
  swapped.add(12.6f, chargeTotal(5000));
  swapped.add(12.6f, chargeTotal(5030));
  swapped.add(12.6f, chargeTotal(5029));
  CHECK_TEXT(blockOf(swapped), "{\"chg\":{\"ai\":30,\"aih\":1}}");
  swapped.add(12.6f, chargeTotal(5069));
  CHECK_TEXT(blockOf(swapped), "{\"chg\":{\"ai\":70,\"aih\":2}}");
  swapped.add(12.6f, chargeTotal(0));
  swapped.add(12.6f, chargeTotal(7));
  CHECK_TEXT(blockOf(swapped), "{\"chg\":{\"ai\":77,\"aih\":3}}");
  // It fell after ten hours without a change: the next step is of the hour since then.
  Bench rested;
  rested.stepMs = 36000000UL;
  rested.add(12.6f, chargeTotal(5000));
  rested.add(12.6f, chargeTotal(5000));
  rested.stepMs = 3600000UL;
  rested.add(12.6f, chargeTotal(0));
  rested.add(12.6f, chargeTotal(250));
  CHECK_TEXT(blockOf(rested), "{\"chg\":{\"ai\":0,\"aih\":10}}");
  // The first read is no step from nothing, and the next one is of the time since it, however long the
  // client ran before.
  for (uint32_t first : {0UL, 50UL}) {
    Bench late;
    late.ms = 36000000UL;
    late.stepMs = 3600000UL;
    late.add(12.6f, chargeTotal(first));
    CHECK_TEXT(blockOf(late), NOTHING);
    late.add(12.6f, chargeTotal(first + 250));
    CHECK_TEXT(blockOf(late), NOTHING);
  }
  // Up to 20 A all the time since the total last moved, and the tenth that the last read did not show.
  struct Step {
    uint32_t ms, tenths;
    bool counts;
  };
  for (const Step &c : {Step{3600000UL, 201, true}, Step{3600000UL, 202, false}, Step{30000UL, 2, true}, Step{30000UL, 3, false},
                        Step{0, 1, true}, Step{0, 2, false}, Step{86400000UL, 4801, true}, Step{86400000UL, 4802, false},
                        Step{0xFFFFFFFFul, 238610, true}, Step{0xFFFFFFFFul, 238611, false}}) {
    Bench one;
    one.stepMs = 7200000UL;
    one.add(12.6f, chargeTotal(990));
    one.add(12.6f, chargeTotal(1000));  // ten in two hours, so that there is a figure
    one.stepMs = c.ms;
    one.add(12.6f, chargeTotal(1000 + c.tenths));
    const uint64_t dayMs = 7200000ull + (c.counts ? c.ms : 0);
    CHECK_TEXT(blockOf(one), "{\"chg\":{\"ai\":" + std::to_string(10 + (c.counts ? c.tenths : 0)) +
                                 ",\"aih\":" + std::to_string((dayMs + 1800000ull) / 3600000ull) + "}}");
  }
  // A controller that brings its totals up to date only once an hour, for a client that reads them
  // every six minutes: 15 A all day.
  Bench coarse;
  coarse.stepMs = 360000UL;
  for (int i = 0; i <= 240; ++i) {
    coarse.add(12.6f, chargeTotal(5000 + (uint32_t)(i / 10) * 150));
  }
  CHECK_TEXT(blockOf(coarse), "{\"chg\":{\"ai\":3600,\"aih\":24}}");
  coarse.add(12.6f, chargeTotal(5000 + 25 * 150));  // the next hour's in the sixth minute of it: too soon
  CHECK_TEXT(blockOf(coarse), "{\"chg\":{\"ai\":3600,\"aih\":24}}");

  // More than any controller of ours has counted is no total, as the two words the wrong way round:
  // the next one goes on from the one before it.
  Bench odd;
  odd.stepMs = 3600000UL;
  for (const auto &total : {chargeTotal, loadTotal}) {
    odd.add(12.6f, total(TOTAL_TENTHS_MAX - 10));
    odd.add(12.6f, total(TOTAL_TENTHS_MAX + 1));
    odd.add(12.6f, total(0xFFFFFFFFul));
    odd.add(12.6f, total(TOTAL_TENTHS_MAX));
  }
  CHECK_TEXT(blockOf(odd), "{\"chg\":{\"ai\":10,\"aih\":3,\"ao\":10,\"aoh\":3}}");

  // An hour to the millisecond is an hour, of however many reads, and a millisecond less is none. The
  // time between the reads is counted in whole milliseconds: as fractions of an hour, twelve times five
  // minutes came to a hair under one.
  for (const uint32_t stepMs : {1800000UL, 300000UL, 60000UL, 30000UL, 12000UL}) {
    for (const uint32_t shortMs : {0UL, 1UL}) {
      Bench exact;
      exact.stepMs = stepMs;
      const uint32_t steps = 3600000UL / stepMs;
      for (uint32_t i = 0; i < steps; ++i) {
        exact.add(12.6f, chargeTotal(5000 + i));
      }
      CHECK_TEXT(blockOf(exact), NOTHING);
      exact.stepMs = stepMs - shortMs;
      exact.add(12.6f, chargeTotal(5000 + steps));
      CHECK_TEXT(blockOf(exact), shortMs == 0 ? "{\"chg\":{\"ai\":" + std::to_string(steps) + ",\"aih\":1}}" : NOTHING);
      // The half hour that the hours are told to the nearest by, as exactly: a millisecond short of
      // an hour and a half, and then all of it.
      exact.stepMs = 1800000UL - 1 + shortMs;
      exact.add(12.6f, chargeTotal(5000 + steps));
      CHECK_TEXT(blockOf(exact), "{\"chg\":{\"ai\":" + std::to_string(steps) + ",\"aih\":1}}");
      exact.stepMs = 1;
      exact.add(12.6f, chargeTotal(5000 + steps));
      CHECK_TEXT(blockOf(exact), "{\"chg\":{\"ai\":" + std::to_string(steps) + ",\"aih\":2}}");
      // The next day begins at nothing: its hour is as exact.
      CHECK_TEXT(report(&exact), "{\"chg\":{\"ai\":" + std::to_string(steps) + ",\"aih\":2}}");
      exact.stepMs = 3600000UL - 1;
      exact.add(12.6f, chargeTotal(5000 + steps));
      CHECK_TEXT(blockOf(exact), NOTHING);
      exact.stepMs = 1;
      exact.add(12.6f, chargeTotal(5000 + steps));
      CHECK_TEXT(blockOf(exact), "{\"chg\":{\"ai\":0,\"aih\":1}}");
    }
  }
}

// Clients that poll as slowly as once an hour, on lines that lose some of the polls, and whose
// counters run evenly: a report says what came in the hours that it names, and the reports together
// have all that came, once.
static void testAmpHoursOfSlowClients() {
  unsigned long figures = 0, otherHours = 0;
  for (int run = 0; run < 400; ++run) {
    FakeBus bus;
    fill(&bus);
    Rounds rounds;
    Bench b;
    b.stepMs = (1 + randomBelow(12)) * 300000UL;
    b.ms = randomBelow(0xFFFFFFFFu);
    const uint32_t perHour[2] = {1 + randomBelow(150), 1 + randomBelow(150)};
    uint32_t first[2] = {0, 0}, last[2] = {0, 0}, sum[2] = {0, 0};  // the totals that were read, and what the reports have
    double sec = 0.0;
    for (int day = 0; day < 10;) {
      sec += b.stepMs / 1000.0;
      for (int i = 0; i < 2; ++i) {
        const uint32_t total = 66000 + (uint32_t)(sec * perHour[i] / 3600.0);
        bus.words[i == 0 ? 0x17 : 0x1F] = (uint16_t)(total >> 16);
        bus.words[i == 0 ? 0x18 : 0x20] = (uint16_t)total;
      }
      if (randomBelow(5) == 0) {
        b.miss();
      } else {
        bus.asked.clear();
        const Reads reads = readRound(&rounds, &bus);
        for (int i = 0; i < 2; ++i) {
          if (i == 0 ? reads.hasCharge : reads.hasLoad) {
            last[i] = i == 0 ? reads.chargeTenths : reads.loadTenths;
            first[i] = first[i] == 0 ? last[i] : first[i];
          }
        }
        b.add(12.6f, reads);
      }
      if (sec >= (day + 1) * 86400.0) {
        JsonDocument doc;
        b.watch.writeDay(doc.to<JsonObject>(), true);
        b.watch.finishDay();
        for (int i = 0; i < 2; ++i) {
          const uint32_t tenths = doc["chg"][i == 0 ? "ai" : "ao"] | 0ul, hours = doc["chg"][i == 0 ? "aih" : "aoh"] | 0ul;
          if (hours > 0) {
            CHECK(fabs((double)tenths - (double)perHour[i] * hours) <= perHour[i] * 0.5 + 1.0);  // to half an hour, and a tenth
            sum[i] += tenths;
            CHECK_NUM(sum[i], last[i] - first[i]);
            ++figures;
            otherHours += hours != 24 ? 1 : 0;
          }
        }
        ++day;
      }
    }
  }
  CHECK(figures > 7000 && otherHours > 1000);
  if (figures <= 7000 || otherHours <= 1000) {
    printf("slow clients: %lu figures, %lu of other than 24 hours\n", figures, otherHours);
  }
}

static void testSweeps() {
  Bench b;
  // The first one read can be of any day.
  b.add(13.0f, sweep(17.0f, 60.0f, 21.0f));
  b.add(13.0f, sweep(17.0f, 60.0f, 21.0f));
  CHECK_TEXT(blockOf(b), NOTHING);
  b.add(13.0f, sweep(16.8f, 20.0f, 20.6f));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"pm\":20,\"vmp\":16.8,\"voc\":20.6}}");
  // The best of the day, with its own voltages.
  b.add(13.0f, sweep(17.2f, 48.0f, 21.2f));
  b.add(13.0f, sweep(16.9f, 47.9f, 20.9f));
  CHECK_TEXT(report(&b), "{\"chg\":{\"pm\":48,\"vmp\":17.2,\"voc\":21.2}}");
  // One that stays there overnight, or all of a grey day without another, is not of the new day.
  for (int i = 0; i < 30; ++i) {
    b.add(13.0f, sweep(16.9f, 47.9f, 20.9f));
  }
  CHECK_TEXT(blockOf(b), NOTHING);
  b.add(13.0f, sweep(15.0f, 0.0f, 18.0f));  // a sweep in the dusk, with no power
  CHECK_TEXT(report(&b), "{\"chg\":{\"pm\":0,\"vmp\":15,\"voc\":18}}");
  // No sweep: all zero, a voltage above that without load, and one no panel of ours gives.
  b.add(13.0f, sweep(0.0f, 0.0f, 0.0f));
  b.add(13.0f, sweep(19.5f, 40.0f, 18.0f));
  b.add(13.0f, sweep(17.0f, 40.0f, 95.0f));
  CHECK_TEXT(blockOf(b), NOTHING);
  b.add(13.0f, sweep(18.5f, 40.0f, 18.0f));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"pm\":40,\"vmp\":18.5,\"voc\":18}}");
  Bench close;
  close.add(13.0f, sweep(17.0f, 60.0f, 21.0f));
  close.add(13.0f, sweep(19.1f, 40.0f, 18.0f));
  CHECK_TEXT(blockOf(close), NOTHING);
  close.add(13.0f, sweep(18.9f, 39.0f, 18.0f));
  CHECK_TEXT(blockOf(close), "{\"chg\":{\"pm\":39,\"vmp\":18.9,\"voc\":18}}");
  // It is a day's figure: the link that is down now does not take it away.
  CHECK_TEXT(blockOf(b, false), "{\"chg\":{\"pm\":40,\"vmp\":18.5,\"voc\":18}}");
}

static void testTemperatures() {
  Bench b;
  b.add(12.6f, temps(21, 18, 0x80));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ta\":[18,18],\"th\":21}}");
  b.add(12.6f, temps((uint8_t)-3, (uint8_t)-5, 0x80));
  b.add(12.6f, temps(41, 30, 25));
  b.add(12.6f, temps(40, 29, (uint8_t)-1));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ta\":[-5,30],\"th\":41,\"tb\":[-1,25]}}");
  // Beyond what the controller stands: no temperature.
  b.add(12.6f, temps(121, (uint8_t)-41, 127));
  CHECK_TEXT(report(&b), "{\"chg\":{\"ta\":[-5,30],\"th\":41,\"tb\":[-1,25]}}");
  b.add(12.6f, temps(120, (uint8_t)-40, 120));
  CHECK_TEXT(report(&b, false), "{\"chg\":{\"ta\":[-40,-40],\"th\":120,\"tb\":[120,120]}}");
  CHECK_TEXT(blockOf(b), NOTHING);
  // Each day begins with its own first reading, whatever the one before had, and grows both ways.
  b.add(12.6f, temps((uint8_t)-20, (uint8_t)-20, (uint8_t)-20));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ta\":[-20,-20],\"th\":-20,\"tb\":[-20,-20]}}");
  b.add(12.6f, temps((uint8_t)-19, (uint8_t)-18, (uint8_t)-17));
  b.add(12.6f, temps((uint8_t)-21, (uint8_t)-22, (uint8_t)-23));
  CHECK_TEXT(report(&b), "{\"chg\":{\"ta\":[-22,-18],\"th\":-19,\"tb\":[-23,-17]}}");
  b.add(12.6f, temps(30, 30, 30));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ta\":[30,30],\"th\":30,\"tb\":[30,30]}}");
  // A day that is held over, as its report went out without it, goes on as it was (holdDayOver()): the
  // next report has all of it.
  b.add(12.6f, temps(31, 29, 30));
  JsonDocument held;
  b.watch.writeDay(held.to<JsonObject>(), true);
  CHECK_TEXT(jsonOf(held), "{\"chg\":{\"ta\":[29,30],\"th\":31,\"tb\":[30,30]}}");
  b.watch.holdDayOver();
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ta\":[29,30],\"th\":31,\"tb\":[30,30]}}");
  b.add(12.6f, temps(33, 28, 30));
  CHECK_TEXT(report(&b), "{\"chg\":{\"ta\":[28,30],\"th\":33,\"tb\":[30,30]}}");
  b.add(12.6f, temps(30, 30, 30));
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ta\":[30,30],\"th\":30,\"tb\":[30,30]}}");
  // Each counts by itself, where the charger gave it.
  static const char *const EACH[8] = {"",
                                      "\"th\":7",
                                      "\"ta\":[8,8]",
                                      "\"ta\":[8,8],\"th\":7",
                                      "\"tb\":[9,9]",
                                      "\"th\":7,\"tb\":[9,9]",
                                      "\"ta\":[8,8],\"tb\":[9,9]",
                                      "\"ta\":[8,8],\"th\":7,\"tb\":[9,9]"};
  for (unsigned given = 0; given < 8; ++given) {
    Reads r = temps(7, 8, 9);
    r.hasHeatsink = (given & 1u) != 0;
    r.hasAmbient = (given & 2u) != 0;
    r.hasRemote = (given & 4u) != 0;
    Bench one;
    one.add(12.6f, r);
    CHECK_TEXT(blockOf(one), given == 0 ? NOTHING : std::string("{\"chg\":{") + EACH[given] + "}}");
  }
}

// A client's day as a whole, read by the rounds.
static void testBlock() {
  FakeBus bus;
  fill(&bus);
  bus.words[0x1A] = 1;
  bus.words[0x1C] = 3768;  // 11.50 V, the factory's cut-off, as the controller at the Silas site gives it
  bus.words[0x12] = bus.words[0x1B] = bus.words[0x23] = 0;
  bus.words[0x24] = 1;
  bus.words[0x2F] = bus.words[0x30] = bus.words[0x31] = 0;
  bus.words[0x32] = 1;
  Bench b;
  Rounds rounds;
  for (int poll = 0; poll < 1440; ++poll) {
    const float sun = poll > 700 && poll < 1000 ? 1.0f : 0.0f;
    if (sun > 0.0f && poll % 10 == 0) {
      bus.words[0x28] = rawVolts(17.1f);
      bus.words[0x29] = rawWatts(30.0f + (float)(poll % 200) * 0.1f);
      bus.words[0x2A] = rawVolts(21.3f);
    }
    bus.words[0x18] = (uint16_t)(0x0203 + (poll < 700 ? 0 : poll < 1000 ? poll - 700 : 300) / 4);
    bus.words[0x20] = (uint16_t)(5000 + poll / 86);
    bus.asked.clear();
    b.add(12.6f, readRound(&rounds, &bus));
  }
  CHECK_TEXT(b.take(), "");
  CHECK_TEXT(report(&b), "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,1],\"ai\":75,\"aih\":24,\"ao\":16,\"aoh\":24,\"pm\":49,"
                         "\"vmp\":17.1,\"voc\":21.3,\"ta\":[-10,-10],\"th\":23}}");
  // Another one before the next poll: the day has nothing yet.
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ls\":1,\"lvd\":11.5}}");
  // Near the cut-off, and off at it.
  b.polls(2, 11.6f, ON, 11.5f);
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ls\":1,\"cut\":1,\"lvd\":11.5}}");
  b.poll(11.2f, WARNING, 11.12f);
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ls\":2,\"cut\":1,\"lvd\":11.12}}");
  b.poll(11.0f, OFF, 11.12f);
  CHECK_TEXT(blockOf(b), "{\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.12}}");
  // Then off for another reason, or starting up: that is not at the cut-off any more. LOAD that is on
  // again after it is still told of, as is a battery that is clear of the cut-off after it.
  for (uint8_t before : {ON, OFF}) {
    for (uint8_t other : {LOAD_STATE_START, LOAD_STATE_FAULT, LOAD_STATE_DISCONNECT}) {
      Bench o;
      o.polls(2, 11.2f, before, 11.12f);
      CHECK_TEXT(o.take(), before == OFF ? "load_cut " : "load_cut_near ");
      o.poll(11.2f, other, 11.12f);
      CHECK_TEXT(blockOf(o), "{\"chg\":{\"ls\":" + std::to_string(other) + ",\"lvd\":11.12}}");
      CHECK_NUM(o.watch.cut(), before == OFF ? CUT_OFF : CUT_NEAR);
      o.polls(LASTS, 12.8f, ON, 11.12f);
      CHECK_TEXT(o.take(), before == OFF ? "load_on " : "load_cut_clear ");
      CHECK_TEXT(blockOf(o), "{\"chg\":{\"ls\":1,\"lvd\":11.12}}");
    }
  }
  // An old block, or something else, of that name is not left in place.
  JsonDocument doc;
  doc["chg"] = "old";
  Watch().writeDay(doc.as<JsonObject>(), true);
  CHECK_TEXT(jsonOf(doc), NOTHING);
}

// A charger that refuses one of its registers, or never answers at it: the report has all the rest.
static void testBlockWithoutARegister() {
  struct Part {
    std::set<uint16_t> of;
    std::vector<const char *> without;  // what the report lacks then
  };
  static const Part PARTS[] = {
      {{}, {}},
      {{0x1A}, {"ls"}},
      {{0x1C}, {"lvd"}},
      {{0x12, 0x1B, 0x23, 0x24, 0x2F, 0x30, 0x31, 0x32}, {}},  // "flt" gets its mark
      {{0x28, 0x29, 0x2A}, {"pm", "vmp", "voc"}},
      {{0x0D}, {"th"}},
      {{0x0F}, {"ta"}},
      {{0x10}, {"tb"}},
      {{0x17, 0x18}, {"ai", "aih"}},
      {{0x1F, 0x20}, {"ao", "aoh"}},
  };
  for (const Part &part : PARTS) {
    std::vector<uint16_t> each(part.of.begin(), part.of.end());
    if (each.empty()) {
      each.push_back(0xFFFF);  // none: the whole block
    }
    for (int run = 0; run < 2 * (int)each.size(); ++run) {
      const uint16_t address = each[(size_t)run / 2];
      const bool refused = run % 2 == 0;
      FakeBus bus;
      fill(&bus);
      bus.words[0x1C] = rawVolts(11.5f);
      bus.words[0x12] = bus.words[0x1B] = bus.words[0x23] = bus.words[0x2F] = bus.words[0x30] = bus.words[0x31] = 0;
      bus.words[0x24] = bus.words[0x32] = SS_ALARM_RTS_DISCONNECTED;
      bus.words[0x10] = 7;
      (refused ? bus.refused : bus.silent).insert(address);
      Bench b;
      Rounds rounds;
      std::vector<int> chargeAt, loadAt;  // the polls that read the totals
      for (int poll = 0; poll < 200; ++poll) {
        bus.words[0x28] = rawVolts(17.1f);
        bus.words[0x29] = rawWatts(30.0f + (float)(poll / 50));
        bus.words[0x2A] = rawVolts(21.3f);
        bus.words[0x18] = (uint16_t)(1000 + poll);
        bus.words[0x20] = (uint16_t)(2000 + poll / 2);
        const Reads reads = readRound(&rounds, &bus);
        if (reads.hasCharge) {
          chargeAt.push_back(poll);
        }
        if (reads.hasLoad) {
          loadAt.push_back(poll);
        }
        b.add(12.6f, reads);
      }
      CHECK_TEXT(b.take(), "charger_fault ");
      JsonDocument want;
      deserializeJson(want, "{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,4],\"ai\":0,\"aih\":3,\"ao\":0,\"aoh\":3,\"pm\":33,\"vmp\":17.1,"
                            "\"voc\":21.3,\"ta\":[-10,-10],\"th\":23,\"tb\":[7,7]}");
      CHECK(chargeAt.empty() == (part.of.count(0x17) != 0) && loadAt.empty() == (part.of.count(0x1F) != 0));
      if (!chargeAt.empty()) {
        want["ai"] = chargeAt.back() - chargeAt.front();
      }
      if (!loadAt.empty()) {
        want["ao"] = loadAt.back() / 2 - loadAt.front() / 2;
      }
      for (const char *key : part.without) {
        want.remove(key);
      }
      JsonDocument got;
      b.watch.writeDay(got.to<JsonObject>(), true);
      CHECK_NUM(got["chg"]["fltp"] | 0, part.of.count(0x12) != 0 ? 1 : 0);
      got["chg"].remove("fltp");
      CHECK_TEXT(jsonOf(got["chg"]), jsonOf(want));
    }
  }
}

// ---------------------------------------------------------------------------------------------
// The alarm's note and its text
// ---------------------------------------------------------------------------------------------

// An alarm's text in a room of `size` characters, a text message's unless another is given. Nothing
// is written before the room or after it.
static std::string textOf(const Alert &alert, const char *site, size_t size = ALERT_SMS_MAX) {
  std::vector<char> out(8 + size + 8, '#');
  describeAlert(alert, site, out.data() + 8, size);
  bool kept = true;
  for (size_t i = 0; i < 8; ++i) {
    kept = kept && out[i] == '#' && out[8 + size + i] == '#';
  }
  CHECK(kept);
  return size > 0 ? out.data() + 8 : "";
}

static void testNotes() {
  Bench b;
  b.polls(2, 11.65f, ON, 11.5f);
  JsonDocument doc;
  writeAlert(EVENT_NEAR, b.watch, doc.to<JsonObject>());
  CHECK_TEXT(jsonOf(doc), "{\"alert\":\"load_cut_near\",\"lvd\":11.5,\"bv\":11.65}");
  b.sends = false;
  b.add(11.654f, liveFaults(SS_ARRAY_FAULT_SOFTWARE, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_HOT | SS_ALARM_P12));
  writeAlert(EVENT_FAULT, b.watch, doc.to<JsonObject>());
  CHECK_TEXT(jsonOf(doc), "{\"alert\":\"charger_fault\",\"flt\":[4,2,0],\"bv\":11.65}");  // not those that raise none
  writeAlert(EVENT_CUT, Watch(), doc.to<JsonObject>());
  CHECK_TEXT(jsonOf(doc), "{\"alert\":\"load_cut\",\"bv\":0}");  // no poll was: the server takes no such voltage

  for (uint8_t event = EVENT_NEAR; event <= EVENT_FAULT; ++event) {
    const Alert a = sentAlert((Event)event, b.watch);
    CHECK(fabsf(a.batteryVolts - 11.65f) < 0.001f);
    CHECK((a.cutoffVolts > 0.0f) == (event != EVENT_FAULT));
    CHECK_NUM(a.faults, event == EVENT_FAULT ? conditionsOf(words(SS_ARRAY_FAULT_SOFTWARE, SS_LOAD_FAULT_OVERCURRENT, 0), true) : 0);
  }

  // Other solar alarms are not the charger's own, and values that cannot be one are not taken.
  Alert a;
  for (const char *json : {"{\"alert\":\"battery_low\"}", "{\"alert\":\"no_charge\"}", "{\"alert\":\"fault\"}", "{\"alert\":\"\"}",
                           "{\"alert\":3}", "{}", "{\"alert\":\"load_cut_nea\"}", "{\"alert\":\"load_cut_nearer\"}"}) {
    deserializeJson(doc, json);
    CHECK(!readAlert(doc.as<JsonObjectConst>(), &a));
    CHECK_NUM(a.event, EVENT_NONE);
  }
  deserializeJson(doc, "{\"alert\":\"load_cut_near\",\"bv\":\"x\",\"lvd\":4.9,\"flt\":[1,2]}");
  CHECK(readAlert(doc.as<JsonObjectConst>(), &a));
  CHECK(a.batteryVolts == 0.0f && a.cutoffVolts == 0.0f && a.faults == 0);
  deserializeJson(doc, "{\"alert\":\"load_cut_near\",\"bv\":40.1,\"lvd\":1e39}");
  CHECK(readAlert(doc.as<JsonObjectConst>(), &a));
  CHECK(a.batteryVolts == 0.0f && a.cutoffVolts == 0.0f);
  deserializeJson(doc, "{\"alert\":\"load_cut_near\",\"bv\":5,\"lvd\":40}");
  CHECK(readAlert(doc.as<JsonObjectConst>(), &a));
  CHECK(a.batteryVolts == 5.0f && a.cutoffVolts == 40.0f);
  for (const char *json : {"{\"alert\":\"charger_fault\",\"flt\":[1,2,-3]}", "{\"alert\":\"charger_fault\",\"flt\":[1,2,3,4]}",
                           "{\"alert\":\"charger_fault\",\"flt\":[65536,2,3]}", "{\"alert\":\"charger_fault\",\"flt\":{}}"}) {
    deserializeJson(doc, json);
    CHECK(readAlert(doc.as<JsonObjectConst>(), &a));
    CHECK_NUM(a.faults, 0);
  }
}

static Alert alertOf(Event event, float battery, float cutoff, const Words &faults = words(0, 0, 0)) {
  Alert a;
  a.event = event;
  a.batteryVolts = battery;
  a.cutoffVolts = cutoff;
  a.faults = conditionsOf(faults, false);
  return a;
}

static void testTexts() {
  CHECK_TEXT(textOf(alertOf(EVENT_NEAR, 11.68f, 11.5f), "Silas"),
             "Silas: battery 11.7V; at 11.5V the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.");
  CHECK_TEXT(textOf(alertOf(EVENT_NEAR, 0.0f, 11.5f), "Silas"),
             "Silas: at 11.5V the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.");
  CHECK_TEXT(textOf(alertOf(EVENT_NEAR, 11.68f, 0.0f), "Silas"),
             "Silas: battery 11.7V; the solar charger is about to switch its LOAD output off, and this TankAlarm with it if LOAD feeds it.");
  CHECK_TEXT(textOf(alertOf(EVENT_NEAR, 0.0f, 0.0f), "Silas"),
             "Silas: the solar charger is about to switch its LOAD output off, and this TankAlarm with it if LOAD feeds it.");
  CHECK_TEXT(textOf(alertOf(EVENT_CUT, 11.41f, 11.5f), "Silas"),
             "Silas: the solar charger switched its LOAD output off (battery 11.4V, cut-off 11.5V).");
  CHECK_TEXT(textOf(alertOf(EVENT_CUT, 11.41f, 0.0f), "Silas"),
             "Silas: the solar charger switched its LOAD output off (battery 11.4V).");
  CHECK_TEXT(textOf(alertOf(EVENT_CUT, 0.0f, 11.5f), "Silas"), "Silas: the solar charger switched its LOAD output off.");
  CHECK_TEXT(textOf(alertOf(EVENT_CLEAR, 12.1f, 11.5f), "Silas"),
             "Silas: battery 12.1V, clear of the solar charger's LOAD cut-off at 11.5V again.");
  CHECK_TEXT(textOf(alertOf(EVENT_CLEAR, 0.0f, 0.0f), "Silas"), "Silas: clear of the solar charger's LOAD cut-off again.");
  CHECK_TEXT(textOf(alertOf(EVENT_ON, 12.66f, 11.5f), "Silas"), "Silas: the solar charger's LOAD output is on again (battery 12.7V).");
  CHECK_TEXT(textOf(alertOf(EVENT_ON, 0.0f, 0.0f), "Silas"), "Silas: the solar charger's LOAD output is on again.");
  CHECK_TEXT(textOf(alertOf(EVENT_FAULT, 12.66f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0)), "Silas"),
             "Silas: the solar charger reports: overload on LOAD (battery 12.7V).");
  CHECK_TEXT(textOf(alertOf(EVENT_FAULT, 0.0f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, 0, SS_ALARM_MISWIRE | SS_ALARM_HOT)), "Silas"),
             "Silas: the solar charger reports: panel voltage too high, charger miswired.");
  CHECK_TEXT(textOf(alertOf(EVENT_FAULT, 12.66f, 0.0f), "Silas"), "Silas: the solar charger reports: a fault (battery 12.7V).");
  const Words all = words(SS_ARRAY_FAULT_KNOWN, SS_LOAD_FAULT_KNOWN, SS_ALARM_KNOWN);
  CHECK_TEXT(textOf(alertOf(EVENT_FAULT, 28.66f, 0.0f, all), "Silas"),
             "Silas: the solar charger reports: short circuit on LOAD, overload on LOAD, charger overheated, battery voltage too high, +10 more (battery 28.7V).");
  // An email has the room to name them all.
  CHECK_TEXT(textOf(alertOf(EVENT_FAULT, 28.66f, 0.0f, all), "Silas", ALERT_TEXT_MAX),
             "Silas: the solar charger reports: short circuit on LOAD, overload on LOAD, charger overheated, battery voltage too high, "
             "panel voltage too high, charge current too high, charging transistor shorted, LOAD transistor shorted, "
             "charger transistor open, charger miswired, charger software fault, charger temperature sensor failed, "
             "battery temperature sensor lost, battery temperature sensor miswired (battery 28.7V).");

  // Whole in the 160 characters of a text message, whatever the site's name, and in the smaller ones
  // not past the end. With the room of an email it says the same, but for the faults that a text
  // message only counts, and for a warning's long sentence where a text message has the short one.
  static const Words FAULTS[] = {words(0, 0, 0), words(0, SS_LOAD_FAULT_HEATSINK_HOT, 0), words(SS_ARRAY_FAULT_RTS_SHORTED, 0, SS_ALARM_RTS_MISWIRE), all};
  for (size_t length = 0; length <= 70; ++length) {
    const std::string site(length, 'n');
    for (uint8_t event = EVENT_NONE; event <= EVENT_FAULT; ++event) {
      for (int given = 0; given < 4; ++given) {
        for (const Words &faults : FAULTS) {
          const Alert a = alertOf((Event)event, given & 1 ? 28.88f : 0.0f, given & 2 ? 24.44f : 0.0f, faults);
          const std::string text = textOf(a, site.c_str());
          CHECK(text.size() < 160);
          CHECK_TEXT(text.substr(text.size() - 1), ".");
          CHECK_TEXT(text.substr(0, length < 47 ? length + 2 : 47), length < 47 ? site + ": " : site.substr(0, 47));
          const std::string mail = textOf(a, site.c_str(), ALERT_TEXT_MAX);
          const auto counts = [](const std::string &t) {
            return t.find(" more") != std::string::npos || t.find(" faults") != std::string::npos;
          };
          const bool shortened = text.find("is close to switching") != std::string::npos;
          CHECK(!counts(mail));
          CHECK(mail.find("is close to switching") == std::string::npos);
          if (counts(text)) {
            CHECK(event == EVENT_FAULT && (&faults == &FAULTS[3] || (&faults == &FAULTS[2] && length > 40)));
            CHECK(mail.size() > text.size());
          } else if (shortened) {
            CHECK(event == EVENT_NEAR && length > 30);
            CHECK(mail.size() >= 160 && mail.find(site + ": ") == 0);
            CHECK(mail.find("and this TankAlarm with it if LOAD feeds it.") != std::string::npos);
          } else {
            CHECK_TEXT(mail, text);
          }
          CHECK(counts(text) || event != EVENT_FAULT || &faults != &FAULTS[3]);
          if (length % 10 == 0) {
            for (size_t size = 1; size < 160; size += 7) {
              textOf(a, site.c_str(), size);
            }
          }
        }
      }
    }
  }

  // The longest text there is has room in ALERT_TEXT_MAX: every condition that raises an alarm by its
  // name, in the table's order, after a site's name of 47 characters and before the highest voltage
  // that a note can give (readAlert()).
  std::string names;
  uint32_t alerts = 0;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    if (CONDITIONS[i].alert) {
      names += (names.empty() ? "" : ", ") + std::string(CONDITIONS[i].name);
      alerts |= 1ul << i;
    }
  }
  Alert longest = alertOf(EVENT_FAULT, 40.0f, 0.0f);
  longest.faults = alerts;
  const std::string site47(47, 'W'), site70(70, 'W');
  const std::string whole = site47 + ": the solar charger reports: " + names + " (battery 40.0V).";
  CHECK(whole.size() < ALERT_TEXT_MAX);
  CHECK_TEXT(textOf(longest, site47.c_str(), ALERT_TEXT_MAX), whole);
  CHECK_TEXT(textOf(longest, site70.c_str(), ALERT_TEXT_MAX), whole);
  CHECK_TEXT(textOf(longest, site47.c_str(), whole.size() + 1), whole);  // the room that it needs, and no more
  CHECK(textOf(longest, site47.c_str(), whole.size()).find(" lost, +1 more (battery 40.0V).") != std::string::npos);
  longest.faults = 0xFFFFFFFFul;  // also the bits of the conditions that raise none, and of none at all
  CHECK_TEXT(textOf(longest, site47.c_str(), ALERT_TEXT_MAX), whole);

  // In any room: nothing is written past it, the text is whole (it ends as the alarm's text does) or
  // fills the room, and more room never names fewer faults. Any set of faults is named in the table's
  // order, with the count of those that have no room.
  uint32_t seed = 20261222u;
  const auto next = [&seed]() {
    seed = seed * 1664525u + 1013904223u;
    return seed >> 8;
  };
  for (int round = 0; round < 60; ++round) {
    Alert a = alertOf(EVENT_FAULT, round % 3 == 0 ? 0.0f : 12.34f, 0.0f);
    a.faults = round == 0 ? alerts : round == 1 ? 0 : alertsOf(next() & next());
    const std::string site(round % 4 == 0 ? 47 : next() % 20, 's');
    const std::string end = round % 3 == 0 ? "." : " (battery 12.3V).";
    std::vector<std::string> set;
    for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
      if (((a.faults >> i) & 1u) != 0) {
        set.push_back(CONDITIONS[i].name);
      }
    }
    const std::string head = site + ": the solar charger reports: ";
    size_t namedBefore = 0;
    for (size_t size = 1; size <= ALERT_TEXT_MAX; ++size) {
      const std::string text = textOf(a, site.c_str(), size);
      CHECK(text.size() < size);
      const bool ends = text.size() >= head.size() + end.size() && text.compare(text.size() - end.size(), end.size(), end) == 0;
      CHECK(ends || text.size() == size - 1);
      CHECK_TEXT(text.substr(0, head.size()), head.substr(0, text.size()));
      if (!ends) {
        continue;
      }
      // What is between the head and the end: the first names of the set, and the count of the others.
      const std::string middle = text.substr(head.size(), text.size() - head.size() - end.size());
      size_t named = 0;
      std::string want;
      while (named < set.size() && middle.compare(0, (want + (named > 0 ? ", " : "") + set[named]).size(),
                                                  want + (named > 0 ? ", " : "") + set[named]) == 0) {
        want += (named > 0 ? ", " : "") + set[named];
        ++named;
      }
      const size_t others = set.size() - named;
      if (set.empty()) {
        want = "a fault";
      } else if (others > 0) {
        want = named > 0 ? want + ", +" + std::to_string(others) + " more" : std::to_string(others) + " faults";
      }
      if (middle != want) {
        // No room for the count either, in under ten characters: then the words for no fault named.
        CHECK_NUM(named, 0);
        CHECK_TEXT(middle, "a fault");
        CHECK(size < head.size() + 10 + end.size());
        continue;
      }
      CHECK(named >= namedBefore);
      namedBefore = named;
      if (size == ALERT_TEXT_MAX) {
        CHECK_NUM(named, set.size());
      }
    }
  }
  // No room at all: nothing is written, before or after the place.
  for (uint8_t event = EVENT_NONE; event <= EVENT_FAULT; ++event) {
    longest.event = (Event)event;
    CHECK_TEXT(textOf(longest, "Silas", 0), "");
  }
}

// ---------------------------------------------------------------------------------------------
// The server's record of a client's charger
// ---------------------------------------------------------------------------------------------

static const uint32_t DAY = 86400UL;
static const uint32_t T0 = 1798000000UL;  // December 2026

static Record newRecord() {
  Record r;
  memset(&r, 0, sizeof(r));
  return r;
}
// What the site page gets, at `now` by the server's clock: 0, it is not set, and nothing is too old.
static std::string pageOf(const Record &r, uint32_t now = 0) {
  JsonDocument doc;
  writePage(r, now, doc.to<JsonObject>());
  return jsonOf(doc);
}
// An alarm that comes to the server, which sends its text and its email where it is to get them, of
// the faults with those that stand and were not told lately, or else holds it back, with the site that
// its note gives.
static bool tells(const Alert &a, uint32_t at, uint32_t now, Record *r, const char *site = "") {
  const bool news = wantsText(a, at, now, *r);
  hold(a, at, now, site, r);
  if (news) {
    Alert told = a;
    told.faults = standing(notTold(a.faults, now, *r), at, *r);
    noteTold(told, at, now, r);
  }
  return news;
}
// What the server held back and tells after a note: each event with its time, its voltage and its faults,
// and after an @ the site that its note gave, where it gave one. "" for nothing.
static std::string tellsLate(uint32_t now, Record *r) {
  std::string all;
  Alert a;
  uint32_t at;
  const char *heldSite = "";
  while (tellsHeld(now, &a, &at, &heldSite, r)) {
    a.faults = standing(notTold(a.faults, now, *r), at, *r);
    CHECK(a.event == EVENT_FAULT ? alertsOf(a.faults) != 0 : a.faults == 0);
    noteTold(a, at, now, r);
    char volts[16], named[200];
    snprintf(volts, sizeof(volts), " %.1f", (double)a.batteryVolts);
    nameConditions(a.faults, named, sizeof(named));
    all += (all.empty() ? "" : "; ") + (EVENT_NAMES[a.event] + (" " + std::to_string(at))) + volts;
    all += named[0] != '\0' ? std::string(" ") + named : "";
    all += heldSite[0] != '\0' ? std::string(" @") + heldSite : "";
  }
  return all;
}
// The notes of the held alarms of the faults that a fault still goes by, oldest first: each with its
// time in seconds after T0, its voltage, and after an @ its site, where it gave one. "" for none.
static std::string heldNotes(const Record &r) {
  std::string all;
  uint32_t after = 0;
  for (uint8_t n = 0; n < HELD_NOTES; ++n) {
    const HeldNote *next = nullptr;
    for (const HeldNote &note : r.faultHeld) {
      if (heldSince(note, r) > after && (next == nullptr || note.at < next->at)) {
        next = &note;
      }
    }
    if (next == nullptr) {
      break;
    }
    after = next->at;
    char one[80];
    snprintf(one, sizeof(one), "%s+%ld %.1f%s%s", all.empty() ? "" : "; ", (long)next->at - (long)T0, (double)next->batteryVolts,
             next->site[0] != '\0' ? " @" : "", next->site);
    all += one;
  }
  return all;
}
// A daily report of time `at`, by its solar block. True where it is the newest one.
static bool dayOf(Record *r, uint32_t at, const char *json) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
  const uint32_t before = r->dayAt;
  noteDay(doc["chg"], at, r);
  CHECK(r->dayAt == before || r->dayAt == at);
  return r->dayAt != before;
}

static void testRecordOfAlarms() {
  Record r = newRecord();
  CHECK_TEXT(pageOf(r), "{}");
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.5f), T0, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798000000,\"ls\":1,\"cut\":1,\"lvd\":11.5}}");
  noteAlert(alertOf(EVENT_CUT, 11.4f, 11.6f), T0 + 60, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798000060,\"ls\":3,\"cut\":2,\"lvd\":11.6}}");
  // One that comes late says nothing new of LOAD, nor of its cut-off.
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 12.0f), T0 + 59, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798000060,\"ls\":3,\"cut\":2,\"lvd\":11.6}}");
  // One without a cut-off says that the client knows none by then, and the page has none either, also
  // when an older one comes after it.
  noteAlert(alertOf(EVENT_CUT, 11.4f, 0.0f), T0 + 90, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798000090,\"ls\":3,\"cut\":2}}");
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.7f), T0 + 80, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798000090,\"ls\":3,\"cut\":2}}");
  noteAlert(alertOf(EVENT_ON, 12.7f, 11.6f), T0 + 7200, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798007200,\"ls\":1,\"lvd\":11.6}}");
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.5f), T0 + 8000, &r);
  noteAlert(alertOf(EVENT_CLEAR, 12.7f, 11.5f), T0 + 9000, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798009000,\"ls\":1,\"lvd\":11.5}}");
  // Of the same second, the one that comes after the other counts.
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.5f), T0 + 9000, &r);
  CHECK_NUM(r.cut, CUT_NEAR);
  // Faults say nothing of LOAD, and add up until a daily report. While no report has had all of them there
  // may be others.
  noteAlert(alertOf(EVENT_FAULT, 12.7f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0)), T0 + 9500, &r);
  noteAlert(alertOf(EVENT_FAULT, 12.7f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0)), T0 + 9400, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798009500,\"ls\":1,\"cut\":1,\"lvd\":11.5,\"flt\":\"overload on LOAD, panel voltage too high\",\"al\":1,\"fltp\":1}}");
  // (A report without a block for the charger says nothing of it: testDayWithoutAWord().)
  const std::string before = pageOf(r);
  noteDay(JsonObjectConst(), T0 + 9600, &r);
  CHECK_TEXT(pageOf(r), before);
  CHECK(dayOf(&r, T0 + 9600, "{\"chg\":{}}"));
  noteAlert(alertOf(EVENT_FAULT, 12.7f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0)), T0 + 9700, &r);
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798009700,\"flt\":\"overload on LOAD\",\"al\":1,\"fltp\":1}}");
  CHECK(dayOf(&r, T0 + 9800, "{\"chg\":{\"flt\":[0,2,0]}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798009800,\"flt\":\"overload on LOAD\",\"al\":1}}");
}

static void testRecordOfDays() {
  Record r = newRecord();
  CHECK(!dayOf(&r, T0 - 60, "{}"));
  CHECK(!dayOf(&r, T0 - 50, "{\"chg\":7}"));
  CHECK_TEXT(pageOf(r), "{}");
  const char *day = "{\"chg\":{\"ls\":1,\"lvd\":11.12,\"flt\":[0,0,1],\"ai\":66126,\"ao\":5016,\"pm\":49,\"vmp\":17.1,\"voc\":21.3,"
                    "\"ta\":[-10,4],\"th\":23,\"tb\":[2,9]}}";
  CHECK(dayOf(&r, T0, day));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798000000,\"ls\":1,\"lvd\":11.12,\"flt\":\"\",\"pm\":49,\"vmp\":17.1,\"voc\":21.3,\"ta\":[-10,4],\"th\":23,\"tb\":[2,9]}}");
  // The same report again, and an older one.
  const std::string page = pageOf(r);
  CHECK(!dayOf(&r, T0, day));
  CHECK_TEXT(pageOf(r), page);
  CHECK(!dayOf(&r, T0 - DAY, "{\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.9,\"flt\":[1,1,0],\"pm\":70,\"vmp\":18,\"voc\":22,"
                             "\"ta\":[1,2],\"th\":3,\"tb\":[4,5]}}"));
  CHECK_TEXT(pageOf(r), page);
  // The next day takes the place of all of it, also of what it could not say.
  CHECK(dayOf(&r, T0 + DAY, "{\"chg\":{\"flt\":[0,2,0]}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798086400,\"flt\":\"overload on LOAD\",\"al\":1}}");
  CHECK(dayOf(&r, T0 + 2 * DAY, "{\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.4}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798172800,\"ls\":3,\"cut\":2,\"lvd\":11.4}}");
  CHECK(dayOf(&r, T0 + 3 * DAY, "{\"chg\":{\"ls\":1,\"flt\":[32,0,0]}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798259200,\"ls\":1,\"flt\":\"restart due for new settings\"}}");
  // What cannot be one is not taken.
  CHECK(dayOf(&r, T0 + 4 * DAY, "{\"chg\":{\"ls\":6,\"cut\":1,\"lvd\":99,\"flt\":[1,2],\"pm\":2000,\"vmp\":17,\"voc\":20,\"ta\":[5,-5],\"th\":-90,"
                                "\"tb\":[1,300]}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798345600}}");
  CHECK(dayOf(&r, T0 + 5 * DAY, "{\"chg\":{\"ls\":\"1\",\"cut\":3,\"flt\":[516,2,0],\"pm\":\"x\",\"voc\":-1,\"ta\":[5],\"th\":2.5}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798432000,\"flt\":\"overload on LOAD\",\"al\":1,\"fltp\":1}}");

  // A report beside an alarm that is newer than it: the alarm's word stands, the rest is taken.
  Record late = newRecord();
  noteAlert(alertOf(EVENT_CUT, 11.4f, 11.5f), T0 + 100, &late);
  noteAlert(alertOf(EVENT_FAULT, 11.4f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0)), T0 + 100, &late);
  CHECK(dayOf(&late, T0, "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0],\"th\":20}}"));
  CHECK_TEXT(pageOf(late), "{\"chg\":{\"at\":1798000100,\"ls\":3,\"cut\":2,\"lvd\":11.5,\"flt\":\"short circuit on LOAD\",\"al\":1,\"th\":20}}");
  // An alarm of before the report that comes after it: the report had it.
  noteAlert(alertOf(EVENT_FAULT, 11.4f, 0.0f, words(SS_ARRAY_FAULT_SOFTWARE, 0, 0)), T0 - 100, &late);
  CHECK(pageOf(late).find("software") == std::string::npos);
  // And of LOAD: the report's word is the later one, and no text says otherwise.
  Record behind = newRecord();
  CHECK(dayOf(&behind, T0, "{\"chg\":{\"ls\":1,\"lvd\":11.5}}"));
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.4f), T0 - 100, &behind);
  CHECK_TEXT(pageOf(behind), "{\"chg\":{\"at\":1798000000,\"ls\":1,\"lvd\":11.5}}");
  CHECK(!tells(alertOf(EVENT_NEAR, 11.6f, 11.4f), T0 - 100, T0 + 60, &behind));
  // One of the report's own second is taken, whichever comes first. Of LOAD, the last one that comes.
  noteAlert(alertOf(EVENT_FAULT, 11.4f, 0.0f, words(SS_ARRAY_FAULT_SOFTWARE, 0, 0)), T0, &late);
  CHECK(pageOf(late).find("\"flt\":\"short circuit on LOAD, charger software fault\"") != std::string::npos);
  Record same = newRecord();
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.5f), T0, &same);
  noteAlert(alertOf(EVENT_FAULT, 11.6f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0)), T0, &same);
  CHECK(dayOf(&same, T0, "{\"chg\":{\"ls\":3,\"cut\":2,\"lvd\":11.4,\"flt\":[0,2,0]}}"));
  CHECK_TEXT(pageOf(same), "{\"chg\":{\"at\":1798000000,\"ls\":3,\"cut\":2,\"lvd\":11.4,\"flt\":\"short circuit on LOAD, overload on LOAD\",\"al\":1}}");
  // A report that did not read the faults: they are not known, and the next alarm names its own alone.
  CHECK(dayOf(&same, T0 + DAY, "{\"chg\":{\"ls\":1}}"));
  CHECK_TEXT(pageOf(same), "{\"chg\":{\"at\":1798086400,\"ls\":1}}");
  noteAlert(alertOf(EVENT_FAULT, 11.6f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0)), T0 + DAY + 60, &same);
  CHECK_TEXT(pageOf(same), "{\"chg\":{\"at\":1798086460,\"ls\":1,\"flt\":\"short circuit on LOAD\",\"al\":1,\"fltp\":1}}");
  // One that read only some: what it saw, and the mark. Without any fault it is as one that read none.
  CHECK(dayOf(&same, T0 + 2 * DAY, "{\"chg\":{\"ls\":1,\"flt\":[0,2,0],\"fltp\":1}}"));
  CHECK_TEXT(pageOf(same), "{\"chg\":{\"at\":1798172800,\"ls\":1,\"flt\":\"overload on LOAD\",\"al\":1,\"fltp\":1}}");
  CHECK(dayOf(&same, T0 + 3 * DAY, "{\"chg\":{\"ls\":1,\"flt\":[0,0,1],\"fltp\":1}}"));
  CHECK_TEXT(pageOf(same), "{\"chg\":{\"at\":1798259200,\"ls\":1}}");
  CHECK(dayOf(&same, T0 + 4 * DAY, "{\"chg\":{\"ls\":1,\"flt\":[0,0,32],\"fltp\":1}}"));
  CHECK_TEXT(pageOf(same), "{\"chg\":{\"at\":1798345600,\"ls\":1,\"flt\":\"charger hot\",\"fltp\":1}}");
  CHECK(dayOf(&same, T0 + 5 * DAY, "{\"chg\":{\"ls\":1,\"flt\":[0,0,1]}}"));
  CHECK_TEXT(pageOf(same), "{\"chg\":{\"at\":1798432000,\"ls\":1,\"flt\":\"\"}}");

  // LOAD's states from the first to the last, near the cut-off or not, and a cut-off never read.
  // One of a controller that starts up says nothing of LOAD.
  Record states = newRecord();
  CHECK(dayOf(&states, T0, "{\"chg\":{\"ls\":0,\"cut\":1}}"));
  CHECK_TEXT(pageOf(states), "{\"chg\":{\"at\":1798000000}}");
  CHECK_NUM(loadAt(states), 0);
  CHECK(dayOf(&states, T0 + 1, "{\"chg\":{\"ls\":5}}"));
  CHECK_TEXT(pageOf(states), "{\"chg\":{\"at\":1798000001,\"ls\":5}}");
  CHECK(dayOf(&states, T0 + 2, "{\"chg\":{\"ls\":1,\"cut\":3}}"));
  CHECK_TEXT(pageOf(states), "{\"chg\":{\"at\":1798000002,\"ls\":1}}");
  CHECK(dayOf(&states, T0 + 3, "{\"chg\":{\"cut\":1}}"));
  CHECK_TEXT(pageOf(states), "{\"chg\":{\"at\":1798000003}}");
  CHECK_NUM(states.cut, CUT_NONE);
  // Whatever the newest one says of LOAD counts, and not what an older one said that comes after it.
  for (int newest = LOAD_STATE_START; newest <= LOAD_STATE_DISCONNECT; ++newest) {
    for (int older = LOAD_STATE_START; older <= LOAD_STATE_DISCONNECT; ++older) {
      const auto say = [&states](int state, uint32_t at) {
        dayOf(&states, at, ("{\"chg\":{\"ls\":" + std::to_string(state) + (state == LOAD_STATE_LVD ? ",\"cut\":2}}" : "}}")).c_str());
      };
      states = newRecord();
      say(LOAD_STATE_ON, T0 - 60);
      say(newest, T0 + 60);
      say(older, T0);
      JsonDocument page;
      writePage(states, 0, page.to<JsonObject>());
      CHECK(page["chg"]["at"] == T0 + 60);
      CHECK_NUM(page["chg"]["ls"] | -1, newest == LOAD_STATE_START ? -1 : newest);
      CHECK_NUM(loadAt(states), newest != LOAD_STATE_START ? T0 + 60 : older != LOAD_STATE_START ? T0 : T0 - 60);
    }
  }

  // The bounds of a sweep and of a range.
  struct Figures {
    const char *json, *page;
  };
  static const Figures FIGURES[] = {
      {"\"pm\":0,\"vmp\":0,\"voc\":0", ",\"pm\":0,\"vmp\":0,\"voc\":0"},
      {"\"pm\":1000,\"vmp\":100,\"voc\":100", ",\"pm\":1000,\"vmp\":100,\"voc\":100"},
      {"\"pm\":1001,\"vmp\":17,\"voc\":21", ""},
      {"\"pm\":45,\"vmp\":101,\"voc\":21", ""},
      {"\"pm\":45,\"vmp\":-0.1,\"voc\":21", ""},
      {"\"pm\":45,\"vmp\":17,\"voc\":101", ""},
      {"\"pm\":45,\"vmp\":17,\"voc\":-0.1", ""},
      {"\"pm\":-0.1,\"vmp\":17,\"voc\":21", ""},
      {"\"ta\":[4,4]", ",\"ta\":[4,4]"},
      {"\"ta\":[1,2,3]", ""},
      {"\"ta\":[\"a\",2]", ""},
      {"\"ta\":[1,\"b\"]", ""},
      {"\"ta\":[-41,2]", ""},
      {"\"tb\":[-40,120],\"th\":120", ",\"th\":120,\"tb\":[-40,120]"},
      {"\"tb\":[1,121],\"th\":121", ""},
  };
  uint32_t at = T0;
  Record figures = newRecord();
  for (const Figures &f : FIGURES) {
    ++at;
    CHECK(dayOf(&figures, at, (std::string("{\"chg\":{") + f.json + "}}").c_str()));
    CHECK_TEXT(pageOf(figures), "{\"chg\":{\"at\":" + std::to_string(at) + f.page + "}}");
  }
}

// Twelve hours without a second text of the same (noteTold()), and the other cases of wantsText().
static void testRepeats() {
  const uint32_t HOUR = 3600UL;
  Record r = newRecord();
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f), clear = alertOf(EVENT_CLEAR, 12.6f, 11.5f), cut = alertOf(EVENT_CUT, 11.4f, 11.5f);
  noteAlert(nearCut, T0, &r);
  CHECK(tells(nearCut, T0, T0 + 30, &r));
  // A client that restarted finds the same again.
  noteAlert(nearCut, T0 + HOUR, &r);
  CHECK(!tells(nearCut, T0 + HOUR, T0 + HOUR, &r));
  noteAlert(nearCut, T0 + 12 * HOUR, &r);
  CHECK(!tells(nearCut, T0 + 12 * HOUR, T0 + 29 + 12 * HOUR, &r));
  CHECK(tells(nearCut, T0 + 12 * HOUR, T0 + 30 + 12 * HOUR, &r));
  // Another word of it goes out at once, and then the first one can again.
  noteAlert(clear, T0 + 13 * HOUR, &r);
  CHECK(tells(clear, T0 + 13 * HOUR, T0 + 13 * HOUR, &r));
  noteAlert(nearCut, T0 + 14 * HOUR, &r);
  CHECK(tells(nearCut, T0 + 14 * HOUR, T0 + 14 * HOUR, &r));
  // Late: the cut of before this warning, told by the note that came last.
  noteAlert(cut, T0 + 13 * HOUR + 60, &r);
  CHECK(!tells(cut, T0 + 13 * HOUR + 60, T0 + 14 * HOUR + 60, &r));
  CHECK_NUM(r.cut, CUT_NEAR);

  // The faults: each has twelve hours of its own, whatever else is told meanwhile.
  Record f = newRecord();
  const Alert overload = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  const Alert both = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, SS_LOAD_FAULT_OVERCURRENT, 0));
  const Alert panel = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
  CHECK_NUM(notTold(both.faults, T0, f), both.faults);
  CHECK(tells(overload, T0, T0, &f));
  CHECK(!tells(overload, T0 + 60, T0 + 60, &f));
  CHECK_NUM(notTold(both.faults, T0 + 11 * HOUR, f), panel.faults);  // a client that restarted names both
  CHECK(tells(both, T0 + 11 * HOUR, T0 + 11 * HOUR, &f));
  CHECK(!tells(both, T0 + 11 * HOUR, T0 + 12 * HOUR - 1, &f));
  CHECK_NUM(notTold(both.faults, T0 + 12 * HOUR, f), overload.faults);
  CHECK(tells(overload, T0 + 12 * HOUR, T0 + 12 * HOUR, &f));
  CHECK(!tells(both, T0 + 12 * HOUR, T0 + 23 * HOUR - 1, &f));
  CHECK_NUM(notTold(both.faults, T0 + 23 * HOUR, f), panel.faults);
  CHECK(tells(both, T0 + 23 * HOUR, T0 + 23 * HOUR, &f));
  CHECK(!tells(both, T0 + 23 * HOUR + 60, T0 + 23 * HOUR + 60, &f));
  CHECK(tells(both, T0 + 48 * HOUR, T0 + 48 * HOUR, &f));
  CHECK(tells(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0)), T0 + 48 * HOUR, T0 + 48 * HOUR + 60, &f));
  // One that is new, but raises no alarm of its own, is no news.
  CHECK(!tells(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_HOT)), T0 + 48 * HOUR + 200,
                   T0 + 48 * HOUR + 200, &f));
  // The two kinds have nothing to do with each other.
  CHECK(tells(nearCut, T0 + 49 * HOUR, T0 + 49 * HOUR, &f));
  CHECK(!tells(overload, T0 + 49 * HOUR, T0 + 49 * HOUR, &f));

  // The same by chance, beside each condition's own time.
  unsigned long some = 0, all = 0, none = 0;
  for (int run = 0; run < 500; ++run) {
    Record r2 = newRecord();
    uint32_t told[CONDITION_COUNT] = {0}, now = T0;
    for (int note = 0; note < 60; ++note) {
      now += randomBelow(6 * HOUR);
      Alert a = overload;
      a.faults = 0;
      for (int i = 0; i < 3; ++i) {
        a.faults |= 1ul << randomBelow(CONDITION_COUNT);
      }
      uint32_t left = 0;
      for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
        left |= ((a.faults >> i) & 1u) != 0 && (told[i] == 0 || now - told[i] >= 12 * HOUR) ? 1ul << i : 0ul;
      }
      noteAlert(a, now, &r2);
      CHECK_NUM(notTold(a.faults, now, r2), left);
      const uint32_t news = alertsOf(left);
      CHECK(tells(a, now, now, &r2) == (news != 0));
      for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
        told[i] = news != 0 && ((left >> i) & 1u) != 0 ? now : told[i];
      }
      ++(news == 0 ? none : news == alertsOf(a.faults) ? all : some);
    }
  }
  CHECK(some > 5000 && all > 5000 && none > 500);
  if (some <= 5000 || all <= 5000 || none <= 500) {
    printf("repeats: %lu alarms told in part, %lu whole, %lu not\n", some, all, none);
  }
}

// What a note can say of LOAD.
struct Word {
  Event event;      // EVENT_NONE: a daily report, ...
  const char *day;  // ... this one
  int says;         // how the battery stands to the cut-off by it, a Cut. -1: nothing of it
  bool off;         // LOAD is off, at the cut-off or for another reason

  // Whether it says otherwise than an alarm of LOAD's. "On again" is one of LOAD that is on.
  bool against(Event other) const { return (says >= 0 && says != cutOf(other)) || (off && other == EVENT_ON); }
};
static const Word WORDS[] = {
    {EVENT_NEAR, "", CUT_NEAR, false},
    {EVENT_CUT, "", CUT_OFF, true},
    {EVENT_CLEAR, "", CUT_NONE, false},
    {EVENT_ON, "", CUT_NONE, false},
    {EVENT_FAULT, "", -1, false},
    {EVENT_NONE, "{\"chg\":{\"ls\":0}}", -1, false},
    {EVENT_NONE, "{\"chg\":{\"ls\":1,\"lvd\":11.5}}", CUT_NONE, false},
    {EVENT_NONE, "{\"chg\":{\"ls\":1,\"cut\":1}}", CUT_NEAR, false},
    {EVENT_NONE, "{\"chg\":{\"ls\":2,\"cut\":1}}", CUT_NEAR, false},
    {EVENT_NONE, "{\"chg\":{\"ls\":3,\"cut\":2}}", CUT_OFF, true},
    {EVENT_NONE, "{\"chg\":{\"ls\":4}}", -1, true},
    {EVENT_NONE, "{\"chg\":{\"ls\":5}}", -1, true},
    {EVENT_NONE, "{\"chg\":{\"lvd\":11.5}}", -1, false},
    {EVENT_NONE, "{\"chg\":{}}", -1, false},
    {EVENT_NONE, "{}", -1, false},
};
static void takeWord(const Word &word, uint32_t at, Record *r) {
  if (word.event == EVENT_NONE) {
    dayOf(r, at, word.day);
  } else {
    noteAlert(alertOf(word.event, 12.0f, 11.5f, words(0, word.event == EVENT_FAULT ? SS_LOAD_FAULT_OVERCURRENT : 0, 0)), at, r);
  }
}

// Within those twelve hours too, the same is told once more where a newer note said otherwise in between,
// an alarm or a daily report, whether or not anybody was told of that.
static void testNewsAgain() {
  const uint32_t HOUR = 3600UL;
  const Words overload = words(0, SS_LOAD_FAULT_OVERCURRENT, 0);
  for (Event event : {EVENT_NEAR, EVENT_CUT, EVENT_CLEAR, EVENT_ON}) {
    const Alert a = alertOf(event, 12.0f, 11.5f);
    for (const Word &note : WORDS) {
      for (uint32_t at : {T0 - 60, T0, T0 + 60}) {
        Record r = newRecord();
        noteAlert(a, T0, &r);
        CHECK(tells(a, T0, T0 + 90, &r));
        takeWord(note, at, &r);
        noteAlert(a, T0 + 2 * HOUR, &r);
        CHECK(tells(a, T0 + 2 * HOUR, T0 + 2 * HOUR, &r) == (at > T0 && note.against(event)));
        // Twelve hours from the last time that it was told.
        noteAlert(a, T0 + 3 * HOUR, &r);
        CHECK(!tells(a, T0 + 3 * HOUR, T0 + 3 * HOUR, &r));
      }
    }
  }

  // One that had no time, as while the server's clock was not set, is not news again for that.
  for (Event event : {EVENT_NEAR, EVENT_FAULT}) {
    const Alert a = alertOf(event, 12.0f, 11.5f, event == EVENT_FAULT ? overload : words(0, 0, 0));
    Record r = newRecord();
    noteAlert(a, 0, &r);
    CHECK(tells(a, 0, T0, &r));
    noteAlert(a, T0 + HOUR, &r);
    CHECK(!tells(a, T0 + HOUR, T0 + HOUR, &r));
    CHECK_TEXT(tellsLate(T0 + HOUR, &r), "");
  }

  // A fault, each by itself: over by a daily report that had read all of them and does not name it.
  const Alert both = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, SS_LOAD_FAULT_OVERCURRENT, 0));
  const uint32_t ofLoad = conditionsOf(overload, true), ofPanel = both.faults & ~ofLoad;
  struct Day {
    const char *day;
    uint32_t over;
  };
  const Day days[] = {
      {"{\"chg\":{\"ls\":1,\"flt\":[0,0,0]}}", both.faults},
      {"{\"chg\":{\"ls\":1,\"flt\":[0,2,0]}}", ofPanel},
      {"{\"chg\":{\"ls\":1,\"flt\":[16,0,0]}}", ofLoad},
      {"{\"chg\":{\"ls\":1,\"flt\":[16,2,0]}}", 0},
      {"{\"chg\":{\"ls\":1,\"flt\":[16,0,0],\"fltp\":1}}", 0},
      {"{\"chg\":{\"ls\":1}}", 0},
      {"{}", 0},
  };
  for (const Day &d : days) {
    for (uint32_t at : {T0 - 60, T0, T0 + 60}) {
      Record r = newRecord();
      noteAlert(both, T0, &r);
      CHECK(tells(both, T0, T0 + 90, &r));
      dayOf(&r, at, d.day);
      // An alarm of the report's second is the newer of the two.
      const uint32_t news = at > T0 ? d.over : 0;
      noteAlert(both, T0 + 2 * HOUR, &r);
      CHECK_NUM(notTold(both.faults, T0 + 2 * HOUR, r), news);
      CHECK(tells(both, T0 + 2 * HOUR, T0 + 2 * HOUR, &r) == (news != 0));
      CHECK(!tells(both, T0 + 3 * HOUR, T0 + 3 * HOUR, &r));
    }
  }
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    Record r = newRecord();
    Alert one = both;
    one.faults = 1ul << i;
    noteAlert(one, T0, &r);
    noteTold(one, T0, T0, &r);
    CHECK_NUM(notTold(EVERY_CONDITION, T0 + 2 * HOUR, r), EVERY_CONDITION & ~one.faults);
    dayOf(&r, T0 + 60, days[0].day);
    CHECK_NUM(notTold(EVERY_CONDITION, T0 + 2 * HOUR, r), EVERY_CONDITION);
  }
  // Two that a text told together, an alarm each: a daily report of between the two, which comes after it,
  // says that the first of them was over by then, and nothing of the second.
  for (uint32_t first : {ofLoad, ofPanel}) {
    Record r = newRecord();
    Alert one = both, two = both;
    one.faults = first;
    two.faults = both.faults & ~first;
    noteAlert(one, T0, &r);
    noteAlert(two, T0 + 120, &r);
    noteTold(both, T0 + 120, T0 + 180, &r);
    CHECK_NUM(notTold(both.faults, T0 + HOUR, r), 0);
    dayOf(&r, T0, days[0].day);
    CHECK_NUM(notTold(both.faults, T0 + HOUR, r), 0);
    dayOf(&r, T0 + 1, days[0].day);
    CHECK_NUM(notTold(both.faults, T0 + HOUR, r), first);
    dayOf(&r, T0 + 180, days[0].day);
    CHECK_NUM(notTold(both.faults, T0 + HOUR, r), both.faults);
  }
}

// An alarm of LOAD's that says what the last text said, within twelve hours of it, is held back. A note
// of the time between the two that comes after both and says otherwise makes it news all the same: it is
// told then, and the page keeps to what the newest note says.
static void testHeldBack() {
  const uint32_t HOUR = 3600UL, AGAIN = T0 + 6 * HOUR, NOW = T0 + 9 * HOUR;
  for (Event event : {EVENT_NEAR, EVENT_CUT, EVENT_CLEAR, EVENT_ON}) {
    const Alert first = alertOf(event, 11.6f, 11.5f), again = alertOf(event, 11.7f, 11.5f);
    const std::string held = EVENT_NAMES[event] + (" " + std::to_string(AGAIN)) + " 11.7";
    for (const Word &late : WORDS) {
      for (uint32_t at : {T0 - 1, T0, T0 + 1, T0 + 3 * HOUR, AGAIN - 1, AGAIN, AGAIN + 1, AGAIN + HOUR}) {
        Record r = newRecord();
        noteAlert(first, T0, &r);
        CHECK(tells(first, T0, T0 + 90, &r));
        noteAlert(again, AGAIN, &r);
        CHECK(!tells(again, AGAIN, AGAIN + 30, &r));
        CHECK_TEXT(tellsLate(AGAIN + 30, &r), "");
        takeWord(late, at, &r);
        // Of the second of one of the two it says nothing against that.
        CHECK_TEXT(tellsLate(NOW, &r), late.against(event) && at > T0 && at <= AGAIN ? held : "");
        if (at < AGAIN) {
          CHECK_NUM(loadAt(r), AGAIN);
          CHECK_NUM(r.cut, cutOf(event));
        }
        // Once, and then the last text is of that time.
        takeWord(late, at, &r);
        CHECK_TEXT(tellsLate(NOW, &r), "");
        noteAlert(again, AGAIN, &r);
        CHECK(!tells(again, AGAIN, NOW, &r));
      }
    }
  }
  // Of more than one that is held back the newest counts, however they come.
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f), clear = alertOf(EVENT_CLEAR, 12.6f, 11.5f);
  const auto told = [&nearCut](std::initializer_list<uint32_t> hours) {
    Record r = newRecord();
    noteAlert(nearCut, T0, &r);
    CHECK(tells(nearCut, T0, T0 + 90, &r));
    for (uint32_t hour : hours) {
      Alert a = nearCut;
      a.batteryVolts = 11.0f + 0.1f * (float)hour;
      noteAlert(a, T0 + hour * HOUR, &r);
      CHECK(!tells(a, T0 + hour * HOUR, T0 + 8 * HOUR, &r));
    }
    return r;
  };
  for (Record r : {told({2, 5}), told({5, 2}), told({2, 5, 3})}) {
    noteAlert(clear, T0 + HOUR, &r);
    CHECK_TEXT(tellsLate(NOW, &r), "load_cut_near " + std::to_string(T0 + 5 * HOUR) + " 11.5");
  }
  // It is given once, also where its text and its email do not go out: they are owed then.
  Record given = told({2});
  noteAlert(clear, T0 + HOUR, &given);
  Alert a;
  uint32_t at;
  const char *heldSite = "";
  CHECK(tellsHeld(NOW, &a, &at, &heldSite, &given) && a.event == EVENT_NEAR && at == T0 + 2 * HOUR);
  CHECK(!tellsHeld(NOW, &a, &at, &heldSite, &given));
  // One of before the other word is over by it, though LOAD is that way again by now. The next one is news.
  Record before = told({2});
  CHECK(dayOf(&before, T0 + 7 * HOUR, "{\"chg\":{\"ls\":1,\"cut\":1}}"));
  noteAlert(clear, T0 + 4 * HOUR, &before);
  CHECK_TEXT(tellsLate(NOW, &before), "");
  noteAlert(nearCut, T0 + 8 * HOUR, &before);
  CHECK(tells(nearCut, T0 + 8 * HOUR, NOW, &before));
  // Where another event was told since, only one of after that event. ("Clear" and "on again" do not
  // contradict each other. LOAD being off for another reason, by a command here, says otherwise than
  // the second of them alone.)
  const Alert on = alertOf(EVENT_ON, 12.8f, 11.5f);
  for (uint32_t onAt : {T0 + HOUR, T0 + 3 * HOUR, T0 + 4 * HOUR}) {
    Record r = newRecord();
    noteAlert(clear, T0, &r);
    CHECK(tells(clear, T0, T0 + 90, &r));
    noteAlert(clear, T0 + 3 * HOUR, &r);
    CHECK(!tells(clear, T0 + 3 * HOUR, T0 + 5 * HOUR, &r));
    noteAlert(on, onAt, &r);
    CHECK(tells(on, onAt, T0 + 5 * HOUR, &r));
    CHECK_TEXT(tellsLate(T0 + 5 * HOUR, &r), "");
    CHECK(dayOf(&r, onAt + HOUR, "{\"chg\":{\"ls\":5}}"));
    CHECK_TEXT(tellsLate(NOW, &r), onAt < T0 + 3 * HOUR ? "load_cut_clear " + std::to_string(T0 + 3 * HOUR) + " 12.6" : "");
  }
}

// The same of the charger's faults, each by itself: a daily report that comes late can show that one was
// over in between, and so came back. (It names all those of its day. So it is of the day after the first
// alarm, and all of them come together, as after days without a connection.)
static void testHeldFaults() {
  const uint32_t HOUR = 3600UL, FIRST = T0, AGAIN = T0 + 30 * HOUR, NOW = T0 + 40 * HOUR;
  const Words load = words(0, SS_LOAD_FAULT_OVERCURRENT, 0), panel = words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0);
  const char *const NONE = "{\"chg\":{\"flt\":[0,0,0]}}";
  const auto alarm = [](const Words &faults, float battery) { return alertOf(EVENT_FAULT, battery, 0.0f, faults); };
  // An alarm that comes at NOW: whether anything of it is news.
  const auto comes = [NOW](const Alert &a, uint32_t at, Record *r) {
    noteAlert(a, at, r);
    return tells(a, at, NOW, r);
  };
  // What is told late of the two, with the time and the voltage of the second alarm.
  const auto again = [AGAIN](bool ofLoad, bool ofPanel) {
    return !ofLoad && !ofPanel ? std::string()
                               : "charger_fault " + std::to_string(AGAIN) + " 12.9 " + (ofLoad ? "overload on LOAD" : "") +
                                     (ofLoad && ofPanel ? ", " : "") + (ofPanel ? "panel voltage too high" : "");
  };
  struct Day {
    const char *faults;
    bool load, panel;  // over by it
  };
  static const Day DAYS[] = {
      {"[0,0,0]", true, true},   {"[4,0,0]", true, true},    {"[0,2,0]", false, true},
      {"[16,0,0]", true, false}, {"[16,2,0]", false, false}, {"[0,0,0],\"fltp\":1", false, false},
      {"[0,0]", false, false},
  };
  for (const Day &d : DAYS) {
    const std::string day = std::string("{\"chg\":{\"flt\":") + d.faults + "}}";
    for (uint32_t at : {FIRST - 1, FIRST, FIRST + 1, T0 + 25 * HOUR, AGAIN - 1, AGAIN, AGAIN + 1}) {
      const bool between = at > FIRST && at <= AGAIN;
      Record r = newRecord();
      CHECK(comes(alarm(joined(load, panel), 12.6f), FIRST, &r));
      CHECK(!comes(alarm(joined(load, panel), 12.9f), AGAIN, &r));
      CHECK_TEXT(tellsLate(NOW, &r), "");
      dayOf(&r, at, day.c_str());
      CHECK_TEXT(tellsLate(NOW, &r), again(d.load && between, d.panel && between));
      // Once, and then the last text is of that time. The other one is held back still, unless it is over.
      dayOf(&r, at, day.c_str());
      CHECK_TEXT(tellsLate(NOW, &r), "");
      dayOf(&r, T0 + 26 * HOUR, NONE);
      CHECK_TEXT(tellsLate(NOW, &r), again(!d.load || at <= FIRST, !d.panel || at <= FIRST));
    }
  }

  // Of an alarm that is news in one fault and not in the other, that one is held back.
  Record part = newRecord();
  CHECK(comes(alarm(load, 12.6f), FIRST, &part));
  CHECK(comes(alarm(joined(load, panel), 12.9f), AGAIN, &part));
  CHECK_TEXT(tellsLate(NOW, &part), "");
  dayOf(&part, T0 + 25 * HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW, &part), again(true, false));
  dayOf(&part, T0 + 26 * HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW, &part), "");

  // Of two alarms that are held back each fault goes by its own time, in whichever order they came.
  const uint32_t OTHER = T0 + 27 * HOUR, ofLoad = conditionsOf(load, true), ofPanel = conditionsOf(panel, true);
  for (bool turned : {false, true}) {
    for (uint32_t at : {T0 + 25 * HOUR, T0 + 28 * HOUR}) {  // before the two, and between them
      Record two = newRecord();
      CHECK(comes(alarm(joined(load, panel), 12.6f), FIRST, &two));
      for (bool second : {turned, !turned}) {
        CHECK(!comes(second ? alarm(panel, 12.9f) : alarm(load, 12.7f), second ? AGAIN : OTHER, &two));
      }
      dayOf(&two, at, NONE);
      CHECK_TEXT(tellsLate(NOW, &two), again(at < OTHER, true));
      // Also in what was told: of a report of its second or before nothing is news, of a newer one it is.
      const uint32_t over = at < OTHER ? 0 : ofLoad;
      dayOf(&two, OTHER, NONE);
      CHECK_NUM(notTold(ofLoad | ofPanel, NOW, two), over);
      dayOf(&two, OTHER + 1, NONE);
      CHECK_NUM(notTold(ofLoad | ofPanel, NOW, two), ofLoad);
    }
  }

  // Of two of one time the voltage is that of the last that came.
  Record same = newRecord();
  CHECK(comes(alarm(joined(load, panel), 12.6f), FIRST, &same));
  CHECK(!comes(alarm(load, 12.7f), AGAIN, &same));
  CHECK(!comes(alarm(panel, 12.9f), AGAIN, &same));
  dayOf(&same, T0 + 25 * HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW, &same), again(true, true));
  // An alarm of which all is news has no part in what is held back.
  Record apart = newRecord();
  CHECK(comes(alarm(load, 12.6f), FIRST, &apart));
  CHECK(!comes(alarm(load, 12.9f), AGAIN, &apart));
  CHECK(comes(alarm(panel, 13.1f), AGAIN + 60, &apart));
  dayOf(&apart, T0 + 25 * HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW, &apart), again(true, false));

  // One that is no newer than what was told is no news either way: here the first alarm, which comes after
  // the second.
  for (uint32_t first : {FIRST, AGAIN}) {
    for (uint32_t at : {T0 + 25 * HOUR, AGAIN, AGAIN + 1}) {
      Record late = newRecord();
      CHECK(comes(alarm(load, 12.9f), AGAIN, &late));
      CHECK(!comes(alarm(load, 12.6f), first, &late));
      dayOf(&late, at, NONE);
      CHECK_TEXT(tellsLate(NOW, &late), "");
    }
  }
  // What was held back is told also where the report comes twelve hours later.
  Record hours = newRecord();
  CHECK(comes(alarm(load, 12.6f), FIRST, &hours));
  CHECK(!comes(alarm(load, 12.9f), AGAIN, &hours));
  dayOf(&hours, T0 + 25 * HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW + 13 * HOUR, &hours), again(true, false));

  // LOAD's cut-off and the faults have nothing to do with each other. One report can show both, and
  // LOAD's comes first.
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f), nearAgain = alertOf(EVENT_NEAR, 11.7f, 11.5f);
  const std::string ofCut = "load_cut_near " + std::to_string(AGAIN + 60) + " 11.7";
  struct Both {
    const char *day;
    bool cut, fault;  // over by it
  };
  static const Both BOTH[] = {
      {"{\"chg\":{\"ls\":1,\"flt\":[0,0,0]}}", true, true},
      {"{\"chg\":{\"ls\":1}}", true, false},
      {"{\"chg\":{\"ls\":1,\"cut\":1,\"flt\":[0,0,0]}}", false, true},
      {"{\"chg\":{\"flt\":[0,2,0]}}", false, false},
  };
  for (const Both &b : BOTH) {
    for (bool newer : {false, true}) {  // and a note of after the held ones says that LOAD is clear of its cut-off
      Record both = newRecord();
      CHECK(comes(nearCut, FIRST, &both));
      CHECK(comes(alarm(load, 12.6f), FIRST, &both));
      CHECK(!comes(nearAgain, AGAIN + 60, &both));
      CHECK(!comes(alarm(load, 12.9f), AGAIN, &both));
      if (newer) {
        noteLoad(LOAD_STATE_ON, CUT_NONE, AGAIN + 90, &both);
      }
      dayOf(&both, T0 + 25 * HOUR, b.day);
      const std::string cut = b.cut && !newer ? ofCut : "", fault = again(b.fault, false);
      CHECK_TEXT(tellsLate(NOW, &both), cut + (cut.empty() || fault.empty() ? "" : "; ") + fault);
      CHECK_NUM(both.held.event, b.cut || newer ? EVENT_NONE : EVENT_NEAR);
      CHECK_NUM(both.faultHeldAt[1], b.fault ? 0 : AGAIN);
    }
  }
}

// LOAD's notes of half a day, with clients that restart and find the same once more, brought to the
// server after a minute or after hours. In the end there was a text of the time in which LOAD came to be
// as the last alarm says, the last text agrees with it, and none said the same as another without a note
// between the two that said otherwise.
static void testTextsInAnyOrder() {
  struct Note {
    uint32_t at, comes;
    Event event;  // EVENT_NONE: a daily report
    uint8_t cut;
    bool off;     // LOAD is off for another reason than the battery, of which it says nothing then

    bool against(Event other) const { return off ? other == EVENT_ON : cut != cutOf(other); }
  };
  struct Text {
    Event event;
    uint32_t at, now;
  };
  const uint32_t HOUR = 3600UL;
  unsigned long texts = 0, late = 0, repeats = 0, looked = 0;
  for (int run = 0; run < 20000; ++run) {
    std::vector<Note> notes;
    uint8_t cut = CUT_NONE;
    for (uint32_t at = T0 + 60 + randomBelow(HOUR); at < T0 + 6 * HOUR; at += 60 + randomBelow(HOUR)) {
      Event event = EVENT_NONE;
      const uint32_t what = randomBelow(6);
      if (what < 4) {
        const uint8_t was = cut;
        cut = (uint8_t)((cut + 1 + randomBelow(2)) % 3);
        event = cut == CUT_NEAR ? EVENT_NEAR : cut == CUT_OFF ? EVENT_CUT : was == CUT_OFF ? EVENT_ON : EVENT_CLEAR;
      } else if (what == 4) {
        event = cut == CUT_NEAR ? EVENT_NEAR : cut == CUT_OFF ? EVENT_CUT : EVENT_NONE;  // it restarted
      }
      const bool off = event == EVENT_NONE && randomBelow(4) == 0;
      notes.push_back({at, at + 30 + randomBelow(randomBelow(3) == 0 ? 5 * HOUR : 60), event, off ? (uint8_t)CUT_NONE : cut, off});
    }
    std::vector<Note> came = notes;
    std::stable_sort(came.begin(), came.end(), [](const Note &a, const Note &b) { return a.comes < b.comes; });
    std::vector<Text> told;
    Record r = newRecord();
    for (const Note &note : came) {
      if (note.event == EVENT_NONE) {
        dayOf(&r, note.at, ("{\"chg\":{\"ls\":" + std::to_string(note.off ? 4 : note.cut == CUT_OFF ? 3 : 1) + ",\"cut\":" + std::to_string(note.cut) + "}}").c_str());
      } else {
        const Alert a = alertOf(note.event, 12.0f, 11.5f);
        noteAlert(a, note.at, &r);
        if (tells(a, note.at, note.comes, &r)) {
          told.push_back({note.event, note.at, note.comes});
        }
      }
      Alert a;
      uint32_t at;
      const char *heldSite = "";
      while (tellsHeld(note.comes, &a, &at, &heldSite, &r)) {
        noteTold(a, at, note.comes, &r);
        told.push_back({a.event, at, note.comes});
        ++late;
      }
    }
    // A note between two times that says otherwise than an event, of those that came by `now`.
    const auto otherwise = [&notes](Event event, uint32_t one, uint32_t two, uint32_t now) {
      return std::any_of(notes.begin(), notes.end(), [&](const Note &n) {
        return n.comes <= now && n.at > std::min(one, two) && n.at < std::max(one, two) && n.against(event);
      });
    };
    for (size_t i = 1; i < told.size(); ++i) {
      if (told[i].event == told[i - 1].event) {
        CHECK(otherwise(told[i].event, told[i - 1].at, told[i].at, told[i].now));
        ++repeats;
      }
    }
    texts += told.size();
    const auto last = std::find_if(notes.rbegin(), notes.rend(), [](const Note &n) { return n.event != EVENT_NONE; });
    if (last == notes.rend() || otherwise(last->event, last->at, 0xFFFFFFFFu, 0xFFFFFFFFu)) {
      continue;  // none, or a report of after it says otherwise
    }
    ++looked;
    CHECK(!told.empty() && cutOf(told.back().event) == last->cut);
    CHECK(std::any_of(told.begin(), told.end(), [&](const Text &t) {
      return t.event == last->event && !otherwise(t.event, t.at, last->at, 0xFFFFFFFFu);
    }));
    if (gFailures > 20) {
      return;
    }
  }
  CHECK(texts > 50000 && late > 500 && repeats > 500 && looked > 15000);
  if (texts <= 50000 || late <= 500 || repeats <= 500 || looked <= 15000) {
    printf("texts: %lu, of them %lu held back at first, %lu of the same again, %lu runs looked at\n", texts, late, repeats, looked);
  }
}

// The same of the charger's faults, over ten days in which they come and go. The connection is away for
// days, and what was made in them comes in any order once it is back. In the end each fault that its last
// alarm tells of, and that no report of after that says is over, had a text of the time in which it came
// to be. And none was told of twice within twelve hours without a report between the two alarms by which
// it was over.
static void testFaultTextsInAnyOrder() {
  struct Note {
    uint32_t at, comes;
    bool alarm;     // or a daily report, ...
    uint32_t bits;  // the faults that it names
    bool all;       // ... which had read all of them

    bool over(uint32_t bit) const { return !alarm && all && (bits & bit) == 0; }
  };
  struct Text {
    uint32_t at, now;
  };
  const uint32_t HOUR = 3600UL, NEVER = 0xFFFFFFFFu;
  static const Words FAULTS[] = {words(0, SS_LOAD_FAULT_OVERCURRENT, 0), words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0), words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0)};
  const uint32_t COUNT = sizeof(FAULTS) / sizeof(FAULTS[0]);
  const auto wordsOf = [&](uint32_t bits) {
    Words w = words(0, 0, 0);
    for (uint32_t i = 0; i < COUNT; ++i) {
      w = ((bits >> i) & 1u) != 0 ? joined(w, FAULTS[i]) : w;
    }
    return w;
  };
  unsigned long texts = 0, late = 0, repeats = 0, looked = 0;
  for (int run = 0; run < 10000; ++run) {
    const uint32_t downAt = T0 + randomBelow(6 * DAY), upAt = downAt + DAY + randomBelow(4 * DAY);
    std::vector<Note> notes;
    const auto make = [&](uint32_t at, bool alarm, uint32_t bits, bool all) {
      const uint32_t after = at >= downAt && at < upAt ? upAt - at + randomBelow(2 * HOUR) : 30 + randomBelow(randomBelow(6) == 0 ? 5 * HOUR : 60);
      notes.push_back({at, at + after, alarm, bits, all});
    };
    uint32_t on = 0, since = 0, reportAt = T0 + DAY;  // the faults now, and of the time from the last report
    for (uint32_t at = T0 + 60 + randomBelow(16 * HOUR); at < T0 + 10 * DAY; at += 60 + randomBelow(16 * HOUR)) {
      while (at > reportAt) {
        const bool all = randomBelow(5) != 0;
        make(reportAt, false, all ? since : since & randomBelow(1u << COUNT), all);
        since = on;
        reportAt += DAY;
      }
      const uint32_t what = randomBelow(4), bit = 1u << randomBelow(COUNT);
      if (what == 3) {
        if (on != 0) {
          make(at, true, on, false);  // it restarted
        }
      } else if (((on ^= bit) & bit) != 0) {
        since |= bit;
        make(at, true, bit, false);
      }
    }
    std::vector<Note> came = notes;
    std::stable_sort(came.begin(), came.end(), [](const Note &a, const Note &b) { return a.comes < b.comes; });
    std::vector<Text> told[COUNT];
    Record r = newRecord();
    // What a text names, each with the time of the newest note of it so far that is no newer than the text.
    const auto tell = [&](uint32_t named, uint32_t at, uint32_t now) {
      for (uint32_t i = 0; i < COUNT; ++i) {
        if ((named & conditionsOf(FAULTS[i], true)) != 0) {
          uint32_t of = 0;
          for (const Note &n : came) {
            of = n.comes <= now && n.at <= at && n.at > of && ((n.bits >> i) & 1u) != 0 ? n.at : of;
          }
          told[i].push_back({of, now});
          ++texts;
        }
      }
    };
    for (const Note &note : came) {
      const uint32_t now = note.comes;
      const Words faults = wordsOf(note.bits);
      if (!note.alarm) {
        dayOf(&r, note.at, ("{\"chg\":{\"flt\":[" + std::to_string(faults.array) + "," + std::to_string(faults.load) + ",0]" + (note.all ? "" : ",\"fltp\":1") + "}}").c_str());
      } else {
        const Alert a = alertOf(EVENT_FAULT, 12.0f, 0.0f, faults);
        noteAlert(a, note.at, &r);
        const uint32_t named = standing(notTold(a.faults, now, r), note.at, r);
        if (tells(a, note.at, now, &r)) {
          tell(named, note.at, now);
        }
      }
      Alert a;
      uint32_t at;
      const char *heldSite = "";
      while (tellsHeld(now, &a, &at, &heldSite, &r)) {
        const uint32_t named = standing(notTold(a.faults, now, r), at, r);
        noteTold(a, at, now, &r);
        tell(named, at, now);
        ++late;
      }
    }
    for (uint32_t i = 0; i < COUNT; ++i) {
      // A report of after the one time and up to the other, by which the fault was over, of those that came by `now`.
      const auto overIn = [&](uint32_t from, uint32_t to, uint32_t now) {
        return std::any_of(notes.begin(), notes.end(), [&](const Note &n) { return n.comes <= now && n.at > from && n.at <= to && n.over(1u << i); });
      };
      for (size_t k = 1; k < told[i].size(); ++k) {
        const Text &before = told[i][k - 1], &text = told[i][k];
        if (text.now - before.now < 12 * HOUR) {
          CHECK(overIn(before.at, text.at, text.now));
          ++repeats;
        }
      }
      const auto last = std::find_if(notes.rbegin(), notes.rend(), [i](const Note &n) { return n.alarm && ((n.bits >> i) & 1u) != 0; });
      if (last == notes.rend() || overIn(last->at, NEVER, NEVER)) {
        continue;
      }
      ++looked;
      CHECK(std::any_of(told[i].begin(), told[i].end(), [&](const Text &t) {
        return !overIn(std::min(t.at, last->at), std::max(t.at, last->at), NEVER);
      }));
    }
    if (gFailures > 20) {
      return;
    }
  }
  CHECK(texts > 100000 && late > 200 && repeats > 600 && looked > 20000);
  if (texts <= 100000 || late <= 200 || repeats <= 600 || looked <= 20000) {
    printf("faults: %lu told, %lu held back at first, %lu again within twelve hours, %lu looked at\n", texts, late, repeats, looked);
  }
}

// An alarm whose text or email could not go out stays owed (the server's sketch keeps it and tries it
// again): what came of it meanwhile, and what the alarms that come after it get.
static void testOwedAlarms() {
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f), clear = alertOf(EVENT_CLEAR, 12.6f, 11.5f), cut = alertOf(EVENT_CUT, 11.4f, 11.5f),
              onAgain = alertOf(EVENT_ON, 12.7f, 11.5f);
  const Alert fault = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  const Alert other = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
  // As the one alarm, or as the one that comes after what is owed already.
  const auto owedAfter = [](const Owed &before, const Alert &a, uint32_t at) {
    Record o = newRecord();
    o.owed[kindOf(a.event)][BY_TEXT] = before;
    owe(a, at, BY_TEXT, "", &o);
    return o.owed[kindOf(a.event)][BY_TEXT];
  };
  const auto owedOf = [&owedAfter](const Alert &a, uint32_t at) { return owedAfter(Owed(), a, at); };

  // The faults are of one kind, and all that LOAD does of the other.
  for (uint8_t event = EVENT_NEAR; event <= EVENT_FAULT; ++event) {
    CHECK_NUM(kindOf((Event)event), event == EVENT_FAULT ? OF_FAULTS : OF_LOAD);
  }
  // Not told, the same again is wanted as the first time.
  Record r = newRecord();
  for (const auto &kind : r.owed) {
    for (const Owed &owed : kind) {
      CHECK_NUM(owed.alert.event, EVENT_NONE);
    }
  }
  for (uint32_t at : {T0, T0 + 60, T0 + 3600}) {
    noteAlert(nearCut, at, &r);
    CHECK(wantsText(nearCut, at, at + 30, r));
    noteAlert(fault, at, &r);
    CHECK(wantsText(fault, at, at + 30, r));
  }
  // One of LOAD's that is older than the one that is owed gets none: the newer says how LOAD is now.
  // Of the same time or later it does. The faults have no part in it.
  for (Owed &owed : r.owed[OF_LOAD]) {  // the text, or the email
    owed = owedOf(nearCut, T0 + 3600);
    CHECK(!wantsText(nearCut, T0 + 3599, T0 + 3700, r));
    CHECK(wantsText(nearCut, T0 + 3600, T0 + 3700, r));
    CHECK(wantsText(nearCut, T0 + 3601, T0 + 3700, r));
    CHECK(wantsText(fault, T0 + 60, T0 + 3700, r));
    owed = Owed();
  }
  // An alarm of the faults gets one whenever it comes, and joins what is owed. The time and the voltage
  // are then the newer one's.
  for (Owed &owed : r.owed[OF_FAULTS]) {
    owed = owedOf(fault, T0 + 3600);
    owed.triedMs = 77;
    for (uint32_t at : {T0 + 60, T0 + 3599, T0 + 3600, T0 + 3601}) {
      CHECK(wantsText(other, at, T0 + 3700, r));
      CHECK(wantsText(fault, at, T0 + 3700, r));
      CHECK(wantsText(nearCut, at, T0 + 3700, r));  // what is owed of the faults has no part in LOAD's
      Alert next = other;
      next.batteryVolts = 13.1f;
      const Owed joined = owedAfter(owed, next, at);
      CHECK_NUM(joined.alert.event, EVENT_FAULT);
      CHECK_NUM(joined.alert.faults, fault.faults | other.faults);
      CHECK_NUM(joined.at, at > T0 + 3600 ? at : T0 + 3600);
      CHECK_NUM(joined.mailAt, joined.at);
      CHECK(joined.alert.batteryVolts == (at >= T0 + 3600 ? 13.1f : 12.6f));
      CHECK_NUM(joined.triedMs, 77);
      // Where the one before it went out, it is alone.
      Owed alone = owed;
      alone.alert.event = EVENT_NONE;
      alone = owedAfter(alone, next, at);
      CHECK_NUM(alone.alert.faults, other.faults);
      CHECK_NUM(alone.at, at);
      CHECK(alone.alert.event == EVENT_FAULT && alone.alert.batteryVolts == 13.1f);
    }
    owed = Owed();
  }
  // Who has its text already, until something else is owed, which nobody has.
  for (const Alert *a : {&nearCut, &fault}) {
    for (uint32_t at : {T0 + 60, T0 + 120}) {  // before the owed one, and after it
      Owed owed = owedOf(*a, T0 + 90);
      for (uint32_t n = 0; n < Texted::MAX; ++n) {
        CHECK_NUM(owed.texted.count, n);
        CHECK(!owed.texted.has(7 * n) && !owed.texted.full());
        owed.texted.add(7 * n);
        for (uint32_t number = 0; number < 80; ++number) {
          CHECK(owed.texted.has(number) == (number % 7 == 0 && number / 7 <= n));
        }
      }
      CHECK(owed.texted.full());
      owed.texted.add(100);  // there is room for as many as a text goes to, the server's own two too
      CHECK(!owed.texted.has(100) && owed.texted.has(0) && owed.texted.has(63));
      CHECK_NUM(owed.texted.count, Texted::MAX);
      CHECK_NUM(owed.triedMs, 0);
      owed = owedAfter(owed, a == &fault ? other : cut, at);
      CHECK(!owed.texted.has(0) && !owed.texted.has(63));
    }
  }

  // A text of the faults that some of its numbers have is still for the others, as it is, while the next
  // alarm is for all of them. With one such text waiting already the two are joined, for each number that
  // lacks one of them. No email has numbers, and one of LOAD's that is replaced is for nobody any more.
  // What the next alarm names again goes to all of them with it, and to nobody by the text that waits.
  struct Numbers {
    bool waits;
    std::vector<uint32_t> first, second, both;  // who has the text that waits, the one after it, and both
  };
  static const Numbers NUMBERS[] = {
      {false, {}, {5}, {5}},
      {true, {9}, {5}, {}},
      {true, {5}, {5}, {5}},
      {true, {5, 9}, {5}, {5}},
      {true, {5}, {9, 5}, {5}},
      {true, {1, 2, 3, 4}, {4, 6, 2}, {2, 4}},
      {true, {1, 2, 3, 4}, {3, 1, 2, 4}, {1, 2, 3, 4}},
      {true, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}, {12, 1}, {1, 12}},
  };
  const Alert software = alertOf(EVENT_FAULT, 12.2f, 0.0f, words(SS_ARRAY_FAULT_SOFTWARE, 0, 0));
  const Alert shorted = alertOf(EVENT_FAULT, 12.3f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0));
  for (const Numbers &n : NUMBERS) {
    for (uint32_t since : {T0 + 30, T0 + 60, T0 + 90}) {  // the one that waits: older than the next, as old, newer
      Record part = newRecord();
      Owed *owed = &part.owed[OF_FAULTS][BY_TEXT], *rest = &part.owed[REST_OF_FAULTS][BY_TEXT];
      if (n.waits) {
        *rest = owedOf(software, since);
        rest->triedMs = 66;
        for (uint32_t number : n.first) {
          rest->texted.add(number);
        }
      }
      owe(fault, T0 + 60, BY_TEXT, "", &part);
      CHECK_NUM(rest->alert.event, n.waits ? EVENT_FAULT : EVENT_NONE);
      owed->triedMs = 77;
      for (uint32_t number : n.second) {
        owed->texted.add(number);
      }
      owe(other, T0 + 120, BY_TEXT, "", &part);
      CHECK_NUM(owed->alert.faults, other.faults);
      CHECK(owed->at == T0 + 120 && owed->texted.count == 0);
      const bool newest = !n.waits || since <= T0 + 60;  // of the two, the one that comes to the other
      const uint32_t restOf = fault.faults | (n.waits ? software.faults : 0);
      CHECK_NUM(rest->alert.event, EVENT_FAULT);
      CHECK_NUM(rest->alert.faults, restOf);
      CHECK_NUM(rest->at, newest ? T0 + 60 : since);
      CHECK(rest->alert.batteryVolts == (newest ? 12.6f : 12.2f));
      CHECK_NUM(rest->triedMs, n.waits ? 66 : 77);
      CHECK_NUM(rest->texted.count, n.both.size());
      for (uint32_t number = 0; number < 15; ++number) {
        CHECK(rest->texted.has(number) == (std::find(n.both.begin(), n.both.end(), number) != n.both.end()));
      }
      const Owed before = *rest;
      // The one after that joins what nobody has.
      owe(shorted, T0 + 180, BY_TEXT, "", &part);
      CHECK(owed->alert.faults == (shorted.faults | other.faults) && owed->at == T0 + 180);
      // The emails, and LOAD's.
      owe(fault, T0 + 60, BY_EMAIL, "", &part);
      owe(other, T0 + 120, BY_EMAIL, "", &part);
      CHECK_NUM(part.owed[OF_FAULTS][BY_EMAIL].alert.faults, fault.faults | other.faults);
      owe(nearCut, T0 + 60, BY_TEXT, "", &part);
      part.owed[OF_LOAD][BY_TEXT].texted.add(5);
      owe(cut, T0 + 120, BY_TEXT, "", &part);
      CHECK(part.owed[OF_LOAD][BY_TEXT].alert.event == EVENT_CUT && part.owed[OF_LOAD][BY_TEXT].texted.count == 0);
      CHECK_NUM(part.owed[REST_OF_FAULTS][BY_EMAIL].alert.event, EVENT_NONE);
      CHECK(memcmp(rest, &before, sizeof(before)) == 0);
      // One that waits for some of them, named again.
      for (uint32_t at : {before.at - 1, before.at, T0 + 240}) {
        Record again = part;
        rest = &again.owed[REST_OF_FAULTS][BY_TEXT];
        owe(fault, at, BY_TEXT, "", &again);
        CHECK_NUM(again.owed[OF_FAULTS][BY_TEXT].alert.faults, fault.faults | shorted.faults | other.faults);
        CHECK_NUM(rest->alert.event, n.waits ? EVENT_FAULT : EVENT_NONE);
        CHECK_NUM(rest->alert.faults, n.waits ? software.faults : 0);
        CHECK(rest->at == before.at && rest->texted.count == before.texted.count);
        owe(software, T0 + 300, BY_TEXT, "", &again);
        CHECK_NUM(rest->alert.event, EVENT_NONE);
      }
    }
  }

  // One whose note comes twice is owed as it is: its next try comes in its own time, and who has its text
  // has it. One of another time, of another event or with a fault that is not among them is another alarm.
  for (const Alert *a : {&nearCut, &fault}) {
    const Alert &next = a == &fault ? other : cut;
    for (uint8_t way = 0; way < WAYS; ++way) {
      for (uint32_t at : {0u, T0}) {  // without a time too, as while the server's clock is not set
        Record twice = newRecord();
        CHECK(!owesAny(twice));
        CHECK(owe(*a, at, way, "", &twice));
        CHECK(owesAny(twice));
        Owed *owed = &twice.owed[kindOf(a->event)][way];
        owed->triedMs = 77;
        owed->mailAt = T0 + 5;
        owed->texted.add(5);
        const Record before = twice;
        CHECK(!owe(*a, at, way, "", &twice));
        CHECK(memcmp(&twice, &before, sizeof(before)) == 0);
        // The same one of another time takes its place, and who has the text has it no more.
        CHECK(owe(*a, at + 1, way, "", &twice));
        CHECK(owed->at == at + 1 && owed->texted.count == 0);
        // An email is with nobody until it went out. One that waits says the same after that, and keeps
        // the time that its id has, however often the alarm comes with another time.
        twice = before;
        owed->texted.count = 0;
        CHECK(owe(*a, at + 1, way, "", &twice));
        CHECK(owed->at == at + 1 && owed->mailAt == T0 + 5);
        CHECK(owe(*a, at + 7, way, "", &twice));
        CHECK(owed->at == at + 7 && owed->mailAt == T0 + 5);
        if (a == &fault) {
          // A condition that raises no alarm is none of those that an email names, nor of its id.
          Alert hot = fault;
          hot.faults |= conditionsOf(words(0, 0, SS_ALARM_HOT), false);
          CHECK(hot.faults != fault.faults && alertsOf(hot.faults) == alertsOf(fault.faults));
          CHECK(owe(hot, at + 8, way, "", &twice));
          CHECK(owed->at == at + 8 && owed->mailAt == T0 + 5 && owed->alert.faults == hot.faults);
        }
        twice = before;
        CHECK(owe(next, at, way, "", &twice));
        CHECK(owed->alert.event == next.event && owed->texted.count == 0);
        // One that says something else has a time of its own for the id: another event, or another fault
        // beside the first. The first again, later, leaves that one: of the faults it names none but
        // those two, and of LOAD's it is another event than the one that waits.
        twice = before;
        owed->texted.count = 0;
        CHECK(owe(next, at + 3, way, "", &twice));
        CHECK(owed->at == at + 3 && owed->mailAt == at + 3);
        CHECK(owe(*a, at + 9, way, "", &twice));
        CHECK(owed->at == at + 9 && owed->mailAt == (a == &fault ? at + 3 : at + 9));
        CHECK(a == &fault ? owed->alert.faults == (fault.faults | other.faults) : owed->alert.event == a->event);
        // Of two that were joined, the later one again, or both. The first one again joins them once more.
        twice = before;
        owed->texted.count = 0;
        CHECK(owe(next, at + 60, way, "", &twice));
        owed->triedMs = 77;
        const Record joined = twice;
        CHECK(!owe(next, at + 60, way, "", &twice));
        if (a == &fault) {
          Alert all = next;
          all.faults |= fault.faults;
          CHECK(!owe(all, at + 60, way, "", &twice));
          CHECK(memcmp(&twice, &joined, sizeof(joined)) == 0);
          CHECK(owe(fault, at, way, "", &twice));
          CHECK(memcmp(&twice, &joined, sizeof(joined)) == 0);
        }
      }
    }
  }
  for (uint8_t kind = 0; kind < KINDS; ++kind) {
    for (uint8_t way = 0; way < WAYS; ++way) {
      Record one = newRecord();
      one.owed[kind][way].alert.event = kind == OF_LOAD ? EVENT_CUT : EVENT_FAULT;
      CHECK(owesAny(one));
    }
  }

  // One of LOAD's takes the place of the one before it.
  Owed load = owedAfter(owedOf(nearCut, T0 + 60), cut, T0 + 60);
  CHECK(load.alert.event == EVENT_CUT && load.alert.batteryVolts == 11.4f && load.at == T0 + 60 && load.alert.faults == 0);
  load = owedAfter(load, onAgain, T0 + 70);
  CHECK(load.alert.event == EVENT_ON && load.at == T0 + 70);

  // What takes an owed one's place, or its sense: a newer word of LOAD that is another one, ...
  struct Case {
    const Alert *owed;
    const Alert *newer;  // nullptr: the report
    const char *day;
    bool over;
  };
  const Case CASES[] = {
      {&nearCut, &nearCut, "", false},
      {&nearCut, &cut, "", true},
      {&nearCut, &clear, "", true},
      {&cut, &onAgain, "", true},
      {&onAgain, &nearCut, "", true},
      {&onAgain, &clear, "", false},  // LOAD is on, and says so
      {&clear, &onAgain, "", false},
      {&nearCut, &fault, "", false},
      {&fault, &nearCut, "", false},
      {&fault, &other, "", false},
      {&nearCut, nullptr, "{\"chg\":{\"ls\":1,\"flt\":[0,0,0]}}", true},
      {&nearCut, nullptr, "{\"chg\":{\"ls\":1,\"cut\":1}}", false},
      {&nearCut, nullptr, "{\"chg\":{\"flt\":[0,0,0]}}", false},
      {&onAgain, nullptr, "{\"chg\":{\"ls\":1}}", false},
      {&onAgain, nullptr, "{\"chg\":{\"ls\":5}}", true},
      // (one of a controller that starts up, or of LOAD off after a fault or by a command, says nothing
      // of the battery)
      {&nearCut, nullptr, "{\"chg\":{\"ls\":0,\"flt\":[0,0,0]}}", false},
      {&nearCut, nullptr, "{\"chg\":{\"ls\":4,\"flt\":[0,2,0]}}", false},
      {&nearCut, nullptr, "{\"chg\":{\"ls\":5}}", false},
      {&cut, nullptr, "{\"chg\":{\"ls\":0}}", false},
      {&cut, nullptr, "{\"chg\":{\"ls\":4}}", false},
      {&cut, nullptr, "{\"chg\":{\"ls\":1}}", true},
      {&clear, nullptr, "{\"chg\":{\"ls\":0}}", false},
      {&clear, nullptr, "{\"chg\":{\"ls\":4}}", false},
      {&clear, nullptr, "{\"chg\":{\"ls\":3,\"cut\":2}}", true},
      {&onAgain, nullptr, "{\"chg\":{\"ls\":0}}", false},
      // ... and a report that had read all the faults, and has none of its.
      {&fault, nullptr, "{\"chg\":{\"ls\":1,\"flt\":[0,0,0]}}", true},
      {&fault, nullptr, "{\"chg\":{\"ls\":1,\"flt\":[0,2,0]}}", false},
      {&fault, nullptr, "{\"chg\":{\"ls\":1,\"flt\":[16,0,0],\"fltp\":1}}", false},
      {&fault, nullptr, "{\"chg\":{\"ls\":1}}", false},
  };
  for (const Case &c : CASES) {
    for (bool late : {false, true}) {  // the newer note first
      Record o = newRecord();
      if (!late) {
        noteAlert(*c.owed, T0, &o);
        CHECK(!overruled(*c.owed, T0, o));
      }
      if (c.newer != nullptr) {
        noteAlert(*c.newer, T0 + 60, &o);
      } else {
        CHECK(dayOf(&o, T0 + 60, c.day));
      }
      if (late) {
        noteAlert(*c.owed, T0, &o);
      }
      CHECK(overruled(*c.owed, T0, o) == c.over);
      CHECK(wantsText(*c.owed, T0, T0 + 90, o) == !c.over);
      // One of its own time says nothing against it, nor does an older one.
      for (uint32_t at : {T0, T0 + 60}) {
        Record same = newRecord();
        noteAlert(*c.owed, T0 + 60, &same);
        if (c.newer != nullptr) {
          noteAlert(*c.newer, at, &same);
        } else {
          dayOf(&same, at, c.day);
        }
        CHECK(!overruled(*c.owed, T0 + 60, same));
      }
    }
  }

  // Of the faults that are owed together, a report that had read all of them ends each one by its own
  // time: those that were told of before it, and that it does not name.
  struct Between {
    uint32_t at;            // the report's time; the overload was told of at T0, the panel's voltage at T0 + 120
    const char *day;
    bool overload, panel;   // whether they stand
  };
  static const Between BETWEEN[] = {
      {T0 - 60, "{\"chg\":{\"flt\":[0,0,0]}}", true, true},
      {T0, "{\"chg\":{\"flt\":[0,0,0]}}", true, true},
      {T0 + 60, "{\"chg\":{\"flt\":[0,0,0]}}", false, true},
      {T0 + 60, "{\"chg\":{\"flt\":[4,0,0]}}", false, true},
      {T0 + 60, "{\"chg\":{\"flt\":[0,2,0]}}", true, true},
      {T0 + 60, "{\"chg\":{\"flt\":[0,0,0],\"fltp\":1}}", true, true},
      {T0 + 60, "{\"chg\":{\"ls\":1}}", true, true},
      {T0 + 120, "{\"chg\":{\"flt\":[0,0,0]}}", false, true},
      {T0 + 180, "{\"chg\":{\"flt\":[0,0,0]}}", false, false},
      {T0 + 180, "{\"chg\":{\"flt\":[0,2,0]}}", true, false},
      {T0 + 180, "{\"chg\":{\"flt\":[16,0,0]}}", false, true},
      {T0 + 180, "{\"chg\":{\"flt\":[16,2,0]}}", true, true},
      {T0 + 180, "{\"chg\":{\"flt\":[4,0,0]}}", false, false},
      {T0 + 180, "{\"chg\":{\"flt\":[0,0,0],\"fltp\":1}}", true, true},
  };
  for (const Between &c : BETWEEN) {
    for (int order = 0; order < 6; ++order) {  // the three notes in each order
      static const int ORDERS[6][3] = {{0, 1, 2}, {0, 2, 1}, {1, 0, 2}, {1, 2, 0}, {2, 0, 1}, {2, 1, 0}};
      Record two = newRecord();
      const Owed &owed = two.owed[OF_FAULTS][BY_EMAIL];
      for (int note : ORDERS[order]) {
        if (note == 2) {
          dayOf(&two, c.at, c.day);
          continue;
        }
        const Alert &a = note == 0 ? fault : other;
        const uint32_t at = note == 0 ? T0 : T0 + 120;
        noteAlert(a, at, &two);
        owe(a, at, BY_EMAIL, "", &two);
      }
      CHECK_NUM(owed.at, T0 + 120);
      CHECK_NUM(standing(owed.alert.faults, owed.at, two), (c.overload ? fault.faults : 0) | (c.panel ? other.faults : 0));
      CHECK(overruled(owed.alert, owed.at, two) == (!c.overload && !c.panel));
      CHECK(wantsText(owed.alert, owed.at, T0 + 200, two) == (c.overload || c.panel));
      // What the last text named is no news: here the one that stands, or the one that does not.
      noteTold(other, T0 + 120, T0 + 190, &two);
      CHECK(wantsText(owed.alert, owed.at, T0 + 200, two) == c.overload);
    }
  }
  // Each condition by its own bit and its own time.
  const uint32_t all = (1ul << CONDITION_COUNT) - 1ul;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    const uint32_t one = 1ul << i;
    Record each = newRecord();
    noteNewest(all, T0, each.faultAt);
    CHECK_NUM(standing(all, T0, each), all);
    each.overAt[i] = T0 + 60;
    CHECK_NUM(standing(all, T0, each), all & ~one);
    CHECK_NUM(standing(all, T0 + 90, each), all & ~one);  // joined by a newer one, which does not name it
    noteNewest(one, T0 + 60, each.faultAt);
    CHECK_NUM(standing(all, T0, each), all & ~one);  // the alarm is of the time before
    CHECK_NUM(standing(all, T0 + 59, each), all & ~one);
    CHECK_NUM(standing(all, T0 + 60, each), all);
  }
  // A fault that raises no alarm by itself does not keep one of the others going.
  Record hot = newRecord();
  const Alert withHot = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_HOT));
  noteAlert(withHot, T0, &hot);
  CHECK(dayOf(&hot, T0 + 60, "{\"chg\":{\"flt\":[0,0,32]}}"));
  CHECK_NUM(standing(withHot.faults, T0 + 60, hot), withHot.faults & ~alertsOf(withHot.faults));
  CHECK(overruled(withHot, T0, hot));
  // One that names no fault that is known, "a fault", goes by its own time.
  const Alert unnamed = alertOf(EVENT_FAULT, 12.6f, 0.0f);
  CHECK(overruled(unnamed, T0 + 59, hot) && !overruled(unnamed, T0 + 60, hot) && !overruled(unnamed, T0, newRecord()));

  // Told by a text or by an email, the same is held back for twelve hours, and no other: of LOAD the
  // last one that was told, and of the faults all of that time.
  Record told = newRecord();
  noteTold(nearCut, T0, T0, &told);
  noteTold(fault, T0 + 60, T0 + 60, &told);
  noteTold(other, T0 + 120, T0 + 120, &told);
  noteAlert(nearCut, T0 + 200, &told);
  CHECK(!wantsText(nearCut, T0 + 200, T0 + 200, told));
  CHECK(!wantsText(fault, T0 + 200, T0 + 200, told));
  CHECK(!wantsText(other, T0 + 200, T0 + 200, told));
  noteAlert(cut, T0 + 300, &told);
  CHECK(wantsText(cut, T0 + 300, T0 + 300, told));
  noteTold(cut, T0 + 300, T0 + 300, &told);
  noteAlert(nearCut, T0 + 400, &told);
  CHECK(wantsText(nearCut, T0 + 400, T0 + 400, told));
}

// The site that a client's note gives is kept with what the server knows of its charger, for the tries
// at a text or an email that have no note. Whole up to the 31 characters that a client's settings
// hold, and cut there. A note that gives none leaves the one from before.
static void testSiteKept() {
  // keepSite() by itself: whole up to 31 characters, cut after them, and nothing written beside it.
  struct Guarded {
    char before[8], site[SITE_MAX], after[8];
  } g;
  memset(&g, 1, sizeof(g));
  keepSite("North pasture", g.site);
  CHECK_TEXT(g.site, "North pasture");
  keepSite("Yard", g.site);  // nothing of the longer one from before is left behind it
  CHECK_TEXT(g.site, "Yard");
  CHECK(g.site[5] == ' ' && g.site[6] == 'p');  // nor is more written than the name and its end mark
  keepSite("", g.site);      // a note that gives none: none, and not the one from before
  CHECK_TEXT(g.site, "");
  keepSite("Yard", g.site);
  keepSite(nullptr, g.site);
  CHECK_TEXT(g.site, "");
  CHECK_NUM(SITE_MAX, 32);
  CHECK(sizeof(Owed::site) == SITE_MAX && sizeof(Record::heldSite) == SITE_MAX && sizeof(HeldNote::site) == SITE_MAX);
  const std::string longest = "The longest name of a site, 31c", longer = longest + " and more than that";
  CHECK_NUM(longest.size(), SITE_MAX - 1);
  keepSite(longest.c_str(), g.site);
  CHECK_TEXT(g.site, longest);
  keepSite("Yard", g.site);
  keepSite(longer.c_str(), g.site);
  CHECK_TEXT(g.site, longest);
  for (size_t i = 0; i < sizeof(g.before); ++i) {
    CHECK(g.before[i] == 1 && g.after[i] == 1);
  }

  // What is owed: each text and each email by itself.
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f), cut = alertOf(EVENT_CUT, 11.4f, 11.5f);
  const Alert fault = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  const Alert other = alertOf(EVENT_FAULT, 12.7f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
  const Alert shorted = alertOf(EVENT_FAULT, 12.8f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0));
  const auto sites = [](const Record &r) {
    std::string all;
    for (uint8_t kind = 0; kind < KINDS; ++kind) {
      for (uint8_t way = 0; way < WAYS; ++way) {
        const Owed &owed = r.owed[kind][way];
        all += std::string(all.empty() ? "" : "|") + (owed.alert.event != EVENT_NONE ? owed.site : "-");
      }
    }
    return all;  // LOAD's text and email, the faults', and the rest of the faults'
  };
  Record r = newRecord();
  CHECK_TEXT(sites(r), "-|-|-|-|-|-");
  for (uint8_t way = 0; way < WAYS; ++way) {
    CHECK(owe(nearCut, T0, way, "Silas", &r));
  }
  CHECK_TEXT(sites(r), "Silas|Silas|-|-|-|-");
  // A fault's note, after the client got another name: LOAD's text and email are of the note before.
  CHECK(owe(fault, T0 + 60, BY_TEXT, "Silas west", &r));
  CHECK_TEXT(sites(r), "Silas|Silas|Silas west|-|-|-");
  CHECK(owe(fault, T0 + 60, BY_EMAIL, "Silas west", &r));
  CHECK_TEXT(sites(r), "Silas|Silas|Silas west|Silas west|-|-");
  // The same note once more is owed as it is, whatever it is said to be of.
  CHECK(!owe(fault, T0 + 60, BY_TEXT, "Elsewhere", &r) && !owe(nearCut, T0, BY_EMAIL, "Elsewhere", &r));
  CHECK_TEXT(sites(r), "Silas|Silas|Silas west|Silas west|-|-");
  // The next one of LOAD's takes the place of the one before it, with its site: a shorter one, none.
  CHECK(owe(cut, T0 + 120, BY_TEXT, "Pit", &r));
  CHECK_TEXT(sites(r), "Pit|Silas|Silas west|Silas west|-|-");
  CHECK(owe(cut, T0 + 120, BY_EMAIL, "", &r));
  CHECK_TEXT(sites(r), "Pit||Silas west|Silas west|-|-");
  CHECK(owe(nearCut, T0 + 180, BY_EMAIL, nullptr, &r));
  CHECK_TEXT(sites(r), "Pit||Silas west|Silas west|-|-");
  // An older one of LOAD's that comes late leaves the newer one, and its site.
  CHECK(owe(nearCut, T0 + 90, BY_TEXT, "Old name", &r));
  CHECK(r.owed[OF_LOAD][BY_TEXT].alert.event == EVENT_CUT && r.owed[OF_LOAD][BY_TEXT].at == T0 + 120);
  CHECK_TEXT(sites(r), "Pit||Silas west|Silas west|-|-");
  // Faults join: the email of both has the newer note's site, as it has its time and its voltage, in
  // whichever order the two notes come.
  CHECK(owe(other, T0 + 240, BY_EMAIL, "Silas north", &r));
  CHECK(r.owed[OF_FAULTS][BY_EMAIL].alert.faults == (fault.faults | other.faults) && r.owed[OF_FAULTS][BY_EMAIL].at == T0 + 240);
  CHECK_TEXT(sites(r), "Pit||Silas west|Silas north|-|-");
  CHECK(owe(shorted, T0 + 200, BY_EMAIL, "Old name", &r));
  CHECK(r.owed[OF_FAULTS][BY_EMAIL].alert.faults == (fault.faults | other.faults | shorted.faults));
  CHECK(r.owed[OF_FAULTS][BY_EMAIL].at == T0 + 240 && r.owed[OF_FAULTS][BY_EMAIL].alert.batteryVolts == 12.7f);
  CHECK_TEXT(sites(r), "Pit||Silas west|Silas north|-|-");
  // A text of the faults that some numbers have stays for the others as it is, with its site, while
  // the next alarm, of another site, is for all of them.
  r.owed[OF_FAULTS][BY_TEXT].texted.add(5);
  CHECK(owe(other, T0 + 300, BY_TEXT, "Silas north", &r));
  CHECK_TEXT(sites(r), "Pit||Silas north|Silas north|Silas west|-");
  CHECK(r.owed[REST_OF_FAULTS][BY_TEXT].alert.faults == fault.faults && r.owed[REST_OF_FAULTS][BY_TEXT].at == T0 + 60);
  // With one such text waiting already the two are joined, under the site of the newer of the two.
  r.owed[OF_FAULTS][BY_TEXT].texted.add(5);
  CHECK(owe(shorted, T0 + 360, BY_TEXT, "Silas south", &r));
  CHECK_TEXT(sites(r), "Pit||Silas south|Silas north|Silas north|-");
  CHECK(r.owed[REST_OF_FAULTS][BY_TEXT].alert.faults == (fault.faults | other.faults) && r.owed[REST_OF_FAULTS][BY_TEXT].at == T0 + 300);
  // And where the one that waits is the newer of the two, it keeps its own.
  Record late = newRecord();
  CHECK(owe(fault, T0 + 500, BY_TEXT, "Newer", &late));
  late.owed[OF_FAULTS][BY_TEXT].texted.add(5);
  CHECK(owe(other, T0 + 400, BY_TEXT, "Older", &late));
  CHECK_TEXT(sites(late), "-|-|Older|-|Newer|-");
  late.owed[OF_FAULTS][BY_TEXT].texted.add(5);
  CHECK(owe(shorted, T0 + 450, BY_TEXT, "Between", &late));
  CHECK_TEXT(sites(late), "-|-|Between|-|Newer|-");
  CHECK(late.owed[REST_OF_FAULTS][BY_TEXT].at == T0 + 500 && late.owed[REST_OF_FAULTS][BY_TEXT].alert.faults == (fault.faults | other.faults));
  // The longest name is kept whole, and a longer one up to there, with nothing written beside it.
  Record full = newRecord();
  CHECK(owe(nearCut, T0, BY_TEXT, longer.c_str(), &full));
  CHECK_TEXT(full.owed[OF_LOAD][BY_TEXT].site, longest);
  CHECK_NUM(full.owed[OF_LOAD][BY_TEXT].mailAt, T0);
  CHECK(full.owed[OF_LOAD][BY_TEXT].triedMs == 0 && full.owed[OF_LOAD][BY_TEXT].texted.count == 0);

  // What is held back: LOAD's last alarm with its note's site, the newest one's in whichever order they
  // come, and the faults each with that of its own note (testHeldNotes()). The note that shows one to be
  // news is no part of it.
  const uint32_t HOUR = 3600UL, NOW = T0 + 40 * HOUR;
  const Alert clear = alertOf(EVENT_CLEAR, 12.6f, 11.5f);
  const auto heldOf = [&nearCut, HOUR](std::initializer_list<std::pair<uint32_t, const char *>> again) {
    Record held = newRecord();
    noteAlert(nearCut, T0, &held);
    CHECK(tells(nearCut, T0, T0 + 90, &held, "First"));
    for (const auto &one : again) {
      noteAlert(nearCut, T0 + one.first * HOUR, &held);
      CHECK(!tells(nearCut, T0 + one.first * HOUR, T0 + 8 * HOUR, &held, one.second));
    }
    return held;
  };
  struct Held {
    Record r;
    const char *site;
  };
  for (Held h : {Held{heldOf({{2, "Second"}}), "Second"}, Held{heldOf({{2, "Second"}, {5, "Fifth"}}), "Fifth"},
                 Held{heldOf({{5, "Fifth"}, {2, "Second"}}), "Fifth"}, Held{heldOf({{2, "Second"}, {5, ""}}), ""},
                 Held{heldOf({{5, nullptr}, {2, "Second"}}), ""}}) {
    CHECK_TEXT(h.r.heldSite, h.site);
    CHECK_TEXT(heldNotes(h.r), "");
    CHECK_TEXT(tellsLate(NOW, &h.r), "");
    noteAlert(clear, T0 + HOUR, &h.r);
    const std::string at = std::to_string(h.r.heldAt);
    CHECK_TEXT(tellsLate(NOW, &h.r), "load_cut_near " + at + " 11.6" + (h.site[0] != '\0' ? std::string(" @") + h.site : ""));
    CHECK_TEXT(tellsLate(NOW, &h.r), "");
  }
  // An alarm that is news is not held, and leaves the site of what is.
  Record news = heldOf({{2, "Second"}});
  noteAlert(cut, T0 + 3 * HOUR, &news);
  CHECK(tells(cut, T0 + 3 * HOUR, T0 + 8 * HOUR, &news, "Third"));
  CHECK_TEXT(news.heldSite, "Second");

  const Words load = words(0, SS_LOAD_FAULT_OVERCURRENT, 0), panel = words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0);
  const char *const NONE = "{\"chg\":{\"flt\":[0,0,0]}}";
  const auto comes = [NOW](const Words &faults, float battery, uint32_t at, const char *site, Record *to) {
    const Alert a = alertOf(EVENT_FAULT, battery, 0.0f, faults);
    noteAlert(a, at, to);
    return tells(a, at, NOW, to, site);
  };
  for (bool lastFirst : {false, true}) {
    Record faults = newRecord();
    CHECK(comes(joined(load, panel), 12.6f, T0, "First", &faults));
    CHECK_TEXT(heldNotes(faults), "");
    // Two that are held back, of two sites, and told together: the newer of them counts, as its voltage does.
    if (lastFirst) {
      CHECK(!comes(panel, 12.9f, T0 + 30 * HOUR, "Thirtieth", &faults));
    }
    CHECK(!comes(load, 12.7f, T0 + 27 * HOUR, "Twenty-seventh", &faults));
    if (!lastFirst) {
      CHECK(!comes(panel, 12.9f, T0 + 30 * HOUR, "Thirtieth", &faults));
    }
    CHECK_TEXT(heldNotes(faults), "+97200 12.7 @Twenty-seventh; +108000 12.9 @Thirtieth");
    CHECK_TEXT(faults.heldSite, "");
    dayOf(&faults, T0 + 25 * HOUR, NONE);
    CHECK_TEXT(tellsLate(NOW, &faults),
               "charger_fault " + std::to_string(T0 + 30 * HOUR) + " 12.9 overload on LOAD, panel voltage too high @Thirtieth");
    CHECK_TEXT(tellsLate(NOW, &faults), "");
  }
  // An alarm of which all is news has no part in what is held back, nor has its site.
  Record apart = newRecord();
  CHECK(comes(load, 12.6f, T0, "First", &apart));
  CHECK(!comes(load, 12.9f, T0 + 30 * HOUR, "Thirtieth", &apart));
  CHECK(comes(panel, 13.1f, T0 + 31 * HOUR, "Thirty-first", &apart));
  CHECK_TEXT(heldNotes(apart), "+108000 12.9 @Thirtieth");
  dayOf(&apart, T0 + 25 * HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW, &apart), "charger_fault " + std::to_string(T0 + 30 * HOUR) + " 12.9 overload on LOAD @Thirtieth");

  // Both kinds held back, each of another site, and told after one note: each under its own.
  Record both = heldOf({{2, "Of LOAD"}});
  CHECK(comes(load, 12.6f, T0, "First", &both));
  CHECK(!comes(load, 12.9f, T0 + 3 * HOUR, "Of the fault", &both));
  noteAlert(clear, T0 + HOUR, &both);
  dayOf(&both, T0 + HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW, &both), "load_cut_near " + std::to_string(T0 + 2 * HOUR) + " 11.6 @Of LOAD; charger_fault " +
                                        std::to_string(T0 + 3 * HOUR) + " 12.9 overload on LOAD @Of the fault");
}

// The held alarms of the faults by their notes (the review's twenty-ninth round). Each fault goes by the
// newest alarm that names it, and a late daily report can show one fault to be news and not another: what
// is told then has the time, the voltage and the site of the newest note among those whose faults it
// names, and not those of a newer alarm that stays held. (One voltage and one site were kept for all of
// them: the last alarm's.)
static void testHeldNotes() {
  const uint32_t HOUR = 3600UL, NOW = T0 + 40 * HOUR;
  const Words load = words(0, SS_LOAD_FAULT_OVERCURRENT, 0), panel = words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0);
  const Words shorted = words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0), hvd = words(SS_ARRAY_FAULT_BATTERY_HVD, 0, 0);
  const Words fets = words(SS_ARRAY_FAULT_FETS_SHORTED, 0, 0);
  const char *const NONE = "{\"chg\":{\"flt\":[0,0,0]}}";
  const char *const PANEL_STILL = "{\"chg\":{\"flt\":[16,0,0]}}", *const LOAD_STILL = "{\"chg\":{\"flt\":[0,2,0]}}";
  const auto comes = [NOW](const Words &faults, float battery, uint32_t at, const char *site, Record *to) {
    const Alert a = alertOf(EVENT_FAULT, battery, 0.0f, faults);
    noteAlert(a, at, to);
    return tells(a, at, NOW, to, site);
  };
  const auto told = [](uint32_t at, const char *rest) { return "charger_fault " + std::to_string(at) + rest; };
  const uint32_t OLDER = T0 + 27 * HOUR, NEWER = T0 + 30 * HOUR;

  // Two alarms that are held back, of another fault each, of two voltages and two sites, in whichever
  // order they come. A report from before both that still names the one fault: the other one's alarm is
  // news, under its own note's time, voltage and site. The next report has the first one over too.
  for (bool newerFirst : {false, true}) {
    for (bool olderIsNews : {true, false}) {
      Record r = newRecord();
      CHECK(comes(joined(load, panel), 12.6f, T0, "First", &r));
      for (bool newer : {newerFirst, !newerFirst}) {
        CHECK(!comes(newer ? panel : load, newer ? 12.9f : 12.7f, newer ? NEWER : OLDER, newer ? "Thirtieth" : "Twenty-seventh", &r));
      }
      CHECK_TEXT(heldNotes(r), "+97200 12.7 @Twenty-seventh; +108000 12.9 @Thirtieth");
      CHECK_TEXT(tellsLate(NOW, &r), "");
      const std::string older = told(OLDER, " 12.7 overload on LOAD @Twenty-seventh");
      const std::string newer = told(NEWER, " 12.9 panel voltage too high @Thirtieth");
      dayOf(&r, T0 + 25 * HOUR, olderIsNews ? PANEL_STILL : LOAD_STILL);
      CHECK_TEXT(tellsLate(NOW, &r), olderIsNews ? older : newer);
      // The other one's note stays for it, and that of what was told is no fault's any more.
      CHECK_TEXT(heldNotes(r), olderIsNews ? "+108000 12.9 @Thirtieth" : "+97200 12.7 @Twenty-seventh");
      CHECK_TEXT(tellsLate(NOW, &r), "");
      dayOf(&r, T0 + 26 * HOUR, NONE);
      CHECK_TEXT(tellsLate(NOW, &r), olderIsNews ? newer : older);
      CHECK_TEXT(heldNotes(r), "");
      CHECK_TEXT(tellsLate(NOW, &r), "");
    }
  }

  // An alarm of two faults, and a newer one that names one of them again: that fault goes by the newer
  // note, the other one by the older, which is kept for it.
  for (bool newerFirst : {false, true}) {
    for (bool olderIsNews : {true, false}) {
      Record r = newRecord();
      CHECK(comes(joined(load, panel), 12.6f, T0, "First", &r));
      for (bool newer : {newerFirst, !newerFirst}) {
        CHECK(!comes(newer ? panel : joined(load, panel), newer ? 12.9f : 12.7f, newer ? NEWER : OLDER, newer ? "Thirtieth" : "", &r));
      }
      CHECK_TEXT(heldNotes(r), "+97200 12.7; +108000 12.9 @Thirtieth");
      dayOf(&r, T0 + 25 * HOUR, olderIsNews ? PANEL_STILL : LOAD_STILL);
      CHECK_TEXT(tellsLate(NOW, &r), olderIsNews ? told(OLDER, " 12.7 overload on LOAD") : told(NEWER, " 12.9 panel voltage too high @Thirtieth"));
    }
  }
  // A newer alarm that names all that an older one names: the older one's note is no fault's any more,
  // and its place is the next note's.
  Record over = newRecord();
  CHECK(comes(joined(load, panel), 12.6f, T0, "First", &over));
  CHECK(!comes(load, 12.7f, OLDER, "A long name of twenty-seven", &over));
  CHECK(over.faultHeld[0].at == OLDER && over.faultHeld[1].at == 0);
  CHECK(!comes(joined(load, panel), 12.9f, NEWER, "Thirtieth", &over));
  CHECK_TEXT(heldNotes(over), "+108000 12.9 @Thirtieth");
  CHECK(over.faultHeld[0].at == NEWER && over.faultHeld[1].at == 0);
  CHECK(!comes(panel, 13.0f, NEWER + HOUR, "Thirty-first", &over));
  CHECK_TEXT(heldNotes(over), "+108000 12.9 @Thirtieth; +111600 13.0 @Thirty-first");
  CHECK(over.faultHeld[0].at == NEWER && over.faultHeld[1].at == NEWER + HOUR && over.faultHeld[2].at == 0);
  // An older one that comes after them is the newest alarm of no fault, and is not kept.
  CHECK(!comes(joined(load, panel), 12.2f, OLDER - HOUR, "Twenty-sixth", &over));
  CHECK_TEXT(heldNotes(over), "+108000 12.9 @Thirtieth; +111600 13.0 @Thirty-first");
  CHECK(over.faultHeld[2].at == 0 && over.faultHeld[2].batteryVolts == 0.0f && over.faultHeld[2].site[0] == '\0');
  // Of two notes of one time, the last that comes: its voltage and its site, also where it names less.
  CHECK(!comes(load, 13.3f, NEWER, "Thirtieth again", &over));
  CHECK_TEXT(heldNotes(over), "+108000 13.3 @Thirtieth again; +111600 13.0 @Thirty-first");
  CHECK(!comes(panel, 13.4f, NEWER, "No fault's", &over));  // the panel's newest one is of an hour later
  CHECK_TEXT(heldNotes(over), "+108000 13.3 @Thirtieth again; +111600 13.0 @Thirty-first");
  dayOf(&over, T0 + 25 * HOUR, NONE);
  CHECK_TEXT(tellsLate(NOW, &over), told(NEWER + HOUR, " 13.0 overload on LOAD, panel voltage too high @Thirty-first"));

  // An alarm without a time is the newest one of no fault: nothing of it is kept.
  Record timeless = newRecord();
  CHECK(comes(load, 12.6f, T0, "First", &timeless));
  CHECK(!comes(load, 12.7f, 0, "Without a time", &timeless));
  CHECK_TEXT(heldNotes(timeless), "");
  for (const HeldNote &note : timeless.faultHeld) {
    CHECK(note.at == 0 && note.batteryVolts == 0.0f && note.site[0] == '\0');
  }
  // Nor is anything of an alarm of which all is news.
  CHECK(comes(panel, 12.8f, T0 + HOUR, "News", &timeless));
  CHECK_TEXT(heldNotes(timeless), "");
  CHECK(timeless.faultHeld[0].at == 0 && timeless.faultHeld[0].batteryVolts == 0.0f);

  // HELD_NOTES of them are kept, the newest ones. Five faults that were told, and then an alarm of each,
  // an hour apart, in every order of arrival: the oldest one's fault is held all the same, and what is told
  // of it alone has no voltage and no site of its note. Of each of the others it has its own.
  CHECK_NUM(HELD_NOTES, 4);
  const Words FIVE[] = {load, panel, shorted, hvd, fets};
  static const char *const NAMES[] = {"overload on LOAD", "panel voltage too high", "short circuit on LOAD", "battery voltage too high",
                                      "charging transistor shorted"};
  static const char *const STILL[] = {"[26,1,0]", "[10,3,0]", "[26,2,0]", "[18,3,0]", "[24,3,0]"};  // all but the one
  int orders = 0;
  int order[] = {0, 1, 2, 3, 4};
  do {
    ++orders;
    for (int news = 0; news < 5; ++news) {
      Record r = newRecord();
      CHECK(comes(joined(joined(load, panel), joined(shorted, joined(hvd, fets))), 12.6f, T0, "First", &r));
      for (int i : order) {
        const std::string site = "Site " + std::to_string(i);
        CHECK(!comes(FIVE[i], 12.0f + 0.1f * (float)i, OLDER + (uint32_t)i * HOUR, site.c_str(), &r));
      }
      CHECK_TEXT(heldNotes(r), "+100800 12.1 @Site 1; +104400 12.2 @Site 2; +108000 12.3 @Site 3; +111600 12.4 @Site 4");
      const std::string day = std::string("{\"chg\":{\"flt\":") + STILL[news] + "}}";
      dayOf(&r, T0 + 25 * HOUR, day.c_str());
      const std::string one = news == 0 ? std::string(" 0.0 ") + NAMES[0]
                                        : " 12." + std::to_string(news) + " " + NAMES[news] + " @Site " + std::to_string(news);
      CHECK_TEXT(tellsLate(NOW, &r), told(OLDER + (uint32_t)news * HOUR, one.c_str()));
      // The others together: the newest one's, which is kept in every case.
      dayOf(&r, T0 + 26 * HOUR, NONE);
      std::string others;
      for (int i = 0; i < 5; ++i) {
        // (in the order of CONDITIONS)
        static const int BY_CONDITION[] = {2, 0, 3, 1, 4};
        const int f = BY_CONDITION[i];
        others += f != news ? (others.empty() ? "" : ", ") + std::string(NAMES[f]) : "";
      }
      const int newest = news == 4 ? 3 : 4;
      const std::string volts = " 12." + std::to_string(newest) + " ";
      CHECK_TEXT(tellsLate(NOW, &r), told(OLDER + (uint32_t)newest * HOUR, volts.c_str()) + others + " @Site " + std::to_string(newest));
    }
  } while (std::next_permutation(order, order + 5));
  CHECK_NUM(orders, 120);
  // Once the oldest one's fault is told, its place among the four is free again.
  Record room = newRecord();
  CHECK(comes(joined(joined(load, panel), joined(shorted, joined(hvd, fets))), 12.6f, T0, "First", &room));
  for (int i = 0; i < 4; ++i) {
    CHECK(!comes(FIVE[i], 12.0f + 0.1f * (float)i, OLDER + (uint32_t)i * HOUR, "", &room));
  }
  dayOf(&room, T0 + 25 * HOUR, "{\"chg\":{\"flt\":[26,3,0]}}");  // all of them still
  CHECK_TEXT(tellsLate(NOW, &room), "");
  CHECK_TEXT(heldNotes(room), "+97200 12.0; +100800 12.1; +104400 12.2; +108000 12.3");
  dayOf(&room, T0 + 25 * HOUR + 60, "{\"chg\":{\"flt\":[26,1,0]}}");  // the overload is over
  CHECK_TEXT(tellsLate(NOW, &room), told(OLDER, " 12.0 overload on LOAD"));
  CHECK(!comes(fets, 12.4f, OLDER + 4 * HOUR, "Site 4", &room));
  CHECK_TEXT(heldNotes(room), "+100800 12.1; +104400 12.2; +108000 12.3; +111600 12.4 @Site 4");

  // What is told of a fault whose note is not kept names no site, also right after LOAD's held warning,
  // which has one, turned out to be no news: that one's site is not the fault's.
  Record mixed = newRecord();
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f);
  noteAlert(nearCut, T0, &mixed);
  CHECK(tells(nearCut, T0, NOW, &mixed, "First"));
  CHECK(comes(joined(joined(load, panel), joined(shorted, joined(hvd, fets))), 12.6f, T0, "First", &mixed));
  noteAlert(nearCut, NEWER + 60, &mixed);
  CHECK(!tells(nearCut, NEWER + 60, NOW, &mixed, "Of LOAD"));
  noteLoad(LOAD_STATE_ON, CUT_NONE, NEWER + 90, &mixed);  // and LOAD was clear of its cut-off after that
  for (int i = 0; i < 5; ++i) {
    CHECK(!comes(FIVE[i], 12.0f + 0.1f * (float)i, OLDER + (uint32_t)i * HOUR, "Of a fault", &mixed));
  }
  CHECK_TEXT(mixed.heldSite, "Of LOAD");
  dayOf(&mixed, T0 + 25 * HOUR, "{\"chg\":{\"ls\":1,\"flt\":[26,1,0]}}");
  CHECK_TEXT(tellsLate(NOW, &mixed), told(OLDER, " 0.0 overload on LOAD"));
  CHECK_NUM(mixed.held.event, EVENT_NONE);
}

// A fault that was over by a daily report and came back, with the five notes of it in any order. What
// comes late of the first time gets no text, and what is owed of it goes out no more, though the fault is
// there again: that has an alarm of its own, which is told in each of the orders.
// The time in the id of an email that is owed (mailTime()): the one at which it came to say what it says,
// and where a newer note had it otherwise since, that note's. The email is of what came back then, and
// the bridge must not take it for the one of before, which the Notecard may have of a try whose answer
// was lost. (The review's eighteenth round: with the first one's id, a fault that a daily report had over
// and that was back before the next try got no email of its own.)
static void testEmailIdsTime() {
  const Alert fault = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  const Alert other = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, 0, 0));
  const Alert hot = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, 0, SS_ALARM_HOT));
  const Alert third = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0));
  CHECK(alertsOf(hot.faults) == 0 && alertsOf(third.faults) != 0 && (third.faults & (fault.faults | other.faults)) == 0);
  const auto bitOf = [](uint32_t set) {
    uint8_t i = 0;
    while (((set >> i) & 1u) == 0) {
      ++i;
    }
    return i;
  };

  // The faults: a report that has one of those that the email names over, after the email's time.
  Record r = newRecord();
  Owed *owed = &r.owed[OF_FAULTS][BY_EMAIL];
  owed->alert = fault;
  owed->alert.faults = fault.faults | other.faults | hot.faults;
  owed->at = T0 + 300;
  owed->mailAt = T0 + 5;
  CHECK_NUM(mailTime(*owed, r), T0 + 5);
  r.overAt[bitOf(fault.faults)] = T0 + 4;  // before it: the email is of after that
  CHECK_NUM(mailTime(*owed, r), T0 + 5);
  r.overAt[bitOf(fault.faults)] = T0 + 5;  // an alarm of a report's second is the newer one
  CHECK_NUM(mailTime(*owed, r), T0 + 5);
  r.overAt[bitOf(fault.faults)] = T0 + 6;
  CHECK_NUM(mailTime(*owed, r), T0 + 6);
  r.overAt[bitOf(other.faults)] = T0 + 200;  // the newest of them
  CHECK_NUM(mailTime(*owed, r), T0 + 200);
  r.overAt[bitOf(fault.faults)] = T0 + 100;
  CHECK_NUM(mailTime(*owed, r), T0 + 200);
  // Not by one that the email does not name, or that raises no alarm and is in no email's words or id.
  r.overAt[bitOf(third.faults)] = T0 + 250;
  r.overAt[bitOf(hot.faults)] = T0 + 260;
  CHECK_NUM(mailTime(*owed, r), T0 + 200);
  owed->alert.faults |= third.faults;
  CHECK_NUM(mailTime(*owed, r), T0 + 250);
  // What is said of LOAD has no part in it.
  noteLoad(LOAD_STATE_ON, CUT_NONE, T0 + 280, &r);
  noteLoad(LOAD_STATE_LVD, CUT_OFF, T0 + 290, &r);
  CHECK_NUM(mailTime(*owed, r), T0 + 250);
  CHECK_NUM(owed->mailAt, T0 + 5);  // it is not changed

  // LOAD: word of after the email's time that LOAD was another way than it says.
  static const Event EVENTS[] = {EVENT_NEAR, EVENT_CUT, EVENT_CLEAR, EVENT_ON};
  for (const Event event : EVENTS) {
    Record l = newRecord();
    Owed *ofLoad = &l.owed[OF_LOAD][BY_EMAIL];
    ofLoad->alert = alertOf(event, 12.0f, 11.5f);
    ofLoad->at = T0 + 300;
    ofLoad->mailAt = T0 + 5;
    CHECK_NUM(mailTime(*ofLoad, l), T0 + 5);
    // The faults' reports have no part in it.
    for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
      l.overAt[i] = T0 + 290;
    }
    CHECK_NUM(mailTime(*ofLoad, l), T0 + 5);
    // The same way again says nothing else, nor does another way of before the email.
    l.cutAt[cutOf(event)] = T0 + 100;
    CHECK_NUM(mailTime(*ofLoad, l), T0 + 5);
    for (uint8_t cut = CUT_NONE; cut <= CUT_OFF; ++cut) {
      if (cut != cutOf(event)) {
        l.cutAt[cut] = T0 + 5;
      }
    }
    CHECK_NUM(mailTime(*ofLoad, l), T0 + 5);
    uint32_t newest = T0 + 5;
    for (uint8_t cut = CUT_NONE; cut <= CUT_OFF; ++cut) {
      if (cut != cutOf(event)) {
        l.cutAt[cut] = ++newest + 10;
        CHECK_NUM(mailTime(*ofLoad, l), newest + 10);
      }
    }
    // LOAD off for another reason says otherwise than "on again" alone (otherwiseAt()).
    l.offAt = T0 + 150;
    CHECK_NUM(mailTime(*ofLoad, l), event == EVENT_ON ? T0 + 150 : newest + 10);
  }

  // As the notes bring it about. An email of two faults waits. A report has one of them over, and an
  // alarm of after that has it again: the email names both as before, and is another one. In either order
  // of the two notes; and not where the report has the fault still on, or cannot say.
  struct Case {
    const char *day;
    bool back;
  };
  static const Case CASES[] = {
      {"{\"chg\":{\"flt\":[16,0,0]}}", true},
      {"{\"chg\":{\"flt\":[16,2,0]}}", false},
      {"{\"chg\":{\"flt\":[16,0,0],\"fltp\":1}}", false},
      {"{\"chg\":{\"ls\":1}}", false},
  };
  for (const Case &c : CASES) {
    for (bool reportFirst : {true, false}) {
      Record two = newRecord();
      const Owed &waits = two.owed[OF_FAULTS][BY_EMAIL];
      Alert both = fault;
      both.faults |= other.faults;
      noteAlert(both, T0, &two);
      CHECK(owe(both, T0, BY_EMAIL, "", &two));
      CHECK_NUM(mailTime(waits, two), T0);
      if (reportFirst) {
        CHECK(dayOf(&two, T0 + 60, c.day));
      }
      noteAlert(fault, T0 + 120, &two);
      CHECK_NUM(newsOf(fault.faults, T0 + 120, T0 + 130, two), fault.faults);
      CHECK(owe(fault, T0 + 120, BY_EMAIL, "", &two));
      if (!reportFirst) {
        CHECK_NUM(mailTime(waits, two), T0);
        CHECK(dayOf(&two, T0 + 60, c.day));
      }
      // It names both, by the newer alarm's time, and came to say so at the first one's.
      CHECK(waits.at == T0 + 120 && waits.mailAt == T0);
      CHECK_NUM(alertsOf(standing(waits.alert.faults, waits.at, two)), both.faults);
      CHECK_NUM(mailTime(waits, two), c.back ? T0 + 60 : T0);
      // The same at every try after that, and at an alarm that says the same once more.
      noteAlert(both, T0 + 180, &two);
      CHECK(owe(both, T0 + 180, BY_EMAIL, "", &two));
      CHECK_NUM(mailTime(waits, two), c.back ? T0 + 60 : T0);
    }
  }
  // And a warning: a report of after it has LOAD on without one, and then the warning comes again.
  for (bool otherwise : {true, false}) {
    for (bool reportFirst : {true, false}) {
      const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f);
      Record again = newRecord();
      const Owed &waits = again.owed[OF_LOAD][BY_EMAIL];
      noteAlert(nearCut, T0, &again);
      CHECK(owe(nearCut, T0, BY_EMAIL, "", &again));
      const char *day = otherwise ? "{\"chg\":{\"ls\":1,\"lvd\":11.5}}" : "{\"chg\":{\"ls\":1,\"cut\":1,\"lvd\":11.5}}";
      if (reportFirst) {
        CHECK(dayOf(&again, T0 + 60, day));
        CHECK(overruled(waits.alert, waits.at, again) == otherwise);
      }
      noteAlert(nearCut, T0 + 120, &again);
      CHECK(wantsText(nearCut, T0 + 120, T0 + 130, again));
      CHECK(owe(nearCut, T0 + 120, BY_EMAIL, "", &again));
      if (!reportFirst) {
        CHECK(dayOf(&again, T0 + 60, day));
      }
      CHECK(waits.at == T0 + 120 && waits.mailAt == T0 && !overruled(waits.alert, waits.at, again));
      CHECK_NUM(mailTime(waits, again), otherwise ? T0 + 60 : T0);
    }
  }
}

static void testFaultAgain() {
  const Words overload = words(0, SS_LOAD_FAULT_OVERCURRENT, 0);
  struct Note {
    uint32_t at;
    float volts;      // an alarm's, 0: a daily report
    const char *day;
  };
  enum { FIRST, ITS_DAY, OVER, AGAIN, AGAIN_DAY };
  static const Note NOTES[] = {
      {T0, 12.1f, ""},
      {T0 + 3600, 0.0f, "{\"chg\":{\"flt\":[0,2,0]}}"},
      {T0 + 3600 + DAY, 0.0f, "{\"chg\":{\"flt\":[0,0,0]}}"},
      {T0 + 7200 + DAY, 12.9f, ""},
      {T0 + 3600 + 2 * DAY, 0.0f, "{\"chg\":{\"flt\":[0,2,0]}}"},
  };
  int order[] = {FIRST, ITS_DAY, OVER, AGAIN, AGAIN_DAY};
  do {
    const auto before = [&order](int one, int other) {
      return std::find(order, order + 5, one) < std::find(order, order + 5, other);
    };
    Record told = newRecord(), refused = newRecord();  // the texts go out, and none does
    Owed &owed = refused.owed[OF_FAULTS][BY_TEXT];
    std::string texts;
    uint32_t now = T0 + 3 * DAY;
    bool over = false;
    for (int n : order) {
      const Note &note = NOTES[n];
      over = over || n == OVER;
      now += 60;
      if (note.volts == 0.0f) {
        dayOf(&told, note.at, note.day);
        dayOf(&refused, note.at, note.day);
      } else {
        const Alert a = alertOf(EVENT_FAULT, note.volts, 0.0f, overload);
        noteAlert(a, note.at, &told);
        texts += tells(a, note.at, now, &told) ? (n == FIRST ? "first; " : "again; ") : "";
        noteAlert(a, note.at, &refused);
        if (wantsText(a, note.at, now, refused)) {
          owe(a, note.at, BY_TEXT, "", &refused);
        }
      }
      texts += tellsLate(now, &told);
      if (owed.alert.event != EVENT_NONE && overruled(owed.alert, owed.at, refused)) {
        owed.alert.event = EVENT_NONE;
      }
      CHECK(owed.alert.event == EVENT_NONE || !over || owed.at == NOTES[AGAIN].at);
    }
    // Within minutes of the first one's text the second is news only once the report says that the fault
    // was over between them.
    const bool first = before(FIRST, OVER) && before(FIRST, AGAIN);
    CHECK_TEXT(texts, std::string(first ? "first; " : "") +
                          (!first || before(OVER, AGAIN) ? "again; " : "charger_fault " + std::to_string(NOTES[AGAIN].at) + " 12.9 overload on LOAD"));
    CHECK(owed.alert.event == EVENT_FAULT && owed.at == NOTES[AGAIN].at && owed.alert.batteryVolts == 12.9f);
    CHECK_NUM(standing(owed.alert.faults, owed.at, refused), conditionsOf(overload, false));
  } while (std::next_permutation(order, order + 5));
}

// The notes can reach the server in another order than the client made them. What a newer one says
// stands, part by part, and a late alarm gets a text unless a newer note says otherwise.
static void testLateNotes() {
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f), clear = alertOf(EVENT_CLEAR, 12.6f, 11.5f);
  const uint32_t REPORT = T0 + DAY, NOW = REPORT + 60;

  // The warning after a report that could not read LOAD: no word against it.
  Record blind = newRecord();
  CHECK(dayOf(&blind, REPORT, "{\"chg\":{\"flt\":[0,0,0]}}"));
  noteAlert(nearCut, REPORT - 60, &blind);
  CHECK(tells(nearCut, REPORT - 60, NOW, &blind));
  CHECK_TEXT(pageOf(blind), "{\"chg\":{\"at\":1798086400,\"flt\":\"\"}}");  // LOAD as of that report: not known
  // After one that could, and found LOAD on and clear of the cut-off.
  Record read = newRecord();
  CHECK(dayOf(&read, REPORT, "{\"chg\":{\"ls\":1}}"));
  noteAlert(nearCut, REPORT - 60, &read);
  CHECK(!tells(nearCut, REPORT - 60, NOW, &read));
  // After one that found it near too.
  Record agreed = newRecord();
  CHECK(dayOf(&agreed, REPORT, "{\"chg\":{\"ls\":2,\"cut\":1}}"));
  noteAlert(nearCut, REPORT - 60, &agreed);
  CHECK(tells(nearCut, REPORT - 60, NOW, &agreed));
  CHECK_TEXT(pageOf(agreed), "{\"chg\":{\"at\":1798086400,\"ls\":2,\"cut\":1}}");
  // After the all-clear and then a report that could not read LOAD: the all-clear still stands. So
  // does an older report that found LOAD on, also where it came after the other one.
  Record cleared = newRecord();
  noteAlert(clear, REPORT - 30, &cleared);
  CHECK(dayOf(&cleared, REPORT, "{\"chg\":{\"flt\":[0,0,0]}}"));
  noteAlert(nearCut, REPORT - 60, &cleared);
  CHECK(!tells(nearCut, REPORT - 60, NOW, &cleared));
  Record older = newRecord();
  CHECK(dayOf(&older, REPORT, "{\"chg\":{\"flt\":[0,0,0]}}"));
  CHECK(!dayOf(&older, REPORT - 30, "{\"chg\":{\"ls\":1,\"lvd\":11.6,\"flt\":[0,2,0],\"th\":9}}"));
  CHECK_TEXT(pageOf(older), "{\"chg\":{\"at\":1798086400,\"flt\":\"\"}}");
  noteAlert(nearCut, REPORT - 60, &older);
  CHECK(!tells(nearCut, REPORT - 60, NOW, &older));
  // An alarm of after the report that could not read it: known again.
  noteAlert(nearCut, REPORT + 30, &older);
  CHECK(tells(nearCut, REPORT + 30, NOW, &older));
  CHECK_TEXT(pageOf(older), "{\"chg\":{\"at\":1798086430,\"ls\":1,\"cut\":1,\"lvd\":11.5,\"flt\":\"\"}}");

  // The cut-off is the newest note's, whether that is an alarm of LOAD's or a report, and none where
  // that has none. An alarm of the faults says nothing of it.
  Record cutoff = newRecord();
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.8f), T0 + 100, &cutoff);
  CHECK(dayOf(&cutoff, T0, "{\"chg\":{\"ls\":1,\"lvd\":11.5}}"));
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798000100,\"ls\":1,\"cut\":1,\"lvd\":11.8}}");
  noteAlert(alertOf(EVENT_FAULT, 11.6f, 0.0f), T0 + 150, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798000100,\"ls\":1,\"cut\":1,\"lvd\":11.8}}");
  CHECK(dayOf(&cutoff, REPORT, "{\"chg\":{\"ls\":1}}"));
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798086400,\"ls\":1}}");
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.9f), T0 + 200, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798086400,\"ls\":1}}");
  CHECK(dayOf(&cutoff, REPORT + DAY, "{\"chg\":{\"ls\":1,\"lvd\":11.4}}"));
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.9f), REPORT + 10, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798172800,\"ls\":1,\"lvd\":11.4}}");
  // Of two notes of one time, the one that came last, as for LOAD's state.
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.9f), REPORT + DAY, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798172800,\"ls\":1,\"cut\":1,\"lvd\":11.9}}");
  // But one of that time that has none takes none away, whether it is an alarm or a report: which of the
  // two the client made first is not known, and what it knew in that second is the cut-off.
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 0.0f), REPORT + DAY, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798172800,\"ls\":1,\"cut\":1,\"lvd\":11.9}}");
  CHECK(!dayOf(&cutoff, REPORT + DAY, "{\"chg\":{\"ls\":1,\"cut\":1}}"));
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798172800,\"ls\":1,\"cut\":1,\"lvd\":11.9}}");
  // A newer one that has none does, by a second; and then an older one's is of before that.
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 0.0f), REPORT + DAY + 1, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798172801,\"ls\":1,\"cut\":1}}");
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.9f), REPORT + DAY, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798172801,\"ls\":1,\"cut\":1}}");
  // One of its own second that has one: that one, in whichever order the two come.
  noteAlert(alertOf(EVENT_NEAR, 11.6f, 11.7f), REPORT + DAY + 1, &cutoff);
  CHECK_TEXT(pageOf(cutoff), "{\"chg\":{\"at\":1798172801,\"ls\":1,\"cut\":1,\"lvd\":11.7}}");

  // noteCutoff() by itself, step by step: the cut-off that is given (0: none) and its note's time, and
  // what the record has after it.
  struct Step {
    float volts;
    uint32_t at;
    float kept;
    uint32_t keptAt;
  };
  static const Step STEPS[] = {
      {0.0f, 0, 0.0f, 0},            {11.5f, 0, 11.5f, 0},          {0.0f, 0, 11.5f, 0},           {0.0f, T0, 0.0f, T0},
      {11.4f, T0, 11.4f, T0},        {0.0f, T0, 11.4f, T0},         {11.6f, T0, 11.6f, T0},        {11.2f, T0 - 1, 11.6f, T0},
      {0.0f, T0 - 1, 11.6f, T0},     {0.0f, T0 + 1, 0.0f, T0 + 1},  {11.6f, T0, 0.0f, T0 + 1},     {0.0f, T0 + 1, 0.0f, T0 + 1},
      {11.7f, T0 + 1, 11.7f, T0 + 1}, {0.0f, T0 + 1, 11.7f, T0 + 1}, {11.8f, T0 + 2, 11.8f, T0 + 2}, {11.3f, T0 + 2, 11.3f, T0 + 2},
      {0.0f, T0 + 3, 0.0f, T0 + 3},
  };
  Record stepped = newRecord();
  for (const Step &s : STEPS) {
    noteCutoff(s.volts, s.at, &stepped);
    CHECK(stepped.cutoffVolts == s.kept && stepped.cutoffAt == s.keptAt);
    if (stepped.cutoffVolts != s.kept || stepped.cutoffAt != s.keptAt) {
      printf("step %d: %.1f V at %lu\n", (int)(&s - STEPS), (double)stepped.cutoffVolts, (unsigned long)stepped.cutoffAt);
    }
  }

  // A fault's alarm after a daily report: told, unless that report read the faults and has none of its.
  const Alert fault = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(SS_ARRAY_FAULT_ARRAY_HVD, SS_LOAD_FAULT_OVERCURRENT, SS_ALARM_HOT));
  struct Case {
    const char *day;
    bool told, again;  // the alarm, and the same of after the report
    const char *flt;   // on the page
  };
  static const Case CASES[] = {
      {"{\"chg\":{\"ls\":1,\"flt\":[0,0,0]}}", false, true, ",\"flt\":\"\""},
      {"{\"chg\":{\"ls\":1,\"flt\":[0,2,0]}}", true, true, ",\"flt\":\"overload on LOAD\",\"al\":1"},  // the panel's voltage was over
      {"{\"chg\":{\"ls\":1,\"flt\":[16,2,0]}}", true, false, ",\"flt\":\"overload on LOAD, panel voltage too high\",\"al\":1"},
      {"{\"chg\":{\"ls\":1,\"flt\":[4,0,0]}}", false, true, ",\"flt\":\"charger software fault\",\"al\":1"},
      {"{\"chg\":{\"ls\":1,\"flt\":[0,0,32]}}", false, true, ",\"flt\":\"charger hot\""},  // which raises no alarm by itself
      {"{\"chg\":{\"ls\":1}}", true, false, ""},
      {"{\"chg\":{\"ls\":1,\"flt\":[0,0]}}", true, false, ""},
      // It read only some of them, or not all of its words are understood.
      {"{\"chg\":{\"ls\":1,\"flt\":[0,0,1],\"fltp\":1}}", true, false, ""},
      {"{\"chg\":{\"ls\":1,\"flt\":[4,0,0],\"fltp\":1}}", true, false, ",\"flt\":\"charger software fault\",\"al\":1,\"fltp\":1"},
      {"{\"chg\":{\"ls\":1,\"flt\":[4,0,256]}}", true, false, ",\"flt\":\"charger software fault\",\"al\":1,\"fltp\":1"},
  };
  for (const Case &c : CASES) {
    Record r = newRecord();
    CHECK(dayOf(&r, REPORT, c.day));
    noteAlert(fault, REPORT - 60, &r);
    CHECK(tells(fault, REPORT - 60, NOW, &r) == c.told);
    CHECK_TEXT(pageOf(r), std::string("{\"chg\":{\"at\":1798086400,\"ls\":1") + c.flt + "}}");
    // Held back, it does not count as told: the same fault gets its text when it comes again. Nor does
    // the one that was over by the report.
    noteAlert(fault, REPORT + 30, &r);
    CHECK(tells(fault, REPORT + 30, NOW, &r) == c.again);
    CHECK(pageOf(r).find("overload on LOAD, panel voltage too high") != std::string::npos);
    CHECK(pageOf(r).find("charger hot") != std::string::npos);  // which came with it
  }
  // A report that read them stands against one of before it also after a later report that did not.
  Record twoDays = newRecord();
  CHECK(dayOf(&twoDays, REPORT, "{\"chg\":{\"flt\":[0,0,0]}}"));
  CHECK(dayOf(&twoDays, REPORT + DAY, "{\"chg\":{\"th\":9}}"));
  noteAlert(fault, REPORT - 60, &twoDays);
  CHECK(!tells(fault, REPORT - 60, REPORT + DAY + 60, &twoDays));
  noteAlert(fault, REPORT + 60, &twoDays);
  CHECK(tells(fault, REPORT + 60, REPORT + DAY + 60, &twoDays));  // of the time between the two
  CHECK_TEXT(pageOf(twoDays), "{\"chg\":{\"at\":1798172800,\"th\":9}}");
  // The same where the two reports came the other way round, and the older one does not take the
  // place of a newer one that read them.
  Record turned = newRecord();
  CHECK(dayOf(&turned, REPORT + DAY, "{\"chg\":{\"th\":9}}"));
  CHECK(!dayOf(&turned, REPORT, "{\"chg\":{\"flt\":[0,0,0]}}"));
  noteAlert(fault, REPORT - 60, &turned);
  CHECK(!tells(fault, REPORT - 60, REPORT + DAY + 60, &turned));
  Record newest = newRecord();
  CHECK(dayOf(&newest, REPORT, "{\"chg\":{\"flt\":[0,0,0]}}"));
  CHECK(!dayOf(&newest, REPORT - DAY, "{\"chg\":{\"flt\":[0,2,0]}}"));
  noteAlert(fault, REPORT - 60, &newest);
  CHECK(!tells(fault, REPORT - 60, NOW, &newest));

  // One of the report's own time is no late one.
  Record same = newRecord();
  CHECK(dayOf(&same, REPORT, CASES[0].day));
  noteAlert(fault, REPORT, &same);
  CHECK(tells(fault, REPORT, NOW, &same));

  // Two alarms, and then the report of the time between them: the first one's fault was over by then.
  Record between = newRecord();
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0)), REPORT - 60, &between);
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0)), REPORT + 60, &between);
  CHECK(dayOf(&between, REPORT, "{\"chg\":{\"flt\":[0,0,0]}}"));
  CHECK_TEXT(pageOf(between), "{\"chg\":{\"at\":1798086460,\"flt\":\"overload on LOAD\",\"al\":1}}");

  // "On again", after a report that found LOAD off for another reason than the battery, or on.
  const Alert onAgain = alertOf(EVENT_ON, 12.7f, 11.5f);
  for (uint8_t state = LOAD_STATE_START; state <= LOAD_STATE_DISCONNECT; ++state) {
    const bool off = state == LOAD_STATE_LVD || state == LOAD_STATE_FAULT || state == LOAD_STATE_DISCONNECT;
    Record r = newRecord();
    CHECK(dayOf(&r, REPORT, ("{\"chg\":{\"ls\":" + std::to_string(state) + "}}").c_str()));
    noteAlert(onAgain, REPORT - 60, &r);
    CHECK(tells(onAgain, REPORT - 60, NOW, &r) == !off);
    // "Clear of the cut-off again" is not about whether LOAD is on.
    Record c = newRecord();
    CHECK(dayOf(&c, REPORT, ("{\"chg\":{\"ls\":" + std::to_string(state) + "}}").c_str()));
    noteAlert(clear, REPORT - 60, &c);
    CHECK(tells(clear, REPORT - 60, NOW, &c));
    // Not late, it is the news, whatever the report before it said.
    noteAlert(onAgain, REPORT + 30, &r);
    r.cutToldAt = 0;
    CHECK(tells(onAgain, REPORT + 30, NOW, &r));
    CHECK_NUM(r.state, 1 + LOAD_STATE_ON);
    // The same where a newer report has LOAD on by now, in whichever order the two came.
    for (bool turned : {false, true}) {
      Record n = newRecord();
      for (bool newer : {turned, !turned}) {
        dayOf(&n, newer ? REPORT + DAY : REPORT, ("{\"chg\":{\"ls\":" + std::to_string(newer ? (int)LOAD_STATE_ON : (int)state) + "}}").c_str());
      }
      CHECK_NUM(n.state, 1 + LOAD_STATE_ON);
      noteAlert(onAgain, REPORT - 60, &n);
      CHECK(tells(onAgain, REPORT - 60, REPORT + DAY + 60, &n) == !off);
      noteAlert(onAgain, REPORT + 60, &n);
      CHECK(tells(onAgain, REPORT + 60, REPORT + DAY + 60, &n) == off);  // news, unless it was told a moment ago
      CHECK_TEXT(tellsLate(REPORT + DAY + 60, &n), "");
    }
  }

  // A report from before an alarm that came first: its faults, and the alarm's beside them. The next
  // report has them all.
  Record both = newRecord();
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0)), T0 + 100, &both);
  CHECK_TEXT(pageOf(both), "{\"chg\":{\"at\":1798000100,\"flt\":\"short circuit on LOAD\",\"al\":1,\"fltp\":1}}");
  CHECK(dayOf(&both, T0, "{\"chg\":{\"flt\":[16,0,0]}}"));
  CHECK_TEXT(pageOf(both), "{\"chg\":{\"at\":1798000100,\"flt\":\"short circuit on LOAD, panel voltage too high\",\"al\":1}}");
  CHECK(dayOf(&both, REPORT, "{\"chg\":{\"flt\":[0,1,0]}}"));
  CHECK_TEXT(pageOf(both), "{\"chg\":{\"at\":1798086400,\"flt\":\"short circuit on LOAD\",\"al\":1}}");
  // A report that could not read the faults: those of the one before it are over, and nothing is
  // known of others until an alarm tells of one.
  Record dayUnread = newRecord();
  CHECK(dayOf(&dayUnread, T0, "{\"chg\":{\"flt\":[1,1,0]}}"));
  CHECK(dayOf(&dayUnread, REPORT, "{\"chg\":{\"th\":9}}"));
  CHECK_TEXT(pageOf(dayUnread), "{\"chg\":{\"at\":1798086400,\"th\":9}}");
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0)), REPORT + 30, &dayUnread);
  CHECK_TEXT(pageOf(dayUnread), "{\"chg\":{\"at\":1798086430,\"flt\":\"overload on LOAD\",\"al\":1,\"fltp\":1,\"th\":9}}");
  // An alarm whose words of faults cannot be read names none, and says of none that it is over.
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f), REPORT + 60, &dayUnread);
  CHECK_TEXT(pageOf(dayUnread), "{\"chg\":{\"at\":1798086430,\"flt\":\"overload on LOAD\",\"al\":1,\"fltp\":1,\"th\":9}}");
  Record unread = newRecord();
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f), T0, &unread);
  CHECK_TEXT(pageOf(unread), "{}");
}

// The alarms that went by their notes' times: a note with the body of one of them is that one again
// while the two reached Notehub less than twelve hours apart, whichever came first.
static void testNotesTwice() {
  const uint32_t HALF_DAY = 12UL * 3600UL;
  CHECK_NUM(REPEAT_SEC, HALF_DAY);
  Undated notes;
  memset(&notes, 0, sizeof(notes));
  // None is kept: nothing came before, at any time or at none. Asking keeps nothing.
  CHECK(!notes.has(0x1234, T0) && !notes.has(0, 0) && !notes.has(0, T0));
  CHECK_NUM(notes.count, 0);
  notes.keep(0x1234, T0);
  CHECK_NUM(notes.count, 1);
  CHECK(notes.has(0x1234, T0) && notes.has(0x1234, T0 + 1) && notes.has(0x1234, T0 + HALF_DAY - 1));
  CHECK(!notes.has(0x1234, T0 + HALF_DAY) && !notes.has(0x1234, T0 + 3 * HALF_DAY));
  CHECK(notes.has(0x1234, T0 - 1) && notes.has(0x1234, T0 - HALF_DAY + 1) && !notes.has(0x1234, T0 - HALF_DAY));
  CHECK(!notes.has(0x1235, T0) && !notes.has(0, T0) && !notes.has(0, 0));
  // A note that reached Notehub at no time the server knows is far from one that has a time, ...
  CHECK(!notes.has(0x1234, 0));
  // ... and is the same as another such note with its body.
  notes.keep(0x77, 0);
  CHECK(notes.has(0x77, 0) && !notes.has(0x77, T0));
  CHECK_NUM(notes.count, 2);
  // A hash of 0 is a hash like any other.
  CHECK(!notes.has(0, T0));
  notes.keep(0, T0);
  CHECK(notes.has(0, T0 + 5) && !notes.has(0, 0));
  CHECK_NUM(notes.count, 3);

  // What the client says again, half a day later or more, is kept with its own time in a place of its
  // own, beside the first: the note of either can still come a second time, after the other.
  notes.keep(0x1234, T0 + HALF_DAY);
  CHECK_NUM(notes.count, 4);
  CHECK(notes.has(0x1234, T0) && notes.has(0x1234, T0 - HALF_DAY + 1) && !notes.has(0x1234, T0 - HALF_DAY));
  CHECK(notes.has(0x1234, T0 + HALF_DAY) && notes.has(0x1234, T0 + 2 * HALF_DAY - 1) && !notes.has(0x1234, T0 + 2 * HALF_DAY));
  CHECK(notes.has(0x77, 0) && notes.has(0, T0));
  // So for the same on three days running: each is known by its own time, the first as well as the
  // last, and a note from half a day between two of them is none of them.
  Undated daily;
  memset(&daily, 0, sizeof(daily));
  for (uint32_t day = 0; day < 3; ++day) {
    CHECK(!daily.has(0x1234, T0 + day * 2 * HALF_DAY));
    daily.keep(0x1234, T0 + day * 2 * HALF_DAY);
    CHECK_NUM(daily.count, day + 1);
  }
  for (uint32_t day = 0; day < 3; ++day) {
    CHECK(daily.has(0x1234, T0 + day * 2 * HALF_DAY + 60) && daily.has(0x1234, T0 + day * 2 * HALF_DAY - 60));
    CHECK(!daily.has(0x1234, T0 + (2 * day + 1) * HALF_DAY) && !daily.has(0x1235, T0 + day * 2 * HALF_DAY));
  }

  // MAX are kept. One more takes the place of the one that was put in first, and so on in turn.
  memset(&notes, 0, sizeof(notes));
  for (uint32_t i = 0; i < Undated::MAX; ++i) {
    notes.keep(100 + i, T0 + i);
  }
  CHECK_NUM(notes.count, Undated::MAX);
  CHECK_NUM(Undated::MAX, 16);
  for (uint32_t i = 0; i < Undated::MAX; ++i) {
    CHECK(notes.has(100 + i, T0 + 60));
  }
  notes.keep(900, T0 + 60);
  CHECK_NUM(notes.count, Undated::MAX);
  CHECK(!notes.has(100, T0 + 60) && notes.has(900, T0 + 60));
  for (uint32_t i = 1; i < Undated::MAX; ++i) {
    CHECK(notes.has(100 + i, T0 + 60));
  }
  // One with the hash of a note that is kept takes a place like any other, and that note loses its own
  // when its turn comes: a place goes by when it was filled.
  notes.keep(102, T0 + 3 * HALF_DAY);
  CHECK_NUM(notes.count, Undated::MAX);
  CHECK(!notes.has(101, T0 + 60) && notes.has(102, T0 + 60) && notes.has(102, T0 + 3 * HALF_DAY) && notes.has(900, T0 + 60));
  notes.keep(901, T0 + 61);
  CHECK(!notes.has(102, T0 + 60) && notes.has(102, T0 + 3 * HALF_DAY) && notes.has(103, T0 + 60) && notes.has(901, T0 + 60));
  // Twice round, and the last MAX are the ones kept.
  for (uint32_t i = 0; i < 2U * Undated::MAX + 3U; ++i) {
    notes.keep(2000 + i, T0 + 100 + i);
    CHECK_NUM(notes.count, Undated::MAX);
  }
  for (uint32_t i = 0; i < 2U * Undated::MAX + 3U; ++i) {
    CHECK(notes.has(2000 + i, T0 + 100) == (i >= Undated::MAX + 3U));
  }
  CHECK(!notes.has(900, T0 + 60) && !notes.has(901, T0 + 60) && !notes.has(102, T0 + 3 * HALF_DAY));
}

// Clients' notes over a few days, by a watch on a battery that sinks and rises, with faults that come
// and go, polls that miss and faults that are read in part; brought to the server in their order, and
// in a random one. In the end its page is the same.
static void testAnyOrder() {
  struct Sent {
    uint32_t at;
    Alert alert;      // EVENT_NONE: a report
    std::string day;
  };
  const auto take = [](const Sent &note, Record *r) {
    if (note.alert.event != EVENT_NONE) {
      noteAlert(note.alert, note.at, r);
      return;
    }
    JsonDocument doc;
    deserializeJson(doc, note.day);
    noteDay(doc["chg"], note.at, r);
  };
  unsigned long alarms = 0, reports = 0, unknown = 0, inPart = 0;
  for (int run = 0; run < 3000; ++run) {
    std::vector<Sent> notes;
    Bench b;
    b.sends = false;  // told of below, with the time
    b.stepMs = 30ul * 60000ul;
    const float cutoff = 11.5f;
    float battery = 11.4f + 0.01f * (float)randomBelow(100);
    uint32_t minute = randomBelow(1440);
    int away = 0;
    Words day = words(0, 0, 0);
    for (int poll = 0; poll < 48 * 4; ++poll, minute += 30) {
      battery += ((float)randomBelow(41) - 20.0f) * 0.01f;
      battery = battery < 11.2f ? 11.2f : battery > 13.0f ? 13.0f : battery;
      if (poll % 48 == 0) {
        day = words(0, 0, 0);
      }
      const uint32_t at = T0 - T0 % 60 + minute * 60;
      away = away > 0 ? away - 1 : randomBelow(60) == 0 ? (int)randomBelow(40) : 0;
      if (away > 0) {
        b.miss();
      } else {
        const Words live = randomBelow(12) == 0 ? words((uint16_t)(1u << randomBelow(9)), (uint16_t)(1u << randomBelow(7)), 0) : words(0, 0, 0);
        day = joined(day, live);
        Reads r = nothingRead();
        r.hasState = randomBelow(10) != 0;
        r.state = battery < cutoff - 0.05f ? OFF : battery < cutoff + 0.05f ? WARNING : ON;
        r.hasCutoff = randomBelow(10) != 0;
        r.cutoff = rawVolts(cutoff + 0.1f * (float)(poll / 48));
        // Of the words of faults now and then only some.
        r.liveRead = (uint8_t)(poll % 3 != 0 || run % 7 == 5 ? 0u : randomBelow(8) == 0 ? randomBelow(8) : (uint32_t)ALL_WORDS);
        r.live = only(live, r.liveRead);
        r.dayRead = (uint8_t)(poll % 3 != 1 || run % 7 == 6 ? 0u : randomBelow(8) == 0 ? randomBelow(8) : (uint32_t)ALL_WORDS);
        r.day = only(day, r.dayRead);
        r.hasHeatsink = r.hasAmbient = r.hasRemote = true;
        r.heatsink = r.ambient = (uint8_t)randomBelow(40);
        r.remote = SS_REMOTE_TEMP_NONE;
        b.add(battery, r);
        for (Event event = b.watch.owed(); event != EVENT_NONE; event = b.watch.owed()) {
          notes.push_back({at + 13 + randomBelow(40), sentAlert(event, b.watch), ""});
          b.watch.told(event);
          ++alarms;
        }
      }
      if (poll % 48 == 47) {
        // In the minute of the poll, after it, and by the minute.
        notes.push_back({at, alertOf(EVENT_NONE, 0.0f, 0.0f), report(&b, away == 0)});
        ++reports;
      }
    }
    Record inOrder = newRecord(), mixed = newRecord();
    for (const Sent &note : notes) {
      take(note, &inOrder);
    }
    for (size_t i = notes.size(); i > 1; --i) {
      std::swap(notes[i - 1], notes[randomBelow((uint32_t)i)]);
    }
    for (const Sent &note : notes) {
      take(note, &mixed);
    }
    CHECK_TEXT(pageOf(mixed), pageOf(inOrder));
    unknown += pageOf(mixed).find("\"ls\"") == std::string::npos ? 1 : 0;
    inPart += pageOf(mixed).find("\"fltp\"") != std::string::npos ? 1 : 0;
    if (gFailures > 20) {
      return;
    }
  }
  CHECK(alarms > 10000 && reports == 4 * 3000 && unknown > 100 && inPart > 100);
}

// A client's runs as the server keeps them (RunClocks), the run heard of last first, with the times
// in seconds from T0: "7 began -4000: 100 at -3900, 4000 at +0; 9 began +7150: 50 at +7200". "" where
// none is kept. A run that has a number says it after its mark, the counting's tag and the count:
// "7 #2B5C.40 began -4000: ...".
static std::string runsText(const RunClocks &clocks) {
  const auto from = [](uint32_t at) {
    char text[24];
    snprintf(text, sizeof(text), "%+ld", (long)((int64_t)at - (int64_t)T0));
    return std::string(text);
  };
  std::string out;
  for (const RunClock &clock : clocks.runs) {
    if (clock.run == 0) {
      CHECK(clock.began == 0 && clock.count == 0);
      continue;
    }
    char number[24] = "";
    if (clock.number != 0) {
      snprintf(number, sizeof(number), " #%04X.%u", (unsigned)(clock.number >> 16), (unsigned)(clock.number & 0xFFFF));
    }
    out += (out.empty() ? "" : "; ") + std::to_string(clock.run) + number + " began " + from(clock.began) + ":";
    for (uint8_t i = 0; i < clock.count; ++i) {
      out += (i == 0 ? " " : ", ") + std::to_string(clock.ups[i]) + " at " + from(clock.ats[i]);
    }
  }
  return out;
}

// The alarms of one run of a client go by the order in which the client found them (runTime()): each
// says of which run it is and how long that had gone, and that is their order whatever times they come
// with. (The review's twenty-first round: a warning without a time that waited in the client's flash
// went out after the all-clear that the Notecard took at once, and was the newer word of the two. Its
// twenty-second: so it was after an all-clear with a time of its own, and after an alarm of another
// run in between.)
static void testRunsInOrder() {
  // Of no run, at no time that the server knows, or with a running time that is no shorter than all
  // time: as it is, and nothing is kept of it.
  RunClocks clocks = RunClocks();
  CHECK(runTime(0, 500, T0, false, &clocks) == T0 && runTime(0, 500, T0, true, &clocks) == T0);
  CHECK(runTime(7, 500, 0, false, &clocks) == 0 && runTime(7, 0, 0, true, &clocks) == 0);
  CHECK(runTime(7, T0, T0, true, &clocks) == T0 && runTime(7, T0 + 9, T0, false, &clocks) == T0);
  CHECK_TEXT(runsText(clocks), "");
  CHECK_NUM(RUN_CLOCKS, 3);
  CHECK_NUM(RUN_MARKS, 4);

  // A run's first alarm goes by its note's time, and the run began `up` before that at the latest.
  CHECK(runTime(7, 4000, T0, false, &clocks) == T0);
  CHECK_TEXT(runsText(clocks), "7 began -4000: 4000 at +0");
  // One that the client found 3900 seconds before it, whose note comes after: 3900 seconds earlier.
  CHECK(runTime(7, 100, T0 + 5, false, &clocks) == T0 - 3900);
  // One between the two, whose note is an hour late: a second before the newer one, as its poll was.
  CHECK(runTime(7, 3999, T0 + 3600, false, &clocks) == T0 - 1);
  CHECK_TEXT(runsText(clocks), "7 began -4000: 100 at -3900, 3999 at -1, 4000 at +0");
  // A note that came before its poll can have been, by the others, says that the run began earlier,
  CHECK(runTime(7, 50, T0 - 3960, false, &clocks) == T0 - 3960);
  CHECK_TEXT(runsText(clocks), "7 began -4010: 50 at -3960, 100 at -3900, 3999 at -1, 4000 at +0");
  // ... and the next one goes by that beginning. Four are kept: the oldest gives way.
  CHECK(runTime(7, 200, T0 + 100, false, &clocks) == T0 - 3810);
  CHECK_TEXT(runsText(clocks), "7 began -4010: 100 at -3900, 200 at -3810, 3999 at -1, 4000 at +0");
  // One that is older than all that are kept goes by an earlier time than the oldest of them, and
  // is not kept.
  CHECK(runTime(7, 60, T0 + 100, false, &clocks) == T0 - 3950 && runTime(7, 99, T0 - 3000, false, &clocks) == T0 - 3911);
  CHECK_TEXT(runsText(clocks), "7 began -4010: 100 at -3900, 200 at -3810, 3999 at -1, 4000 at +0");
  // Another of the newest one's poll goes by the same time, whenever its note came,
  CHECK(runTime(7, 4000, T0 - 30, false, &clocks) == T0 && runTime(7, 4000, T0 + 30, false, &clocks) == T0);
  CHECK_TEXT(runsText(clocks), "7 began -4030: 100 at -3900, 200 at -3810, 3999 at -1, 4000 at +0");
  // ... and one of a later poll is the newer by a second at least, whichever note came first.
  CHECK(runTime(7, 4001, T0 + 30, false, &clocks) == T0 + 1);
  CHECK(runTime(7, 4060, T0 - 500, false, &clocks) == T0 + 2);
  CHECK_TEXT(runsText(clocks), "7 began -4560: 3999 at -1, 4000 at +0, 4001 at +1, 4060 at +2");
  // One whose note comes when its poll was, by the run's beginning, goes by its note's time, and one
  // whose note comes later than that by its poll's: a minute after the last one's.
  CHECK(runTime(7, 9000, T0 + 4440, false, &clocks) == T0 + 4440);
  CHECK(runTime(7, 9060, T0 + 9999, false, &clocks) == T0 + 4500);
  CHECK_TEXT(runsText(clocks), "7 began -4560: 4001 at +1, 4060 at +2, 9000 at +4440, 9060 at +4500");

  // An alarm with a time of its own goes by that, and says when the run began: here an hour after an
  // alarm whose note was ten minutes late.
  clocks = RunClocks();
  CHECK(runTime(7, 4000, T0 + 600, false, &clocks) == T0 + 600);
  CHECK(runTime(7, 7600, T0 + 3600, true, &clocks) == T0 + 3600);
  CHECK_TEXT(runsText(clocks), "7 began -4000: 4000 at +600, 7600 at +3600");
  // Those without one that come after it go by the times of their polls, whenever their notes come,
  CHECK(runTime(7, 100, T0 + 3700, false, &clocks) == T0 - 3900 && runTime(7, 9000, T0 + 9000, false, &clocks) == T0 + 5000);
  // ... but for the order: after the one that went by its late note, by a second. (Its poll was at
  // T0 + 100.)
  CHECK(runTime(7, 4100, T0 + 3800, false, &clocks) == T0 + 601);
  CHECK_TEXT(runsText(clocks), "7 began -4000: 4000 at +600, 4100 at +601, 7600 at +3600, 9000 at +5000");

  // The warning that waited in the client's flash, from before its clock was set, comes after the
  // all-clear, which has a time of its own: it goes by the time of its poll, an hour before.
  clocks = RunClocks();
  CHECK(runTime(7, 3700, T0 + 3600, true, &clocks) == T0 + 3600);
  CHECK(runTime(7, 100, T0 + 5000, false, &clocks) == T0);
  CHECK_TEXT(runsText(clocks), "7 began -100: 100 at +0, 3700 at +3600");
  // The other way about, the warning's note came so late that its time is after the all-clear's own:
  // an alarm with a time gives way to the order as well, and is the newer by a second.
  clocks = RunClocks();
  CHECK(runTime(7, 100, T0 + 5000, false, &clocks) == T0 + 5000);
  CHECK(runTime(7, 3700, T0 + 3600, true, &clocks) == T0 + 5001);
  CHECK_TEXT(runsText(clocks), "7 began -100: 100 at +5000, 3700 at +5001");
  // And it is the older of two where the client found it first, also with a time that is the later
  // one (the client's clock and Notehub's need not agree to the second).
  clocks = RunClocks();
  CHECK(runTime(7, 3700, T0, false, &clocks) == T0);
  CHECK(runTime(7, 3690, T0 + 5, true, &clocks) == T0 - 1);
  // Two of one poll, the second with a time (its note was made again once the clock was set): no
  // earlier than the first.
  CHECK(runTime(7, 3700, T0 - 20, true, &clocks) == T0 && runTime(7, 3700, T0 + 20, true, &clocks) == T0 + 20);
  CHECK_TEXT(runsText(clocks), "7 began -3720: 3690 at -1, 3700 at +20");
  // Another of the poll of the only one that is kept: one of them is kept, not two.
  clocks = RunClocks();
  CHECK(runTime(7, 500, T0, false, &clocks) == T0 && runTime(7, 500, T0 + 9, false, &clocks) == T0);
  CHECK_TEXT(runsText(clocks), "7 began -500: 500 at +0");
  // One between two that are kept, with a time of its own that is later than the newer one's: a
  // second before that one, and not at the older one's time.
  clocks = RunClocks();
  CHECK(runTime(7, 100, T0, false, &clocks) == T0 && runTime(7, 3700, T0 + 3600, false, &clocks) == T0 + 3600);
  CHECK(runTime(7, 7300, T0 + 7200, false, &clocks) == T0 + 7200);
  CHECK(runTime(7, 2000, T0 + 3700, true, &clocks) == T0 + 3599);
  CHECK_TEXT(runsText(clocks), "7 began -100: 100 at +0, 2000 at +3599, 3700 at +3600, 7300 at +7200");

  // No second between its neighbours' times, as after two notes that came together: by the older
  // one's, and the newer of those two because it comes later. Where the two have one time, by that.
  clocks = RunClocks();
  CHECK(runTime(7, 100, T0, false, &clocks) == T0 && runTime(7, 3700, T0, false, &clocks) == T0 + 1);
  CHECK(runTime(7, 200, T0 + 9, false, &clocks) == T0 && runTime(7, 300, T0 + 9, false, &clocks) == T0);
  CHECK_TEXT(runsText(clocks), "7 began -3700: 100 at +0, 200 at +0, 300 at +0, 3700 at +1");
  CHECK(runTime(7, 150, T0 + 9, false, &clocks) == T0);
  CHECK_TEXT(runsText(clocks), "7 began -3700: 150 at +0, 200 at +0, 300 at +0, 3700 at +1");

  // No further than a week from its time. Beyond that the alarm goes by its time, and the run's
  // order starts anew with it.
  CHECK_NUM(RUN_BACK_SEC, 604800);
  for (const uint32_t late : {(uint32_t)86400, (uint32_t)86401}) {
    clocks = RunClocks();
    CHECK(runTime(7, 10 * 86400, T0, false, &clocks) == T0);
    CHECK(runTime(7, 4 * 86400, T0 + late, false, &clocks) == (late == 86400 ? T0 - 6 * 86400 : T0 + 86401));
    CHECK_TEXT(runsText(clocks), late == 86400 ? "7 began -864000: 345600 at -518400, 864000 at +0" : "7 began -259199: 345600 at +86401");
  }
  // So it is for a second run that came to the same mark, 49.7 days after the first: its alarm with
  // the small running time is the newer one.
  clocks = RunClocks();
  CHECK(runTime(7, 4294900, T0, false, &clocks) == T0);
  CHECK(runTime(7, 33, T0 + 100, false, &clocks) == T0 + 100);
  CHECK_TEXT(runsText(clocks), "7 began +67: 33 at +100");
  CHECK(runTime(7, 93, T0 + 150, false, &clocks) == T0 + 150);
  CHECK_TEXT(runsText(clocks), "7 began +57: 33 at +100, 93 at +150");
  // One run that goes on for longer than 49.7 days, after which the client's millis() starts over: how
  // long it had run counts on (upSeconds()), and the alarm from after that is the newer one, with a time
  // of its own or without, whichever of the two notes comes first. (A figure that started over had the
  // one with a time at the second before the other's: the week is not passed by a time of its own.)
  for (const bool own : {false, true}) {
    clocks = RunClocks();
    CHECK(runTime(7, 4294900, T0, own, &clocks) == T0);
    CHECK(runTime(7, 4295000, T0 + 100, own, &clocks) == T0 + 100);
    CHECK_TEXT(runsText(clocks), "7 began -4294900: 4294900 at +0, 4295000 at +100");
    clocks = RunClocks();
    CHECK(runTime(7, 4295000, T0 + 100, own, &clocks) == T0 + 100);
    CHECK(runTime(7, 4294900, T0 + (own ? 0 : 105), own, &clocks) == T0);
    CHECK_TEXT(runsText(clocks), "7 began -4294900: 4294900 at +0, 4295000 at +100");
  }
  clocks = RunClocks();
  CHECK(runTime(7, 4294900, T0, true, &clocks) == T0);
  CHECK(runTime(7, 33, T0 + 100, true, &clocks) == T0 - 1);
  // What the client makes of its millis() and of how long it has run by now, for that figure.
  static const uint64_t WRAP_MS = 4294967296ull;
  CHECK_NUM(upSeconds(5000, 5000), 5);
  CHECK_NUM(upSeconds(5999, 0), 0);
  CHECK_NUM(upSeconds(65000, 5999), 5);
  CHECK_NUM(upSeconds(65000, 6000), 6);
  CHECK_NUM(upSeconds(WRAP_MS - 1, 0xFFFFFFFFul), 4294967);
  CHECK_NUM(upSeconds(WRAP_MS, 0), 4294967);            // at the wrap itself, where millis() says 0
  CHECK_NUM(upSeconds(WRAP_MS, 0xFFFFFFFFul), 4294967);  // the millisecond before it
  CHECK_NUM(upSeconds(WRAP_MS + 32704, 32704), 4295000);
  CHECK_NUM(upSeconds(WRAP_MS + 32704, 0xFFFFFFFFul - 999), 4294966);  // a poll from before the wrap, told after it
  CHECK_NUM(upSeconds(3 * WRAP_MS + 1000, 500), 12884902);            // 149 days into the run
  CHECK_NUM(upSeconds(3 * WRAP_MS + 1000, 1500), 8589936);            // 49.7 days back at the most
  CHECK_NUM(upSeconds(1000, 1500), 0);                                // from before the run began
  CHECK_NUM(upSeconds(0, 0), 0);
  static const uint64_t END_MS = 0xFFFFFFFFull * 1000ull + 999;  // 136 years: the figure's end
  CHECK_NUM(upSeconds(END_MS, (uint32_t)END_MS), 0xFFFFFFFFul);
  CHECK_NUM(upSeconds(END_MS + 1, (uint32_t)(END_MS + 1)), 0);
  // And for an alarm with a time of its own that the order would put a week later, after one whose
  // note came eight days late.
  for (const uint32_t late : {(uint32_t)(7 * 86400 + 99), (uint32_t)(7 * 86400 + 100)}) {
    clocks = RunClocks();
    CHECK(runTime(7, 100, T0 + late, false, &clocks) == T0 + late);
    CHECK(runTime(7, 200, T0 + 100, true, &clocks) == (late == 7 * 86400 + 99 ? T0 + late + 1 : T0 + 100));
    CHECK_TEXT(runsText(clocks), late == 7 * 86400 + 99 ? "7 began -100: 100 at +604899, 200 at +604900" : "7 began -100: 200 at +100");
  }

  // Three runs are kept, the one that was heard of last first. An alarm of the run before, whose note
  // comes after one of the next run, goes by its own run's order: a warning before its all-clear,
  clocks = RunClocks();
  CHECK(runTime(7, 3700, T0, false, &clocks) == T0);
  CHECK(runTime(9, 50, T0 + 7200, false, &clocks) == T0 + 7200);
  CHECK(runTime(7, 100, T0 + 7260, false, &clocks) == T0 - 3600);
  CHECK_TEXT(runsText(clocks), "7 began -3700: 100 at -3600, 3700 at +0; 9 began +7150: 50 at +7200");
  // ... and one that it found later by the time of its poll, which is before the next run's alarm.
  CHECK(runTime(7, 4000, T0 + 7300, false, &clocks) == T0 + 300);
  CHECK(runTime(11, 5, T0 + 9000, false, &clocks) == T0 + 9000);
  CHECK_TEXT(runsText(clocks), "11 began +8995: 5 at +9000; 7 began -3700: 100 at -3600, 3700 at +0, 4000 at +300; 9 began +7150: 50 at +7200");
  // A fourth run takes the place of the one that was heard of longest ago,
  CHECK(runTime(13, 5, T0 + 9100, false, &clocks) == T0 + 9100);
  CHECK_TEXT(runsText(clocks), "13 began +9095: 5 at +9100; 11 began +8995: 5 at +9000; 7 began -3700: 100 at -3600, 3700 at +0, 4000 at +300");
  // ... and an alarm of that one starts its order anew: by its note's time, though it is the older.
  CHECK(runTime(9, 10, T0 + 9200, false, &clocks) == T0 + 9200);
  CHECK_TEXT(runsText(clocks), "9 began +9190: 10 at +9200; 13 began +9095: 5 at +9100; 11 began +8995: 5 at +9000");
  // One client's record has no other's runs, and a record of nothing has none.
  const Record none = newRecord();
  CHECK_TEXT(runsText(none.runs), "");
  CHECK_NUM(sizeof(RunClocks), 144);

  // A run's alarms of LOAD in every order of arrival. The client's clock is set from one of them on,
  // from the first, or not at all: those from then on have a time of their own, their poll's. The note
  // of one without reaches Notehub when it was made or up to two hours later, or the older ones in a
  // row after the newest (out of the client's flash), or all of them in one second and the next.
  // Each goes by the time that the rule gives it, made up here again from all of the run's alarms so
  // far. No alarm is put before its poll, or later than a second for each alarm of the run after the
  // last of their times. Of two, the one that the client found later is the newer, by its time, or
  // at one time because it came later; so how LOAD stands at the end is what the client found last,
  // that alarm stands, and what an older one says otherwise is over. (But for an alarm between two
  // that went by one and the same second: there is no time for it.) After an alarm with a time of its
  // own came first, every alarm of the run goes by the time of its poll.
  static const Event kEvents[] = {EVENT_NEAR, EVENT_CUT, EVENT_CLEAR, EVENT_ON};
  struct Sent {
    uint32_t up, made, time;
    bool own;
    Alert alert;
  };
  // (From a seed of its own, so that the runs are the same ones however the compiler rounded in the
  // tests before this one, and the figures below can be told.)
  const uint32_t seedBefore = gSeed;
  gSeed = 22;
  unsigned long orders = 0, wrongByTheTimes = 0, moved = 0, ownMoved = 0, noRoom = 0;
  for (int run = 0; run < 1400; ++run) {
    const size_t count = 2 + randomBelow(RUN_MARKS - 1);
    const uint32_t start = T0 + randomBelow(86400), mark = randomBelow(0x7FFFFFFFul) * 2 + 1;
    const uint32_t clockKind = randomBelow(3);
    const size_t clockFrom = clockKind == 0 ? count : clockKind == 1 ? 0 : randomBelow((uint32_t)count + 1);
    std::vector<Sent> notes;
    uint32_t up = randomBelow(600);
    for (size_t i = 0; i < count; ++i) {
      notes.push_back({up, start + up, 0, i >= clockFrom, alertOf(kEvents[randomBelow(4)], 11.6f, 11.5f)});
      up += randomBelow(4) == 0 ? 1 + randomBelow(3) : 30 + randomBelow(3 * 3600);
    }
    const uint32_t way = randomBelow(3);
    const uint32_t newestReached = notes[count - 1].made + (way == 0 ? randomBelow(3) : randomBelow(7200));
    uint32_t last = 0;
    for (size_t i = 0; i < count; ++i) {
      const uint32_t reached = i + 1 == count ? newestReached
                               : way == 0 ? newestReached + 1 + (uint32_t)i
                               : way == 1 ? notes[i].made + randomBelow(7200) : newestReached + randomBelow(2);
      notes[i].time = notes[i].own ? notes[i].made : reached;
      last = notes[i].time > last ? notes[i].time : last;
    }
    const Sent newest = notes.back();
    const uint8_t state = (uint8_t)(1 + (newest.alert.event == EVENT_CUT ? LOAD_STATE_LVD : LOAD_STATE_ON));
    std::vector<size_t> order(count);
    for (size_t i = 0; i < count; ++i) {
      order[i] = i;
    }
    do {
      Record r = newRecord(), byTheTimes = newRecord();
      std::vector<uint32_t> at(count, 0);
      std::vector<int> turn(count, -1);
      uint32_t began = 0;
      int turns = 0;
      bool room = true;
      for (size_t i : order) {
        const uint32_t sample = notes[i].time - notes[i].up;
        began = turns == 0 || sample < began ? sample : began;
        int lower = -1, upper = -1;  // its neighbours by `up` among those that came
        for (size_t j = 0; j < count; ++j) {
          if (turn[j] >= 0 && j < i) {
            lower = (int)j;
          } else if (turn[j] >= 0 && upper < 0) {
            upper = (int)j;
          }
        }
        uint32_t expected = notes[i].own ? notes[i].time : began + notes[i].up;
        if (lower >= 0 && expected <= at[lower]) {
          expected = at[lower] + 1;
        }
        if (upper >= 0 && expected >= at[upper]) {
          expected = at[upper] - 1;
          if (lower >= 0 && expected < at[lower]) {
            expected = at[lower];
          }
        }
        room = room && !(lower >= 0 && upper >= 0 && at[lower] == at[upper]);
        at[i] = runTime(mark, notes[i].up, notes[i].time, notes[i].own, &r.runs);
        CHECK(at[i] == expected);
        turn[i] = turns++;
        noteAlert(notes[i].alert, at[i], &r);
        noteAlert(notes[i].alert, notes[i].time, &byTheTimes);
        moved += at[i] != notes[i].time ? 1 : 0;
        ownMoved += notes[i].own && at[i] != notes[i].time ? 1 : 0;
      }
      ++orders;
      noRoom += room ? 0 : 1;
      wrongByTheTimes += byTheTimes.state != state || byTheTimes.cut != cutOf(newest.alert.event) ? 1 : 0;
      // All of them are kept, in their order, with the earliest beginning that any of them allows.
      const RunClock &kept = r.runs.runs[0];
      CHECK(kept.run == mark && kept.count == count && kept.began == began && r.runs.runs[1].run == 0);
      for (size_t i = 0; i < count; ++i) {
        CHECK(kept.ups[i] == notes[i].up && kept.ats[i] == at[i]);
        CHECK(at[i] >= notes[i].made && at[i] <= last + count);
        CHECK(!notes[order[0]].own || at[i] == notes[i].made);
        for (size_t j = i + 1; room && j < count; ++j) {
          CHECK(at[i] < at[j] || (at[i] == at[j] && turn[j] > turn[i]));
        }
      }
      if (room) {
        CHECK(r.state == state && r.cut == cutOf(newest.alert.event));
        CHECK(!overruled(newest.alert, at[count - 1], r));
        for (size_t i = 0; i + 1 < count; ++i) {
          CHECK(overruled(notes[i].alert, at[i], r) == (otherwiseAt(notes[i].alert.event, r) > at[i]));
          if (cutOf(notes[i].alert.event) != cutOf(newest.alert.event) && at[i] < at[count - 1]) {
            CHECK(overruled(notes[i].alert, at[i], r));
          }
        }
      }
      if (gFailures > 20) {
        return;
      }
    } while (std::next_permutation(order.begin(), order.end()));
  }
  gSeed = seedBefore;
  // (By their own times and their notes' alone, LOAD stood otherwise at the end in thousands of these
  // orders.)
  CHECK(orders > 12000 && wrongByTheTimes > 2000 && moved > 12000 && ownMoved > 100 && noRoom > 0 && noRoom < orders / 50);
  printf("  (alarms of one run in %lu orders of arrival: by their own times and their notes' alone LOAD stood wrongly at the end of %lu; "
         "%lu times were put in order, %lu of them of alarms with a time of their own; in %lu orders one came between two of one second)\n",
         orders, wrongByTheTimes, moved, ownMoved, noRoom);

  // Notes that each reach Notehub as long after their polls as the others of their run go by their
  // notes' times, in the order in which the client found them: more of them than are kept. So do
  // alarms with a time of their own, by that.
  for (int run = 0; run < 200; ++run) {
    RunClocks inOrder = RunClocks();
    const bool own = run % 2 == 1;
    const uint32_t late = own ? 0 : randomBelow(5000);
    uint32_t up = randomBelow(100), made = T0 + randomBelow(1000) + up, polls = 0;
    for (int i = 0; i < 20; ++i) {
      const uint32_t step = i == 0 || randomBelow(4) != 0 ? 1 + randomBelow(4000) : 0;  // 0: another of the same poll
      up += step;
      made += step;
      polls += step != 0 ? 1 : 0;
      CHECK(runTime(77, up, made + late, own, &inOrder) == made + late);
    }
    CHECK(inOrder.runs[0].run == 77 && inOrder.runs[0].count == (polls < RUN_MARKS ? polls : RUN_MARKS) && inOrder.runs[1].run == 0);
    CHECK(inOrder.runs[0].began + up == made + late && inOrder.runs[0].ups[inOrder.runs[0].count - 1] == up);
  }
  // In that order with each note as late as it likes, an alarm goes by a time no earlier than its
  // poll's, later than the one's before it (the same for one of the same poll), and no later than a
  // second for each alarm after the latest of the notes so far.
  for (int run = 0; run < 200; ++run) {
    RunClocks inOrder = RunClocks();
    uint32_t up = randomBelow(100), made = T0 + randomBelow(1000) + up, before = 0, latest = 0;
    bool samePoll = false;
    for (uint32_t i = 0; i < 20; ++i) {
      const uint32_t reached = made + (randomBelow(3) == 0 ? 0 : randomBelow(9000));
      latest = reached > latest ? reached : latest;
      const uint32_t at = runTime(78, up, reached, false, &inOrder);
      CHECK(at >= made && at <= latest + i && (samePoll ? at == before : at > before));
      before = at;
      const uint32_t step = randomBelow(4) == 0 ? 0 : 1 + randomBelow(4000);
      samePoll = step == 0;
      up += step;
      made += step;
    }
  }
}

// The mark of a client's run (runMark()): of the microseconds that the client had run when it made the
// run's first note of its charger, of its clock's second then, and of the run's number in the client's
// count of its runs. (The review's twenty-sixth round: with the microseconds alone, a client that
// starts again and comes to that note at the same microsecond of its own time had the mark of the run
// before, and the server took its warning for an older word of that run.)
static void testRunMark() {
  // The stirring, written a second time: the last step of MurmurHash3.
  const auto again = [](uint32_t number) {
    uint64_t h = number;
    h ^= h >> 16;
    h = (h * 0x85EBCA6Bull) & 0xFFFFFFFFull;
    h ^= h >> 13;
    h = (h * 0xC2B2AE35ull) & 0xFFFFFFFFull;
    h ^= h >> 16;
    return (uint32_t)h;
  };
  // How many pairs of a set of marks are the same.
  const auto pairsOf = [](std::vector<uint32_t> marks) {
    std::sort(marks.begin(), marks.end());
    uint64_t pairs = 0, alike = 0;
    for (size_t i = 1; i < marks.size(); ++i) {
      alike = marks[i] == marks[i - 1] ? alike + 1 : 0;
      pairs += alike;
    }
    return pairs;
  };
  CHECK(pairsOf({7, 3, 7, 9, 7, 3}) == 4 && pairsOf({1, 2, 3}) == 0 && pairsOf({}) == 0);

  // Figures that were worked out apart from this code and from the header's: of the microseconds and
  // the second, and with a count.
  CHECK_NUM(runMark(500654330UL, 1796486430UL, 0), 2696520167UL);
  CHECK_NUM(runMark(5000250UL, 1798000047UL, 0), 3344775093UL);
  CHECK_NUM(runMark(0, 1, 0), 1364076727UL);
  CHECK_NUM(runMark(0xFFFFFFFFUL, 0xFFFFFFFFUL, 0), 2114883783UL);
  CHECK_NUM(runMark(0, 0x80000000UL, 0), 1832674721UL);
  CHECK_NUM(runMark(5000250UL, 0, 1), 799215797UL);
  CHECK_NUM(runMark(5000250UL, 0, 2), 3046644187UL);
  CHECK_NUM(runMark(5000250UL, 1798000047UL, 1), 4099856111UL);
  CHECK_NUM(runMark(5000250UL, 1798000047UL, 2), 2164890423UL);
  CHECK_NUM(runMark(0, 0, 0xFFFFFFFFUL), 3807975093UL);
  CHECK_NUM(runMark(123456789UL, 1798000042UL, 57), 2235569867UL);
  CHECK_NUM(runMark(0xFFFFFFFFUL, 0xFFFFFFFFUL, 0xFFFFFFFFUL), 835893607UL);
  CHECK_NUM(stirBits(1796486430UL), 3178152221UL);
  CHECK_NUM(stirBits(1), 1364076727UL);
  CHECK_NUM(stirBits(0), 0);
  // Without a clock (0) and without a count (0) the mark is the microseconds, as it was: two runs have
  // the same one where they came to that note within the same two microseconds of their own time.
  CHECK_NUM(runMark(5000250UL, 0, 0), 5000251UL);
  CHECK_NUM(runMark(5000251UL, 0, 0), 5000251UL);
  CHECK_NUM(runMark(5000252UL, 0, 0), 5000253UL);
  CHECK_NUM(runMark(0xFFFFFFFEUL, 0, 0), 0xFFFFFFFFUL);
  // Never 0, which says that there is no mark: not of nothing, and not where its parts undo each other.
  CHECK_NUM(runMark(0, 0, 0), 1);
  CHECK_NUM(runMark(again(T0), T0, 0), 1);
  CHECK_NUM(runMark(again(T0) ^ 1UL, T0, 0), 1);
  CHECK_NUM(runMark(again(again(7)), 0, 7), 1);
  CHECK_NUM(runMark(again(T0 ^ again(7)), T0, 7), 1);
  // Any microseconds with any second and any count: as the second writing has it, and odd. Other
  // microseconds give another mark, but for the last bit, and so do the next second and the next count.
  uint32_t wrong = 0;
  for (int i = 0; i < 200000; ++i) {
    const uint32_t ran = randomBelow(65536) << 16 | randomBelow(65536);
    const uint32_t second = i % 4 == 0 ? randomBelow(65536) << 16 | randomBelow(65536) : i % 4 == 1 ? 0 : T0 + randomBelow(0x1000000UL);
    const uint32_t count = i % 3 == 0 ? 0 : i % 3 == 1 ? 1 + randomBelow(1000) : randomBelow(65536) << 16 | randomBelow(65536);
    const uint32_t mark = runMark(ran, second, count);
    wrong += mark == ((ran ^ again(second ^ again(count))) | 1UL) && (mark & 1UL) == 1 ? 0 : 1;
    wrong += runMark(ran ^ 1UL, second, count) == mark && runMark(ran ^ 2UL, second, count) != mark && runMark(ran + 1000, second, count) != mark ? 0 : 1;
    wrong += runMark(ran, second + 1, count) != mark && runMark(ran, second, count + 1) != mark ? 0 : 1;
    wrong += stirBits(ran) == again(ran) ? 0 : 1;
  }
  CHECK_NUM(wrong, 0);

  // Runs that came to that note at the same microsecond of their own time, as many as eight days have
  // seconds: each at another second without a count, each with another count without a clock, and with
  // both. None of the later ones has the first one's mark.
  const uint32_t ran = 5000250UL, RUNS = 8UL * 86400UL;
  std::vector<uint32_t> bySecond, byCount, byBoth, stirs, inAWindow, alone, plain;
  uint32_t asTheFirst = 0;
  for (uint32_t later = 0; later < RUNS; ++later) {
    bySecond.push_back(runMark(ran, T0 + later, 0));
    byCount.push_back(runMark(ran, 0, 1 + later));
    byBoth.push_back(runMark(ran, T0 + later, 1 + later));
    stirs.push_back(again(T0 + later));
    asTheFirst += later > 0 && (bySecond.back() == bySecond.front() || byCount.back() == byCount.front() || byBoth.back() == byBoth.front()) ? 1 : 0;
    // And runs that came to it within the same 64 microseconds: by the mark, by the microseconds
    // alone as the mark was, and with the second put in as it is.
    const uint32_t within = ran + (later * 7919UL) % 64;
    inAWindow.push_back(runMark(within, T0 + later, 1 + later));
    alone.push_back(within | 1UL);
    plain.push_back((within ^ (T0 + later)) | 1UL);
  }
  CHECK_NUM(asTheFirst, 0);
  // No two numbers are stirred to the same one, so two runs at one microsecond that differ in the second
  // alone, or in the count alone, have the same mark only where the stirred numbers differ in the last
  // bit, which the mark does not keep: of all pairs of those runs, fewer than one in four thousand
  // million.
  std::sort(stirs.begin(), stirs.end());
  CHECK(std::adjacent_find(stirs.begin(), stirs.end()) == stirs.end());
  const uint64_t all = (uint64_t)RUNS * (RUNS - 1) / 2;
  CHECK(pairsOf(bySecond) > 0 && pairsOf(bySecond) * 4000000000ull < all);
  CHECK(pairsOf(byCount) > 0 && pairsOf(byCount) * 4000000000ull < all);
  // Whatever their timing, and where both differ, it is about one pair in two thousand million: fewer
  // than one in a thousand million here. Of the microseconds alone it was one pair in 32, and with the
  // second as it is it would be one in some 160,000: two seconds that are close differ in a few low
  // bits, as two such counts of microseconds do, and the one can undo the other.
  CHECK(pairsOf(byBoth) > 0 && pairsOf(byBoth) * 1000000000ull < all);
  CHECK(pairsOf(inAWindow) > 0 && pairsOf(inAWindow) * 1000000000ull < all);
  CHECK(pairsOf(alone) * 33 > all && pairsOf(alone) * 31 < all);
  CHECK(pairsOf(plain) * 200000ull > all && pairsOf(plain) * 100000ull < all);
  // The same in the small: a second run that came to it a few microseconds otherwise than the first,
  // some seconds, hours or days later.
  static const uint32_t kLater[] = {1, 2, 3, 7, 30, 37, 59, 60, 61, 300, 3600, 86400, 121393, 196418, 317811, 514229, 604800};
  uint32_t undone = 0, same = 0;
  for (const uint32_t later : kLater) {
    for (uint32_t apart = 0; apart < 4096; ++apart) {
      undone += ((ran ^ T0) | 1UL) == (((ran ^ apart) ^ (T0 + later)) | 1UL) ? 1 : 0;
      same += runMark(ran, T0, 0) == runMark(ran ^ apart, T0 + later, 0) ? 1 : 0;
      same += runMark(ran, 0, 1) == runMark(ran ^ apart, 0, 1 + later) ? 1 : 0;
      same += runMark(ran, T0, 1) == runMark(ran ^ apart, T0 + later, 2) ? 1 : 0;
    }
  }
  CHECK(undone > 0);
  CHECK_NUM(same, 0);

  // What the same mark cost at the server, and what a mark of its own gives the next run. The first
  // run warned as it started and gave the all-clear an hour later. Then the client started again,
  // 4000 seconds after its first start, and found the warning in the reading of its start, as the first
  // run had: at the same five seconds of its own time. With a clock, both of them, or without: an alarm
  // without a time goes by the time at which its note reached Notehub, here a minute after it was made.
  const Alert nearCut = alertOf(EVENT_NEAR, 11.3f, 11.5f), clear = alertOf(EVENT_CLEAR, 12.1f, 11.5f);
  for (const bool clock : {true, false}) {
    const uint32_t first = runMark(ran, clock ? T0 + 5 : 0, 1), next = runMark(ran, clock ? T0 + 4005 : 0, 2);
    CHECK(first != next && first != (ran | 1UL) && next != (ran | 1UL));
    const uint32_t late = clock ? 0 : 60;
    for (const bool shared : {true, false}) {
      Record r = newRecord();
      uint32_t at = runTime(first, 5, T0 + 5 + late, clock, &r.runs);
      noteAlert(nearCut, at, &r);
      CHECK(at == T0 + 5 + late && tells(nearCut, at, at + 1, &r));
      at = runTime(first, 3665, T0 + 3665 + late, clock, &r.runs);
      noteAlert(clear, at, &r);
      CHECK(at == T0 + 3665 + late && tells(clear, at, at + 1, &r));
      // Under the first run's mark it goes by the second before that run's all-clear (with a time of
      // its own), or by the time of that run's own warning (without), as the older word of the two,
      // and gets no text. Under its own it goes by its own time, or its note's, and is told.
      at = runTime(shared ? first : next, 5, T0 + 4005 + late, clock, &r.runs);
      CHECK_NUM(at, !shared ? T0 + 4005 + late : clock ? T0 + 3664 : T0 + 65);
      noteAlert(nearCut, at, &r);
      CHECK(tells(nearCut, at, T0 + 4006 + late, &r) == !shared);
      // The site page: clear of the cut-off as of the all-clear, or near it as of the new warning.
      CHECK_TEXT(pageOf(r), shared ? "{\"chg\":{\"at\":" + std::to_string(T0 + 3665 + late) + ",\"ls\":1,\"lvd\":11.5}}"
                                   : "{\"chg\":{\"at\":" + std::to_string(T0 + 4005 + late) + ",\"ls\":1,\"cut\":1,\"lvd\":11.5}}");
    }
  }
}

// The number of a client's run (nextRunNumber()), and what it says of two runs (ranBefore()): the
// client's count of its runs, with a tag of the counting. (The review's thirtieth round: of a run
// that the server never heard of, a warning without a time that waited in the client's flash went by
// the time at which its note came, after a report of the run that followed, and was the newer word.
// With the runs' numbers it is the older one: testRunsByNumber().)
static void testRunNumber() {
  // The stirring, written a second time (as testRunMark() has it), and the rule.
  const auto again = [](uint32_t number) {
    uint64_t h = number;
    h ^= h >> 16;
    h = (h * 0x85EBCA6Bull) & 0xFFFFFFFFull;
    h ^= h >> 13;
    h = (h * 0xC2B2AE35ull) & 0xFFFFFFFFull;
    h ^= h >> 16;
    return (uint32_t)h;
  };
  const auto next = [&again](uint32_t last, uint32_t ranMicros, uint32_t second) {
    const uint32_t tagBefore = last / 65536, count = last % 65536;
    if (tagBefore != 0 && count != 65535) {
      return last + 1;
    }
    uint32_t tag = again(ranMicros ^ again(second)) / 65536;
    while (tag == 0 || tag == tagBefore) {
      tag = tag == 65535 ? 0 : tag + 1;
    }
    return tag * 65536 + 1;
  };
  CHECK_NUM(RUN_COUNT_MAX, 65535);
  // Figures that were worked out apart from this code and from the header's. A register that kept
  // nothing: the first run of a counting, whose tag is of the microseconds and of the clock's second.
  CHECK_NUM(nextRunNumber(0, 5000250UL, 0), 0xDCAD0001UL);
  CHECK_NUM(nextRunNumber(0, 5000250UL, 1798000047UL), 0xF66B0001UL);
  CHECK_NUM(nextRunNumber(0, 500654330UL, 1796486430UL), 0xEBED0001UL);
  CHECK_NUM(nextRunNumber(0, 0, 1), 0x2FEF0001UL);
  CHECK_NUM(nextRunNumber(0, 0xFFFFFFFFUL, 0xFFFFFFFFUL), 0xCE2D0001UL);
  // The run after one that had a number: the next of its counting, at whatever time.
  CHECK_NUM(nextRunNumber(0x2B5C0028UL, 1, 2), 0x2B5C0029UL);
  CHECK_NUM(nextRunNumber(0x2B5C0028UL, 5000250UL, 1798000047UL), 0x2B5C0029UL);
  CHECK_NUM(nextRunNumber(0x00010001UL, 0, 0), 0x00010002UL);
  CHECK_NUM(nextRunNumber(0x2B5CFFFEUL, 9, 9), 0x2B5CFFFFUL);
  CHECK_NUM(nextRunNumber(0xFFFF0001UL, 9, 9), 0xFFFF0002UL);
  // After the last run of a counting, its 65,535th: a new counting, with another tag.
  CHECK_NUM(nextRunNumber(0x2B5CFFFFUL, 5000250UL, 1798000047UL), 0xF66B0001UL);
  // A value without a tag is no number: a plain count, as the register held before there was a tag
  // (the review's twenty-sixth round), or whatever else it held. A new counting.
  CHECK_NUM(nextRunNumber(40, 5000250UL, 0), 0xDCAD0001UL);
  CHECK_NUM(nextRunNumber(1, 5000250UL, 0), 0xDCAD0001UL);
  CHECK_NUM(nextRunNumber(0xFFFFUL, 5000250UL, 0), 0xDCAD0001UL);
  // Never the tag 0, which says that there is no number: the next one instead.
  CHECK_NUM(nextRunNumber(0, 0, 0), 0x00010001UL);
  CHECK_NUM(again(12899) >> 16, 0);
  CHECK_NUM(nextRunNumber(0, 12899, 0), 0x00010001UL);
  CHECK_NUM(nextRunNumber(0, again(1798000047UL), 1798000047UL), 0x00010001UL);  // the two undo each other
  // And never the tag of the counting before: the next one instead, past 0 where that is the last.
  CHECK_NUM(again(134271) >> 16, 0x2B5C);
  CHECK_NUM(nextRunNumber(0, 134271, 0), 0x2B5C0001UL);
  CHECK_NUM(nextRunNumber(0x2B5CFFFFUL, 134271, 0), 0x2B5D0001UL);
  CHECK_NUM(nextRunNumber(0x2B5BFFFFUL, 134271, 0), 0x2B5C0001UL);
  CHECK_NUM(nextRunNumber(0x0001FFFFUL, 0, 0), 0x00020001UL);
  CHECK_NUM(again(56903) >> 16, 1);
  CHECK_NUM(nextRunNumber(0x0001FFFFUL, 56903, 0), 0x00020001UL);
  CHECK_NUM(nextRunNumber(0xFFFFFFFFUL, 56903, 0), 0x00010001UL);
  CHECK_NUM(again(30410) >> 16, 0xFFFF);
  CHECK_NUM(nextRunNumber(0, 30410, 0), 0xFFFF0001UL);
  CHECK_NUM(nextRunNumber(0xFFFFFFFFUL, 30410, 0), 0x00010001UL);

  // Which of two runs came first: where both have a number of one counting, the one with the smaller
  // count.
  CHECK(ranBefore(0x2B5C0028UL, 0x2B5C0029UL) && !ranBefore(0x2B5C0029UL, 0x2B5C0028UL));
  CHECK(ranBefore(0x2B5C0001UL, 0x2B5CFFFFUL) && !ranBefore(0x2B5CFFFFUL, 0x2B5C0001UL));
  CHECK(ranBefore(0x2B5C00FFUL, 0x2B5C0100UL) && !ranBefore(0x2B5C0100UL, 0x2B5C00FFUL));
  CHECK(ranBefore(0xFFFF0001UL, 0xFFFF0002UL) && ranBefore(0x00010001UL, 0x00010002UL) && ranBefore(0x80000001UL, 0x80000002UL));
  // Not a run and itself. Not runs of two countings, whatever their counts. Not where one of them has no
  // number, or a count without a tag: false says nothing of the two.
  CHECK(!ranBefore(0x2B5C0028UL, 0x2B5C0028UL));
  CHECK(!ranBefore(0x2B5C0028UL, 0x2B5D0029UL) && !ranBefore(0x2B5D0029UL, 0x2B5C0028UL));
  CHECK(!ranBefore(0x2B5C0028UL, 0xAB5C0029UL) && !ranBefore(0x2B5C0028UL, 0x2B5D0028UL));
  CHECK(!ranBefore(0x00010002UL, 0x00020001UL) && !ranBefore(0x00020001UL, 0x00010002UL) && !ranBefore(0x00020001UL, 0x00010003UL));
  CHECK(!ranBefore(0, 0x2B5C0029UL) && !ranBefore(0x2B5C0029UL, 0) && !ranBefore(0, 0));
  CHECK(!ranBefore(40, 41) && !ranBefore(41, 40) && !ranBefore(40, 0x2B5C0029UL) && !ranBefore(0x2B5C0029UL, 0xFFFFUL));
  CHECK(!ranBefore(0x80000001UL, 2) && !ranBefore(1, 0x80000002UL));

  // Any register with any microseconds and any second: as the second writing has it, with a tag and a
  // count that are never 0. A register with a number whose count is not the last gives the next of its
  // counting, which came after it; any other gives the first of another counting, of which it says
  // nothing.
  uint32_t wrong = 0;
  for (int i = 0; i < 200000; ++i) {
    const uint32_t ran = randomBelow(65536) << 16 | randomBelow(65536);
    const uint32_t second = i % 3 == 0 ? 0 : T0 + randomBelow(0x1000000UL);
    const uint32_t kind = randomBelow(6);
    // (one in six without a tag, and one in six with the very tag that this time would make)
    const uint32_t tag = kind == 0 ? 0 : kind == 1 ? again(ran ^ again(second)) >> 16 : 1 + randomBelow(65535);
    const uint32_t count = kind == 2 ? 65535 : kind == 3 ? 0 : randomBelow(65536);
    const uint32_t last = tag << 16 | count;
    const uint32_t number = nextRunNumber(last, ran, second);
    wrong += number == next(last, ran, second) && (number >> 16) != 0 && (number & 0xFFFF) != 0 ? 0 : 1;
    if (tag != 0 && count != 65535) {
      wrong += number == last + 1 && ranBefore(last, number) && !ranBefore(number, last) ? 0 : 1;
    } else {
      wrong += (number & 0xFFFF) == 1 && (number >> 16) != tag && !ranBefore(last, number) && !ranBefore(number, last) ? 0 : 1;
    }
  }
  CHECK_NUM(wrong, 0);

  // A client's runs one after another, from a register that holds nothing: 65,535 of one counting,
  // each after the one before it and after the first, and then another counting, of whose runs those
  // of the first say nothing.
  uint32_t number = 0, first = 0, lastOfFirst = 0;
  wrong = 0;
  for (uint32_t run = 1; run <= 70000; ++run) {
    const uint32_t before = number;
    number = nextRunNumber(number, 5000250UL + run, T0 + 40 * run);
    if (run == 1 || run == 65536) {
      wrong += (number & 0xFFFF) == 1 && (number >> 16) != 0 && (number >> 16) != (before >> 16) ? 0 : 1;
      wrong += ranBefore(before, number) || ranBefore(number, before) ? 1 : 0;
      lastOfFirst = before;
      first = run == 1 ? number : first;
    } else {
      wrong += number == before + 1 && ranBefore(before, number) && !ranBefore(number, before) && !ranBefore(number, number) ? 0 : 1;
    }
    if (run > 1 && run < 65536) {
      wrong += ranBefore(first, number) && !ranBefore(number, first) ? 0 : 1;
    } else if (run >= 65536) {
      wrong += ranBefore(first, number) || ranBefore(number, first) || ranBefore(lastOfFirst, number) || ranBefore(number, lastOfFirst) ? 1 : 0;
    }
  }
  CHECK_NUM(wrong, 0);
  CHECK(lastOfFirst == (first | 0xFFFFUL) && (number & 0xFFFF) == 70000 - 65535 && (number >> 16) != (first >> 16));
}

// A client's runs in their order (runTime() with the runs' numbers): all that a run said of its
// charger is older than what a run after it says, whatever time each has and whichever note comes
// first.
static void testRunsByNumber() {
  // Six runs of one counting, the client's fortieth and those after it, and a run of another counting.
  static const uint32_t A = 0x2B5C0028UL, B = A + 1, C = A + 2, D = A + 3, E = A + 4, F = A + 5, OTHER = 0x77770029UL;

  // The review's case. The client could not hand a warning to its Notecard, without a clock, and
  // started again; the new run's daily report, with a time of its own, says five minutes into that run
  // how LOAD is by now; and then the warning's note goes out, from the client's flash. It goes by the
  // second before the new run began: the older word, which the report overrules.
  RunClocks clocks = RunClocks();
  CHECK(runTime(9, 300, T0 + 300, true, &clocks, B) == T0 + 300);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +0: 300 at +300");
  CHECK(runTime(7, 5000, T0 + 320, false, &clocks, A) == T0 - 1);
  CHECK_TEXT(runsText(clocks), "7 #2B5C.40 began -5001: 5000 at -1; 9 #2B5C.41 began +0: 300 at +300");
  // What else waited of that run is in its order, before that second: a warning from a thousand
  // seconds earlier, by so much. One from a minute later has no second left before the new run, and
  // counts as the newer of the old run's two because it comes later.
  CHECK(runTime(7, 4000, T0 + 321, false, &clocks, A) == T0 - 1001);
  CHECK(runTime(7, 5060, T0 + 322, false, &clocks, A) == T0 - 1);
  CHECK_TEXT(runsText(clocks), "7 #2B5C.40 began -5061: 4000 at -1001, 5000 at -1, 5060 at -1; 9 #2B5C.41 began +0: 300 at +300");
  // The new run's own go by their times, as before.
  CHECK(runTime(9, 900, T0 + 900, true, &clocks, B) == T0 + 900);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +0: 300 at +300, 900 at +900; 7 #2B5C.40 began -5061: 4000 at -1001, 5000 at -1, 5060 at -1");
  // Without the numbers, as it was, the warning goes by its note's time and is the newer word. So it
  // is where one of the two runs has none, as with a client whose firmware is older, and for runs of
  // two countings: nothing says which came first.
  for (int way = 0; way < 4; ++way) {
    clocks = RunClocks();
    CHECK(runTime(9, 300, T0 + 300, true, &clocks, way == 1 ? B : way == 3 ? OTHER : 0) == T0 + 300);
    CHECK(runTime(7, 5000, T0 + 320, false, &clocks, way == 2 || way == 3 ? A : 0) == T0 + 320);
    CHECK(clocks.runs[0].run == 7 && clocks.runs[0].began == T0 - 4680 && clocks.runs[1].run == 9 && clocks.runs[1].began == T0);
  }
  // And a note of the run that came later goes by its time: nothing is before it.
  clocks = RunClocks();
  CHECK(runTime(9, 300, T0 + 300, true, &clocks, A) == T0 + 300);
  CHECK(runTime(7, 5000, T0 + 320, false, &clocks, B) == T0 + 320);

  // The other way about: the warning's note comes first, and goes by its time, twenty seconds after
  // the report's own. The report is of the later run: the newer word, by a second. (By its own time,
  // as it was, the warning stood on the site page until the next report.)
  clocks = RunClocks();
  CHECK(runTime(7, 5000, T0 + 320, false, &clocks, A) == T0 + 320);
  CHECK(runTime(9, 300, T0 + 300, true, &clocks, B) == T0 + 321);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +0: 300 at +321; 7 #2B5C.40 began -4680: 5000 at +320");
  // What the new run says next: after its report, and by its own time again once that is later.
  CHECK(runTime(9, 310, T0 + 310, true, &clocks, B) == T0 + 322);
  CHECK(runTime(9, 900, T0 + 900, true, &clocks, B) == T0 + 900);
  // One more of the old run, whose note comes later still: no later than the old run's first, which
  // went by the time of its note, and so before all that the new run said.
  CHECK(runTime(7, 5060, T0 + 1000, false, &clocks, A) == T0 + 320);
  CHECK_TEXT(runsText(clocks), "7 #2B5C.40 began -5061: 5000 at +320, 5060 at +320; 9 #2B5C.41 began +0: 300 at +321, 310 at +322, 900 at +900");
  // (Without the numbers: the report by its own time, before the warning.)
  clocks = RunClocks();
  CHECK(runTime(7, 5000, T0 + 320, false, &clocks) == T0 + 320 && runTime(9, 300, T0 + 300, true, &clocks) == T0 + 300);

  // Both without a time. In their order, each goes by its note's time; two in one second are a second
  // apart.
  clocks = RunClocks();
  CHECK(runTime(7, 5000, T0, false, &clocks, A) == T0 && runTime(9, 300, T0 + 600, false, &clocks, B) == T0 + 600);
  clocks = RunClocks();
  CHECK(runTime(7, 5000, T0, false, &clocks, A) == T0 && runTime(9, 5, T0, false, &clocks, B) == T0 + 1);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began -5: 5 at +1; 7 #2B5C.40 began -5000: 5000 at +0");
  // The later run's first: the earlier run's goes by the second before that run began, as far as its
  // note says when that was.
  clocks = RunClocks();
  CHECK(runTime(9, 300, T0 + 600, false, &clocks, B) == T0 + 600);
  CHECK(runTime(7, 5000, T0 + 620, false, &clocks, A) == T0 + 299);
  CHECK_TEXT(runsText(clocks), "7 #2B5C.40 began -4701: 5000 at +299; 9 #2B5C.41 began +300: 300 at +600");

  // One with a time of its own, of the earlier run, whose note comes after the later run's: by its own
  // time, as before, up to the second before the later run began ...
  clocks = RunClocks();
  CHECK(runTime(9, 300, T0 + 300, true, &clocks, B) == T0 + 300);
  CHECK(runTime(7, 5000, T0 - 50, true, &clocks, A) == T0 - 50);
  CHECK(runTime(7, 5049, T0 - 1, true, &clocks, A) == T0 - 1);
  CHECK_TEXT(runsText(clocks), "7 #2B5C.40 began -5050: 5000 at -50, 5049 at -1; 9 #2B5C.41 began +0: 300 at +300");
  // ... and no later than that where its own time is: the client's clock was put right in between,
  // and the order of its runs is not of its clock.
  for (const uint32_t late : {(uint32_t)0, (uint32_t)10, (uint32_t)4000}) {
    clocks = RunClocks();
    CHECK(runTime(9, 300, T0 + 300, true, &clocks, B) == T0 + 300);
    CHECK(runTime(7, 5000, T0 + late, true, &clocks, A) == T0 - 1);
    CHECK_TEXT(runsText(clocks), "7 #2B5C.40 began -5001: 5000 at -1; 9 #2B5C.41 began +0: 300 at +300");
  }

  // A client that started again and again, each time with the controller's warning in the reading of
  // its start, without a clock and without a Notecard that took the note: five runs, and then one
  // whose report goes out, twenty seconds into it. The five warnings follow from the client's flash,
  // the oldest first. All go by the second before the run that goes on began, each the newer of them
  // because it comes later, and the report stays the newest word. The run that goes on keeps its
  // place among the three that are kept, whichever was heard of longest ago.
  clocks = RunClocks();
  CHECK(runTime(21, 20, T0 + 1000, true, &clocks, F) == T0 + 1000);
  for (uint32_t run = 0; run < 5; ++run) {
    CHECK(runTime(7 + 2 * run, 30, T0 + 1010 + run, false, &clocks, A + run) == T0 + 979);
    CHECK(clocks.runs[0].run == 7 + 2 * run && clocks.runs[0].number == A + run && clocks.runs[0].began == T0 + 949);
    CHECK(clocks.runs[run == 0 ? 1 : 2].run == 21 && clocks.runs[run == 0 ? 1 : 2].began == T0 + 980);
  }
  CHECK_TEXT(runsText(clocks), "15 #2B5C.44 began +949: 30 at +979; 13 #2B5C.43 began +949: 30 at +979; 21 #2B5C.45 began +980: 20 at +1000");
  // (Without the numbers each warning goes by its note's time, after the report; with a run that gives
  // way by when it was heard of alone, the third warning took the place of the run that goes on, and
  // went by its note's time.)
  clocks = RunClocks();
  CHECK(runTime(21, 20, T0 + 1000, true, &clocks) == T0 + 1000);
  for (uint32_t run = 0; run < 5; ++run) {
    CHECK(runTime(7 + 2 * run, 30, T0 + 1010 + run, false, &clocks) == T0 + 1010 + run);
  }
  CHECK_TEXT(runsText(clocks), "15 began +984: 30 at +1014; 13 began +983: 30 at +1013; 11 began +982: 30 at +1012");
  // The warnings first, and the report after them, as the server reads alarms before reports that
  // came together: each warning by its note's time, a second after the one before where the two came
  // in one second, and the report after the last of them.
  clocks = RunClocks();
  for (uint32_t run = 0; run < 5; ++run) {
    CHECK(runTime(7 + 2 * run, 30, T0 + 1010 + run / 2, false, &clocks, A + run) == T0 + 1010 + run);
  }
  CHECK(runTime(21, 20, T0 + 1000, true, &clocks, F) == T0 + 1015);
  CHECK_TEXT(runsText(clocks), "21 #2B5C.45 began +980: 20 at +1015; 15 #2B5C.44 began +982: 30 at +1014; 13 #2B5C.43 began +981: 30 at +1013");

  // Three runs are kept. Where each of them began after the run of a note that comes now, nothing is
  // kept of that run: its notes go by the second before the first of those beginnings, in the order
  // in which they come, and one with a time of its own from before that by its time.
  clocks = RunClocks();
  CHECK(runTime(9, 100, T0 + 100, true, &clocks, B) == T0 + 100 && runTime(11, 100, T0 + 1100, true, &clocks, C) == T0 + 1100);
  CHECK(runTime(13, 100, T0 + 2100, true, &clocks, D) == T0 + 2100);
  const char *const kThree = "13 #2B5C.43 began +2000: 100 at +2100; 11 #2B5C.42 began +1000: 100 at +1100; 9 #2B5C.41 began +0: 100 at +100";
  CHECK_TEXT(runsText(clocks), kThree);
  CHECK(runTime(7, 50, T0 + 2200, false, &clocks, A) == T0 - 1 && runTime(7, 60, T0 + 2201, false, &clocks, A) == T0 - 1);
  CHECK(runTime(7, 40, T0 - 500, true, &clocks, A) == T0 - 500 && runTime(7, 70, T0 + 5, true, &clocks, A) == T0 - 1);
  CHECK_TEXT(runsText(clocks), kThree);
  // A run after those three takes the place of the one that was heard of longest ago, as before,
  CHECK(runTime(15, 10, T0 + 3010, true, &clocks, E) == T0 + 3010);
  CHECK_TEXT(runsText(clocks), "15 #2B5C.44 began +3000: 10 at +3010; 13 #2B5C.43 began +2000: 100 at +2100; 11 #2B5C.42 began +1000: 100 at +1100");
  // ... and what comes of that one now goes by the second before the next run began.
  CHECK(runTime(9, 150, T0 + 3100, false, &clocks, B) == T0 + 999);
  // A run whose number says nothing of the others takes that place too, at its time,
  CHECK(runTime(99, 10, T0 + 5000, false, &clocks) == T0 + 5000);
  CHECK_TEXT(runsText(clocks), "99 began +4990: 10 at +5000; 15 #2B5C.44 began +3000: 10 at +3010; 13 #2B5C.43 began +2000: 100 at +2100");
  CHECK(runTime(98, 10, T0 + 5001, false, &clocks, OTHER) == T0 + 5001);
  CHECK_TEXT(runsText(clocks), "98 #7777.41 began +4991: 10 at +5001; 99 began +4990: 10 at +5000; 15 #2B5C.44 began +3000: 10 at +3010");
  // ... and such a run gives way, not the run that began after the one whose note comes now.
  CHECK(runTime(13, 200, T0 + 5002, false, &clocks, D) == T0 + 2999);
  CHECK_TEXT(runsText(clocks), "13 #2B5C.43 began +2799: 200 at +2999; 98 #7777.41 began +4991: 10 at +5001; 15 #2B5C.44 began +3000: 10 at +3010");

  // A run between two that are kept takes the place of the one before it: its note goes by a later
  // time than that one's newest word, and by the second before the next run began.
  clocks = RunClocks();
  CHECK(runTime(7, 100, T0 + 100, true, &clocks, A) == T0 + 100 && runTime(11, 100, T0 + 1100, true, &clocks, C) == T0 + 1100);
  CHECK(runTime(13, 100, T0 + 2100, true, &clocks, D) == T0 + 2100);
  CHECK(runTime(9, 50, T0 + 2200, false, &clocks, B) == T0 + 999);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +949: 50 at +999; 13 #2B5C.43 began +2000: 100 at +2100; 11 #2B5C.42 began +1000: 100 at +1100");
  // The first run's next goes by the second before that one began now: nothing is kept of it any more.
  CHECK(runTime(7, 200, T0 + 2300, false, &clocks, A) == T0 + 948);
  // Between a run whose newest word went by its note's time and a later run that began before that
  // time: by that time, as the newer of the two because it comes later, and before what the later run
  // said after it.
  clocks = RunClocks();
  CHECK(runTime(7, 30, T0 + 1010, false, &clocks, A) == T0 + 1010);
  CHECK(runTime(11, 20, T0 + 1000, true, &clocks, C) == T0 + 1011);
  CHECK(runTime(9, 25, T0 + 1020, false, &clocks, B) == T0 + 1010);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +954: 25 at +1010; 11 #2B5C.42 began +980: 20 at +1011; 7 #2B5C.40 began +980: 30 at +1010");
  // The run's own order comes first. An older one of that run which comes after it, as a daily report
  // does that the server reads after the alarms, is the older word of those two whatever an earlier
  // run's newest word went by: it goes where its run's beginning has it, and not by that same second
  // (where it would be the newer of the two, coming later). So does one between the two. A newer one
  // of the run has no second left, and goes by the older one's time.
  CHECK(runTime(9, 10, T0 + 1030, false, &clocks, B) == T0 + 964);
  CHECK(runTime(9, 15, T0 + 1040, false, &clocks, B) == T0 + 969);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +954: 10 at +964, 15 at +969, 25 at +1010; "
                               "11 #2B5C.42 began +980: 20 at +1011; 7 #2B5C.40 began +980: 30 at +1010");
  CHECK(runTime(9, 40, T0 + 1050, false, &clocks, B) == T0 + 1010);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +939: 10 at +964, 15 at +969, 25 at +1010, 40 at +1010; "
                               "11 #2B5C.42 began +980: 20 at +1011; 7 #2B5C.40 began +980: 30 at +1010");
  // Where the run's next newer one goes by a later time than the earlier run's newest word, an older
  // one goes between the two, and by that word's time where they leave no second (the second case).
  clocks = RunClocks();
  CHECK(runTime(7, 30, T0 + 1010, false, &clocks, A) == T0 + 1010);
  CHECK(runTime(9, 25, T0 + 1020, false, &clocks, B) == T0 + 1020);
  CHECK(runTime(9, 10, T0 + 1030, false, &clocks, B) == T0 + 1011);
  CHECK(runTime(9, 20, T0 + 1012, true, &clocks, B) == T0 + 1012);
  CHECK(runTime(9, 26, T0 + 1011, true, &clocks, B) == T0 + 1021);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +985: 10 at +1011, 20 at +1012, 25 at +1020, 26 at +1021; 7 #2B5C.40 began +980: 30 at +1010");
  clocks = RunClocks();
  CHECK(runTime(7, 30, T0 + 1010, false, &clocks, A) == T0 + 1010);
  CHECK(runTime(9, 25, T0 + 1011, true, &clocks, B) == T0 + 1011);
  CHECK(runTime(9, 10, T0 + 1030, false, &clocks, B) == T0 + 1010);
  CHECK(runTime(9, 20, T0 + 1040, false, &clocks, B) == T0 + 1010);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +986: 10 at +1010, 20 at +1010, 25 at +1011; 7 #2B5C.40 began +980: 30 at +1010");
  // One between two of its run that are a second apart, the newer of them at the second of the earlier
  // run's newest word: by the older one's time, as within a run, and not by that word's.
  clocks = RunClocks();
  CHECK(runTime(7, 30, T0 + 1010, false, &clocks, A) == T0 + 1010);
  CHECK(runTime(9, 25, T0 + 1011, true, &clocks, B) == T0 + 1011);
  CHECK(runTime(9, 20, T0 + 1030, false, &clocks, B) == T0 + 1010);
  CHECK(runTime(9, 10, T0 + 1009, true, &clocks, B) == T0 + 1009);
  CHECK(runTime(9, 15, T0 + 1050, false, &clocks, B) == T0 + 1009);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +986: 10 at +1009, 15 at +1009, 20 at +1010, 25 at +1011; 7 #2B5C.40 began +980: 30 at +1010");

  // No further than a week from its time, as within a run. A later run that began a week or more
  // before the note came has no say, and keeps no place for it: the note goes by its time.
  CHECK_NUM(RUN_BACK_SEC, 604800);
  for (const uint32_t late : {(uint32_t)604799, (uint32_t)604800}) {
    clocks = RunClocks();
    CHECK(runTime(9, 300, T0 + 300, true, &clocks, B) == T0 + 300);
    CHECK(runTime(7, 5000, T0 + late, false, &clocks, A) == (late == 604799 ? T0 - 1 : T0 + 604800));
    CHECK_TEXT(runsText(clocks), late == 604799 ? "7 #2B5C.40 began -5001: 5000 at -1; 9 #2B5C.41 began +0: 300 at +300"
                                                : "7 #2B5C.40 began +599800: 5000 at +604800; 9 #2B5C.41 began +0: 300 at +300");
    clocks = RunClocks();
    CHECK(runTime(9, 100, T0 + 100, true, &clocks, B) == T0 + 100 && runTime(11, 100, T0 + 1100, true, &clocks, C) == T0 + 1100);
    CHECK(runTime(13, 100, T0 + 2100, true, &clocks, D) == T0 + 2100);
    CHECK(runTime(7, 50, T0 + 2000 + late, false, &clocks, A) == (late == 604799 ? T0 + 1999 : T0 + 606800));
    CHECK_TEXT(runsText(clocks), std::string(late == 604799 ? "7 #2B5C.40 began +1949: 50 at +1999" : "7 #2B5C.40 began +606750: 50 at +606800") +
                                     "; 13 #2B5C.43 began +2000: 100 at +2100; 11 #2B5C.42 began +1000: 100 at +1100");
  }
  // Nor has an earlier run whose newest word went by a time a week or more after this note's own.
  for (const uint32_t late : {(uint32_t)604799, (uint32_t)604800}) {
    clocks = RunClocks();
    CHECK(runTime(7, 5000, T0 + 300 + late, false, &clocks, A) == T0 + 300 + late);
    CHECK(runTime(9, 300, T0 + 300, true, &clocks, B) == (late == 604799 ? T0 + 300 + 604800 : T0 + 300));
  }
  // A note of an earlier run that waited for longer than a week has gone by its note's time, after
  // all that the next run said until then. That run's own order stands: one of it that comes later
  // still, and belongs between two of its run, goes there, and its next newer one after the old note.
  clocks = RunClocks();
  CHECK(runTime(9, 86400, T0 + 86400, false, &clocks, B) == T0 + 86400);
  CHECK(runTime(9, 3 * 86400, T0 + 3 * 86400, false, &clocks, B) == T0 + 3 * 86400);
  CHECK(runTime(7, 100, T0 + 8 * 86400, false, &clocks, A) == T0 + 8 * 86400);
  CHECK(runTime(9, 2 * 86400, T0 + 8 * 86400 + 60, false, &clocks, B) == T0 + 2 * 86400);
  CHECK(runTime(9, 4 * 86400, T0 + 8 * 86400 + 90, false, &clocks, B) == T0 + 8 * 86400 + 1);
  CHECK_TEXT(runsText(clocks), "9 #2B5C.41 began +0: 86400 at +86400, 172800 at +172800, 259200 at +259200, 345600 at +691201; "
                               "7 #2B5C.40 began +691100: 100 at +691200");
  // A run's own order that would put a note further back than a week starts anew with it, as before:
  // at its time, which is no later than the second before the next run began. (As it was, at its
  // note's time: the newer word.)
  for (const bool numbered : {true, false}) {
    clocks = RunClocks();
    CHECK(runTime(7, 100, T0 - 799900, true, &clocks, numbered ? A : 0) == T0 - 799900);
    CHECK(runTime(9, 300, T0 + 300, true, &clocks, numbered ? B : 0) == T0 + 300);
    CHECK(runTime(7, 5000, T0 + 320, false, &clocks, numbered ? A : 0) == (numbered ? T0 - 1 : T0 + 320));
    CHECK_TEXT(runsText(clocks), numbered ? "7 #2B5C.40 began -5001: 5000 at -1; 9 #2B5C.41 began +0: 300 at +300"
                                          : "7 began -4680: 5000 at +320; 9 began +0: 300 at +300");
  }
  // A running time that leaves no time before the next run's beginning: the note goes by the second
  // before that beginning all the same, and nothing is reckoned from before all time.
  for (const uint32_t up : {T0 - 2, T0 - 1, T0 + 5}) {
    clocks = RunClocks();
    CHECK(runTime(9, 300, T0 + 300, true, &clocks, B) == T0 + 300);
    CHECK(runTime(7, up, T0 + 10, false, &clocks, A) == T0 - 1);
    CHECK(clocks.runs[0].run == 7 && clocks.runs[0].count == 1 && clocks.runs[0].ats[0] == T0 - 1);
    CHECK_NUM(clocks.runs[0].began, up == T0 - 2 ? 1 : T0 + 10 - up);
  }

  // Up to three runs of a client, with up to four alarms each, which come in any order. The client's
  // clock is set from one of a run's alarms on, from its first, or not at all, and is right, or off by
  // up to an hour. A note without a time of its own reaches Notehub when it was made, or up to two
  // hours later, by when the next runs have begun. Each goes by the time that the rule gives it, made
  // up here again from all that came so far. And of all that came so far, the one that the client
  // found last, the newest of its latest run, goes by a later time than every other: what it says
  // stands.
  struct Note {
    uint32_t run, up, time;
    bool own;
  };
  struct Seen {
    uint32_t up, at;
  };
  const uint32_t seedBefore = gSeed;
  gSeed = 30;
  unsigned long placed = 0, moved = 0, ownMoved = 0, wrongByTheTimes = 0, tied = 0, late = 0;
  for (int round = 0; round < 6000; ++round) {
    const uint32_t runs = 2 + randomBelow(2);
    uint32_t begins = T0 + randomBelow(86400);
    std::vector<Note> notes;
    for (uint32_t run = 0; run < runs; ++run) {
      const uint32_t count = 1 + randomBelow(RUN_MARKS), clockKind = randomBelow(3);
      const uint32_t clockFrom = clockKind == 0 ? count : clockKind == 1 ? 0 : randomBelow(count + 1);
      const bool clockOff = randomBelow(8) == 0;
      uint32_t up = 5 + randomBelow(600);
      for (uint32_t i = 0; i < count; ++i) {
        const bool own = i >= clockFrom;
        const uint32_t made = begins + up;
        const uint32_t time = own ? (clockOff ? made + randomBelow(7200) - 3600 : made) : made + (randomBelow(3) == 0 ? randomBelow(3) : randomBelow(7200));
        notes.push_back({run, up, time, own});
        up += randomBelow(4) == 0 ? 1 + randomBelow(3) : 30 + randomBelow(1200);
      }
      begins += up + 5 + randomBelow(900);
    }
    for (size_t i = notes.size(); i > 1; --i) {
      std::swap(notes[i - 1], notes[randomBelow((uint32_t)i)]);
    }
    RunClocks kept = RunClocks();
    std::vector<Seen> seen[3];
    uint32_t began[3] = {0, 0, 0};
    uint32_t newestRun = 0, newestUp = 0, newestAt = 0, latestTime = 0, latestAt = 0;
    std::vector<uint32_t> ats;
    for (size_t n = 0; n < notes.size(); ++n) {
      const Note &note = notes[n];
      // The rule again: the newest word of the runs before this one, and the first beginning of the
      // runs after it.
      uint32_t since = 0, until = 0;
      for (uint32_t other = 0; other < runs; ++other) {
        for (const Seen &s : seen[other]) {
          since = other < note.run && s.at > since ? s.at : since;
        }
        if (other > note.run && !seen[other].empty()) {
          until = until == 0 || began[other] < until ? began[other] : until;
        }
      }
      uint32_t time = note.time;
      bool own = note.own;
      if (until != 0 && time >= until) {
        time = until - 1;
        own = false;
      }
      std::vector<Seen> &mine = seen[note.run];
      began[note.run] = mine.empty() || time - note.up < began[note.run] ? time - note.up : began[note.run];
      uint32_t expected = own ? time : began[note.run] + note.up;
      const Seen *lower = nullptr, *upper = nullptr;
      for (const Seen &s : mine) {
        if (s.up < note.up && (lower == nullptr || s.up > lower->up)) {
          lower = &s;
        } else if (s.up > note.up && (upper == nullptr || s.up < upper->up)) {
          upper = &s;
        }
      }
      uint32_t floor = 0;
      if (lower != nullptr) {
        expected = expected > lower->at + 1 ? expected : lower->at + 1;
        floor = lower->at;
      }
      uint32_t ceiling = upper != nullptr ? upper->at : 0;
      if (since != 0 && (upper == nullptr || since < upper->at)) {  // the run's own order comes first
        expected = expected <= since ? since + 1 : expected;
        floor = since > floor ? since : floor;
      }
      ceiling = until != 0 && (ceiling == 0 || until < ceiling) ? until : ceiling;
      if (ceiling != 0 && expected >= ceiling) {
        expected = ceiling - 1 < floor ? floor : ceiling - 1;
      }
      const uint32_t at = runTime(100 + note.run, note.up, note.time, note.own, &kept, 0x51510000UL + 7 + note.run);
      CHECK(at == expected);
      // Within its run, one that comes after a newer one is the older word of the two: it goes by an
      // earlier time than that one, or where the next older one of its run leaves no second, by that
      // one's time.
      CHECK(upper == nullptr || at < upper->at || (lower != nullptr && at == lower->at));
      late += upper != nullptr ? 1 : 0;
      mine.push_back({note.up, at});
      ats.push_back(at);
      ++placed;
      moved += at != note.time ? 1 : 0;
      ownMoved += note.own && at != note.time ? 1 : 0;
      // The one that the client found last, of those that came so far.
      if (n == 0 || note.run > newestRun || (note.run == newestRun && note.up > newestUp)) {
        newestRun = note.run;
        newestUp = note.up;
        newestAt = at;
      }
      for (size_t i = 0; i <= n; ++i) {
        CHECK(ats[i] < newestAt || (notes[i].run == newestRun && notes[i].up == newestUp));
      }
      // (By the times as they come, the newest word is another one in many of these.)
      if (n == 0 || note.time >= latestTime) {
        latestTime = note.time;
        latestAt = at;
      }
      wrongByTheTimes += latestAt != newestAt ? 1 : 0;
      for (size_t i = 0; i < n; ++i) {
        tied += ats[i] == at ? 1 : 0;
      }
    }
    // All three runs are kept, each with all of its alarms in their order, and the earliest beginning
    // that the rule allowed.
    for (uint32_t run = 0; run < runs; ++run) {
      const RunClock *clock = nullptr;
      for (const RunClock &c : kept.runs) {
        clock = c.run == 100 + run ? &c : clock;
      }
      CHECK(clock != nullptr && clock->count == seen[run].size() && clock->began == began[run] && clock->number == 0x51510000UL + 7 + run);
      if (clock == nullptr) {
        continue;
      }
      std::sort(seen[run].begin(), seen[run].end(), [](const Seen &a, const Seen &b) { return a.up < b.up; });
      for (size_t i = 0; i < seen[run].size() && i < clock->count; ++i) {
        CHECK(clock->ups[i] == seen[run][i].up && clock->ats[i] == seen[run][i].at);
        CHECK(i == 0 || clock->ats[i] >= clock->ats[i - 1]);
      }
    }
    if (gFailures > 20) {
      return;
    }
  }
  CHECK(placed > 30000 && moved > 8000 && ownMoved > 500 && wrongByTheTimes > 5000 && tied > 100 && late > 5000);
  printf("  (alarms of two and three runs in 6000 orders of arrival: %lu alarms, of which %lu went by another time than their own or their "
         "note's, %lu of them with a time of their own; by the times as they came, the newest word was another than the client's last %lu "
         "times; %lu times two went by one second; %lu came after a newer one of their run)\n",
         placed, moved, ownMoved, wrongByTheTimes, tied, late);

  // Up to seven runs with up to six alarms each: more than are kept, of runs and of each run's alarms.
  // What the client found last, of all that came so far, still goes by a later time than every other.
  unsigned long many = 0, notKept = 0;
  for (int round = 0; round < 6000; ++round) {
    const uint32_t runs = 2 + randomBelow(6);
    uint32_t begins = T0 + randomBelow(86400);
    std::vector<Note> notes;
    for (uint32_t run = 0; run < runs; ++run) {
      const uint32_t count = 1 + randomBelow(6), clockKind = randomBelow(3);
      const uint32_t clockFrom = clockKind == 0 ? count : clockKind == 1 ? 0 : randomBelow(count + 1);
      const bool clockOff = randomBelow(8) == 0;
      // (a client that starts again and again finds the same at the same second of each run)
      uint32_t up = round % 3 == 0 ? 5 : 5 + randomBelow(600);
      for (uint32_t i = 0; i < count; ++i) {
        const bool own = i >= clockFrom;
        const uint32_t made = begins + up;
        const uint32_t time = own ? (clockOff ? made + randomBelow(7200) - 3600 : made) : made + (randomBelow(3) == 0 ? randomBelow(3) : randomBelow(7200));
        notes.push_back({run, up, time, own});
        up += randomBelow(4) == 0 ? 1 + randomBelow(3) : 30 + randomBelow(1200);
      }
      begins += up + 5 + randomBelow(900);
    }
    // In any order; or the last run's first and then the others' in their own order, as out of the
    // client's flash; or those first and the last run's after them.
    const uint32_t way = randomBelow(4);
    if (way < 2) {
      for (size_t i = notes.size(); i > 1; --i) {
        std::swap(notes[i - 1], notes[randomBelow((uint32_t)i)]);
      }
    } else if (way == 2) {
      std::stable_partition(notes.begin(), notes.end(), [runs](const Note &note) { return note.run == runs - 1; });
    }
    RunClocks kept = RunClocks();
    uint32_t newestRun = 0, newestUp = 0, newestAt = 0;
    std::vector<uint32_t> ats;
    for (size_t n = 0; n < notes.size(); ++n) {
      const Note &note = notes[n];
      const uint32_t at = runTime(100 + note.run, note.up, note.time, note.own, &kept, 0x51510000UL + 7 + note.run);
      ats.push_back(at);
      ++many;
      notKept += kept.runs[0].run != 100 + note.run ? 1 : 0;
      if (n == 0 || note.run > newestRun || (note.run == newestRun && note.up > newestUp)) {
        newestRun = note.run;
        newestUp = note.up;
        newestAt = at;
      }
      for (size_t i = 0; i <= n; ++i) {
        CHECK(ats[i] < newestAt || (notes[i].run == newestRun && notes[i].up == newestUp));
      }
      // The latest run that was heard of is kept, with its newest word.
      bool there = false;
      for (const RunClock &c : kept.runs) {
        there = there || (c.run == 100 + newestRun && c.count > 0 && c.ups[c.count - 1] == newestUp && c.ats[c.count - 1] == newestAt);
      }
      CHECK(there);
    }
    if (gFailures > 20) {
      return;
    }
  }
  CHECK(many > 60000 && notKept > 1000);

  // Runs whose alarms all have a time of their own, from a clock that is right: each goes by that
  // time, whichever comes first, with the numbers as without them.
  for (int round = 0; round < 2000; ++round) {
    const uint32_t runs = 2 + randomBelow(6);
    uint32_t begins = T0 + randomBelow(86400);
    std::vector<Note> notes;
    for (uint32_t run = 0; run < runs; ++run) {
      uint32_t up = 5 + randomBelow(600);
      for (uint32_t i = 0, count = 1 + randomBelow(6); i < count; ++i) {
        notes.push_back({run, up, begins + up, true});
        up += 1 + randomBelow(1200);
      }
      begins += up + 1 + randomBelow(900);
    }
    for (size_t i = notes.size(); i > 1; --i) {
      std::swap(notes[i - 1], notes[randomBelow((uint32_t)i)]);
    }
    RunClocks numbered = RunClocks(), plain = RunClocks();
    for (const Note &note : notes) {
      CHECK(runTime(100 + note.run, note.up, note.time, true, &numbered, 0x51510000UL + 7 + note.run) == note.time);
      CHECK(runTime(100 + note.run, note.up, note.time, true, &plain) == note.time);
    }
  }
  gSeed = seedBefore;
}

// The amp hours that a daily report has, with their hours: the newest report's, and none where it has
// none.
static void testAmpHoursOfADay() {
  Record r = newRecord();
  const auto of = [&r](uint32_t at, const std::string &chg) {
    dayOf(&r, at, ("{\"chg\":{" + chg + "}}").c_str());
    const auto one = [](const Counted &c) {
      CHECK(c.hours != 0 || c.tenths == 0);
      return c.hours == 0 ? std::string("-") : std::to_string(c.tenths) + " in " + std::to_string(c.hours);
    };
    return one(r.charged) + ", " + one(r.used);
  };
  CHECK_TEXT(of(T0, "\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":23"), "85 in 24, 18 in 23");
  CHECK_TEXT(of(T0 + DAY, "\"ai\":0,\"aih\":48"), "0 in 48, -");
  CHECK_TEXT(of(T0 + 2 * DAY, "\"ao\":17,\"aoh\":1"), "-, 17 in 1");
  // One that comes late, or again.
  CHECK_TEXT(of(T0 + DAY + 60, "\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":23"), "-, 17 in 1");
  CHECK_TEXT(of(T0 + 2 * DAY, "\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":23"), "-, 17 in 1");
  CHECK_TEXT(of(T0 + 3 * DAY, "\"ls\":1"), "-, -");
  // A figure needs both of its numbers, and they have to be such.
  uint32_t at = T0 + 3 * DAY;
  struct Case {
    const char *tenths, *hours, *shown;
  };
  for (const Case &c : {Case{"85", "24", "85 in 24"}, Case{"85", "0", "-"}, Case{"85", "null", "-"}, Case{"85", "-1", "-"},
                        Case{"85", "\"24\"", "-"}, Case{"85", "65535", "85 in 65535"}, Case{"85", "65536", "-"}, Case{"null", "24", "-"},
                        Case{"-1", "24", "-"}, Case{"8.5", "24", "-"}, Case{"\"85\"", "24", "-"}, Case{"10000000", "24", "10000000 in 24"},
                        Case{"10000001", "24", "-"}, Case{"4294967296", "24", "-"}}) {
    const std::string tenths = c.tenths, hours = c.hours, shown = c.shown;
    CHECK_TEXT(of(++at, "\"ai\":" + tenths + ",\"aih\":" + hours + ",\"ao\":7,\"aoh\":3"), shown + ", 7 in 3");
    CHECK_TEXT(of(++at, "\"ai\":7,\"aih\":3,\"ao\":" + tenths + ",\"aoh\":" + hours), "7 in 3, " + shown);
  }
}

// A daily report whose solar block has no "chg" says nothing of the charger: it is of a client's
// firmware of before these readings, of a client that had no memory for the block and sends the day
// with its next report, or of one that went by a label that is another client's id. The record stays
// as it is, whatever it holds and whenever the report is of.
// One whose "chg" is empty says that the client could read nothing of its charger. Where the server
// has heard of the charger, nothing is known of it from then on; what is owed stays owed.
static void testDayWithoutAWord() {
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.5f), fault = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0));
  const char *const FULL = "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,2,0],\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24,\"pm\":49,\"vmp\":17.1,"
                           "\"voc\":21.3,\"ta\":[-10,4],\"th\":23,\"tb\":[2,9]}}";
  static const uint32_t TIMES[] = {0, T0 - DAY, T0, T0 + 60, T0 + DAY, T0 + 3 * DAY};
  for (const char *wordless : {"{}", "{\"chg\":null}", "{\"chg\":\"\"}", "{\"chg\":[]}", "{\"chg\":7}"}) {
    // A server that never heard of a charger there does not hear of one now.
    Record never = newRecord(), kept;
    memcpy(&kept, &never, sizeof(kept));
    for (uint32_t at : TIMES) {
      CHECK(!dayOf(&never, at, wordless));
      CHECK(memcmp(&never, &kept, sizeof(kept)) == 0);
      CHECK_TEXT(pageOf(never, T0 + 3 * DAY), "{}");
    }
    // After a report, an alarm of LOAD's, one of the faults, and an alarm that is held and owed:
    // whatever it was that told of the charger stands, by its own time.
    for (int heard = 0; heard < 4; ++heard) {
      Record r = newRecord();
      if (heard == 0) {
        CHECK(dayOf(&r, T0, FULL));
      } else {
        noteAlert(heard == 1 ? nearCut : fault, T0, &r);
      }
      if (heard == 3) {
        hold(fault, T0, T0 + 5, "", &r);
        CHECK(owe(fault, T0, BY_TEXT, "", &r) && owe(fault, T0, BY_EMAIL, "", &r) && owesAny(r));
      }
      memcpy(&kept, &r, sizeof(kept));
      const std::string soon = pageOf(r, T0 + 3600), later = pageOf(r, T0 + 3 * DAY);
      CHECK(soon.find(heard == 1 ? "\"cut\":1" : "\"flt\":\"overload on LOAD\"") != std::string::npos);
      for (uint32_t at : TIMES) {
        CHECK(!dayOf(&r, at, wordless));
        CHECK(memcmp(&r, &kept, sizeof(kept)) == 0);
        CHECK_TEXT(pageOf(r, T0 + 3600), soon);
        CHECK_TEXT(pageOf(r, T0 + 3 * DAY), later);
        CHECK(owesAny(r) == (heard == 3));
      }
      // ... and a newer report with a block is taken as it would have been without that one.
      Record with = r, without;
      memcpy(&without, &kept, sizeof(without));
      CHECK(dayOf(&with, T0 + 2 * DAY, "{\"chg\":{\"ls\":1,\"lvd\":11.4}}"));
      CHECK(dayOf(&without, T0 + 2 * DAY, "{\"chg\":{\"ls\":1,\"lvd\":11.4}}"));
      CHECK_TEXT(pageOf(with, T0 + 2 * DAY + 60), pageOf(without, T0 + 2 * DAY + 60));
    }
  }

  const char *const silent = "{\"chg\":{}}";
  {
    // After a report, an alarm of LOAD's, one of the faults: whatever it was that told of the charger.
    for (int heard = 0; heard < 3; ++heard) {
      Record r = newRecord();
      if (heard == 0) {
        CHECK(dayOf(&r, T0, FULL));
      } else {
        noteAlert(heard == 1 ? nearCut : fault, T0, &r);
      }
      const std::string before = pageOf(r);
      // Of the same report's time, and without a time: it leaves all of that. Of one time, it takes no
      // cut-off away that the other one gives (noteCutoff()).
      CHECK(!dayOf(&r, heard == 0 ? T0 : 0, silent));
      CHECK_TEXT(pageOf(r), before);
      CHECK(dayOf(&r, T0 + DAY, silent));
      CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798086400}}");
      // Late, that report's faults and its LOAD are of before it.
      CHECK(!dayOf(&r, T0 + 60, FULL));
      CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798086400}}");
      // It is no word against an alarm of before it, nor against one that is owed.
      Record late = r;
      noteAlert(nearCut, T0 + 120, &late);
      noteAlert(fault, T0 + 120, &late);
      CHECK(!overruled(nearCut, T0 + 120, late) && !overruled(fault, T0 + 120, late));
      CHECK(wantsText(nearCut, T0 + 120, T0 + DAY + 60, late) && wantsText(fault, T0 + 120, T0 + DAY + 60, late));
      // And what comes after it is known.
      noteAlert(nearCut, T0 + DAY + 60, &r);
      CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798086460,\"ls\":1,\"cut\":1,\"lvd\":11.5}}");
    }
    // The first that a server hears after its restart: the same of a report, or an alarm, that comes
    // after it and is of before it.
    for (int late = 0; late < 3; ++late) {
      Record r = newRecord();
      CHECK(dayOf(&r, T0 + DAY, silent));
      CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798086400}}");
      if (late == 0) {
        CHECK(!dayOf(&r, T0, FULL));
      } else {
        const Alert &a = late == 1 ? nearCut : fault;
        noteAlert(a, T0, &r);
        CHECK(!overruled(a, T0, r) && wantsText(a, T0, T0 + DAY + 60, r));
      }
      CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798086400}}");
      CHECK(dayOf(&r, T0 + 2 * DAY, "{\"chg\":{\"ls\":1,\"lvd\":11.4}}"));
      CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798172800,\"ls\":1,\"lvd\":11.4}}");
    }
  }
}

// The cut-off of a warning and of a daily report that are of one second of the client's run (the review's
// twenty-ninth round). The charger's own warning goes out before its cut-off is read
// (Rounds::readLoad()), so it names none where the client had none that stands: at its first poll, say.
// A daily report that the client makes right after that poll's other reads names it, and the server puts
// the two at one time (runTime()). Whichever of the two notes comes last, the site page has the cut-off:
// with "of one time the last that comes" the warning's note, where it came after the report's, took it
// off the page until the next report.
static void testCutoffOfOneSecond() {
  const uint32_t RUN = 0x5300251Dul, UP = 60;
  // What the two notes say, by the client's own watch: the warning is made between the two parts of the
  // poll's reads, and the report after them.
  Watch watch;
  Reads poll = nothingRead();
  poll.hasState = true;
  poll.state = WARNING;
  poll.hasCutoff = true;
  poll.cutoff = rawVolts(11.5f);
  CHECK(cutoffIsLeft(poll) && !loadPart(poll).hasCutoff && groupPart(poll).hasCutoff);
  watch.addLoad(11.62f, 0.08f, loadPart(poll), CHEMISTRY_UNKNOWN, UP * 1000UL);
  CHECK_NUM(watch.owed(), EVENT_NEAR);
  const Alert warning = sentAlert(EVENT_NEAR, watch);
  CHECK(warning.cutoffVolts == 0.0f && fabsf(warning.batteryVolts - 11.62f) < 0.006f);
  watch.told(EVENT_NEAR);
  watch.addGroup(groupPart(poll));
  CHECK_NUM(watch.owed(), EVENT_NONE);
  JsonDocument made;
  watch.writeDay(made.to<JsonObject>(), true);
  const std::string day = jsonOf(made);
  CHECK_TEXT(day, "{\"chg\":{\"ls\":2,\"cut\":1,\"lvd\":11.5}}");

  // At the server, in both orders of arrival, each note with its own time or with its note's: the report
  // can be of the next second of the client's clock, and is of the same second of its run.
  for (bool reportLast : {true, false}) {
    for (uint32_t reportAt : {T0, T0 + 1}) {
      for (bool own : {true, false}) {
        Record r = newRecord();
        uint32_t at[2];
        for (bool report : {!reportLast, reportLast}) {
          // Without a time of its own a note goes by when it reached Notehub: minutes later, say.
          const uint32_t time = own ? (report ? reportAt : T0) : T0 + (report == reportLast ? 600 : 300);
          at[report] = runTime(RUN, UP, time, own, &r.runs);
          if (report) {
            dayOf(&r, at[report], day.c_str());
          } else {
            noteAlert(warning, at[report], &r);
          }
        }
        CHECK(at[reportLast] >= at[!reportLast]);  // the later one to come goes by no earlier time
        if (reportLast && own && reportAt == T0 + 1) {
          CHECK(at[true] == T0 + 1 && at[false] == T0);  // the report's own second is the later one
        } else {
          CHECK_NUM(at[true], at[false]);
        }
        CHECK(r.cutoffVolts == 11.5f && r.cutoffAt == at[true]);
        // LOAD is near its cut-off by both of them: by the state that the report read, or by the alarm.
        CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":" + std::to_string(at[true]) + (reportLast ? ",\"ls\":2" : ",\"ls\":1") +
                                  ",\"cut\":1,\"lvd\":11.5}}");
      }
    }
  }

  // The other way round: a report from before a poll of its second has no cut-off, after a poll that
  // failed, and the poll's alarm has the one that it read. That one stays where the report comes last.
  Bench b;
  b.poll(12.6f, ON, 11.5f);
  b.miss();
  JsonDocument before;
  b.watch.writeDay(before.to<JsonObject>(), true);
  CHECK_TEXT(jsonOf(before), "{\"chg\":{\"ls\":1}}");
  b.poll(11.4f, OFF, 11.5f);
  CHECK_TEXT(b.take(), "load_cut ");
  const Alert cut = sentAlert(EVENT_CUT, b.watch);
  CHECK(cut.cutoffVolts == 11.5f);
  for (bool reportLast : {true, false}) {
    Record r = newRecord();
    for (bool report : {!reportLast, reportLast}) {
      const uint32_t at = runTime(RUN, UP, T0, true, &r.runs);
      CHECK_NUM(at, T0);
      if (report) {
        dayOf(&r, at, jsonOf(before).c_str());
      } else {
        noteAlert(cut, at, &r);
      }
    }
    CHECK(r.cutoffVolts == 11.5f && r.cutoffAt == T0);
    CHECK(pageOf(r).find("\"lvd\":11.5") != std::string::npos);
  }
}

static void testPage() {
  Record r = newRecord();
  CHECK(dayOf(&r, T0, "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798000000,\"ls\":1,\"lvd\":11.5,\"flt\":\"\"}}");
  CHECK(dayOf(&r, T0 + DAY, "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,32],\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798086400,\"ls\":1,\"lvd\":11.5,\"flt\":\"charger hot\",\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24}}");
  // Its time is that of the last word, whichever it was: here the fault's.
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0)), T0 + DAY + 30, &r);
  CHECK(pageOf(r).find("{\"chg\":{\"at\":1798086430,") == 0);
  r.dayAt -= 7200;
  CHECK(dayOf(&r, T0 + DAY + 3600, "{\"chg\":{\"ls\":1,\"flt\":[0,0,0],\"ai\":0,\"aih\":1,\"ao\":0,\"aoh\":1}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798090000,\"ls\":1,\"flt\":\"\",\"ai\":0,\"aih\":1,\"ao\":0,\"aoh\":1}}");
  // One of the two amounts alone, and the other.
  CHECK(dayOf(&r, T0 + DAY + 7200, "{\"chg\":{\"ai\":4,\"aih\":2}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798093600,\"ai\":4,\"aih\":2}}");
  CHECK(dayOf(&r, T0 + DAY + 14400, "{\"chg\":{\"ao\":11,\"aoh\":3}}"));
  CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798100800,\"ao\":11,\"aoh\":3}}");
  // Every fault at once: the page names each of them, as it is where someone looks up which they are.
  // (The review's twenty-ninth round: it named those that fit into 200 characters, seven or eight of
  // them, and counted the others.)
  noteAlert(alertOf(EVENT_FAULT, 12.6f, 0.0f, words(SS_ARRAY_FAULT_KNOWN, SS_LOAD_FAULT_KNOWN, SS_ALARM_KNOWN)), T0 + 2 * DAY, &r);
  JsonDocument page;
  writePage(r, T0 + 2 * DAY, page.to<JsonObject>());
  const std::string named = page["chg"]["flt"] | "";
  std::string every;
  for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
    every += (i > 0 ? ", " : "") + std::string(CONDITIONS[i].name);
  }
  CHECK_TEXT(named, every);
  CHECK(named.size() == CONDITION_NAMES_MAX - 1 && named.find(" more") == std::string::npos);
  CHECK(page["chg"]["al"] == 1);
  // And each one fewer of them.
  for (uint8_t without = 0; without < CONDITION_COUNT; ++without) {
    Record one = newRecord();
    one.told = true;
    std::string want;
    for (uint8_t i = 0; i < CONDITION_COUNT; ++i) {
      if (i != without) {
        one.faultAt[i] = T0;
        want += (want.empty() ? "" : ", ") + std::string(CONDITIONS[i].name);
      }
    }
    JsonDocument doc;
    writePage(one, T0, doc.to<JsonObject>());
    CHECK_TEXT(doc["chg"]["flt"] | "", want);
  }
}

// Beside newer word the page leaves out what is more than two days old, each part by its own time: LOAD's
// state with its cut-off, each fault, and the day's figures. Where all of it is that old it has everything:
// the badge says how old it is, and what it said before.
static void testPageOfOldWord() {
  const uint32_t HOUR = 3600UL;
  const std::string figures = ",\"ai\":85,\"aih\":24,\"ao\":18,\"aoh\":24,\"pm\":49,\"vmp\":17.1,\"voc\":21.3,\"ta\":[2,9],\"th\":23,\"tb\":[-3,4]";
  const std::string report = "{\"chg\":{\"ls\":1,\"lvd\":11.5,\"flt\":[0,0,0]" + figures + "}}";
  const auto page = [](uint32_t at, const std::string &rest) { return "{\"chg\":{\"at\":" + std::to_string(at) + rest + "}}"; };
  const Alert nearCut = alertOf(EVENT_NEAR, 11.6f, 11.6f), fault = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_OVERCURRENT, 0)),
              other = alertOf(EVENT_FAULT, 12.6f, 0.0f, words(0, SS_LOAD_FAULT_SHORT_CIRCUIT, 0));
  const std::string load = ",\"ls\":1,\"cut\":1,\"lvd\":11.6", over = ",\"flt\":\"overload on LOAD\",\"al\":1";

  // An alarm a day after the last report, and what the page has at each time after it.
  struct Case {
    const Alert &alarm;
    std::string whole, alone;  // with what the report said, and without it
  };
  const Case cases[] = {
      {nearCut, load + ",\"flt\":\"\"" + figures, load},
      {fault, ",\"ls\":1,\"lvd\":11.5" + over + figures, over + ",\"fltp\":1"},
  };
  for (const Case &c : cases) {
    Record r = newRecord();
    CHECK(dayOf(&r, T0, report.c_str()));
    const uint32_t at = T0 + DAY;
    noteAlert(c.alarm, at, &r);
    struct When {
      uint32_t now;
      bool whole;
    };
    const When whens[] = {{0, true},
                          {1000, true},
                          {at - HOUR, true},
                          {at, true},
                          {T0 + 48 * HOUR, true},
                          {T0 + 48 * HOUR + 1, false},
                          {at + 30 * HOUR, false},
                          {at + 48 * HOUR, false},
                          {at + 48 * HOUR + 1, true},
                          {at + 30 * DAY, true}};
    for (const When &w : whens) {
      CHECK_TEXT(pageOf(r, w.now), page(at, w.whole ? c.whole : c.alone));
    }
    // The next report has all of it anew.
    CHECK(dayOf(&r, T0 + 2 * DAY, report.c_str()));
    CHECK_TEXT(pageOf(r, T0 + 4 * DAY), page(T0 + 2 * DAY, ",\"ls\":1,\"lvd\":11.5,\"flt\":\"\"" + figures));
  }

  // Of a client whose reports bring nothing of the charger, by its alarms alone: LOAD and each of the
  // faults for two days from their own.
  Record r = newRecord();
  noteAlert(nearCut, T0, &r);
  noteAlert(fault, T0 + HOUR, &r);
  CHECK_TEXT(pageOf(r, T0 + 2 * HOUR), page(T0 + HOUR, load + over + ",\"fltp\":1"));
  noteAlert(other, T0 + 2 * DAY, &r);
  const std::string both = ",\"flt\":\"short circuit on LOAD, overload on LOAD\",\"al\":1,\"fltp\":1", one = ",\"flt\":\"short circuit on LOAD\",\"al\":1,\"fltp\":1";
  CHECK_TEXT(pageOf(r, T0 + 2 * DAY), page(T0 + 2 * DAY, load + both));
  CHECK_TEXT(pageOf(r, T0 + 2 * DAY + 1), page(T0 + 2 * DAY, both));
  CHECK_TEXT(pageOf(r, T0 + 2 * DAY + HOUR), page(T0 + 2 * DAY, both));
  CHECK_TEXT(pageOf(r, T0 + 2 * DAY + HOUR + 1), page(T0 + 2 * DAY, one));
  noteAlert(alertOf(EVENT_CLEAR, 12.6f, 11.6f), T0 + 5 * DAY, &r);
  CHECK_TEXT(pageOf(r, T0 + 5 * DAY), page(T0 + 5 * DAY, ",\"ls\":1,\"lvd\":11.6"));
  // A client whose clock is ahead of the server's.
  noteAlert(fault, T0 + 6 * DAY, &r);
  CHECK_TEXT(pageOf(r, T0 + 6 * DAY - HOUR), page(T0 + 6 * DAY, ",\"ls\":1,\"lvd\":11.6" + over + ",\"fltp\":1"));
}

// From a client's charger to the server's page: what the watch writes, the record reads.
static void testFromEndToEnd() {
  FakeBus bus;
  fill(&bus);
  bus.words[0x1C] = rawVolts(11.5f);
  for (uint16_t address : {0x12, 0x1B, 0x23, 0x2F, 0x30, 0x31}) {
    bus.words[address] = 0;
  }
  bus.words[0x24] = bus.words[0x32] = 1;
  bus.words[0x10] = 7;
  Rounds rounds;
  Bench b;
  Record r = newRecord();
  std::string texts;
  float battery = 12.60f;
  for (int day = 0; day < 12; ++day) {
    for (int poll = 0; poll < 1440; ++poll) {
      const bool sun = poll >= 840 && poll < 1200;  // six hours of it, which stop on the fourth day
      battery += (sun && (day < 3 || day > 9) ? 0.0025f : 0.0f) - 0.000145f;
      battery = battery > 13.2f ? 13.2f : battery;
      if (sun && poll % 60 == 0) {
        bus.words[0x28] = rawVolts(17.0f);
        bus.words[0x29] = rawWatts(day < 3 || day > 9 ? 45.0f : 3.0f + 0.01f * (float)poll);
        bus.words[0x2A] = rawVolts(21.0f + 0.01f * (float)(poll / 60 + day));
      }
      const uint32_t minute = (uint32_t)(day * 1440 + poll);
      bus.words[0x18] = (uint16_t)(1000 + minute / 30);
      bus.words[0x20] = (uint16_t)(minute / 80);
      bus.words[0x1A] = battery > volts(rawVolts(11.5f)) ? 1 : 3;
      bus.asked.clear();
      b.ms += 60000UL;
      const Reads reads = readRound(&rounds, &bus);
      b.watch.addLoad(battery, b.amps, loadPart(reads), b.kind, b.ms);
      b.watch.addGroup(groupPart(reads));
      const uint32_t at = T0 + minute * 60;
      while (b.watch.owed() != EVENT_NONE) {
        const Event event = b.watch.owed();
        const Alert a = sentAlert(event, b.watch);
        b.watch.told(event);
        noteAlert(a, at, &r);
        if (tells(a, at, at + 20, &r)) {
          texts += "day " + std::to_string(day) + ": " + textOf(a, "Silas") + "\n";
        }
      }
    }
    CHECK(dayOf(&r, T0 + (uint32_t)(day + 1) * DAY, report(&b).c_str()));
    if (day == 1) {
      CHECK_TEXT(pageOf(r), "{\"chg\":{\"at\":1798172800,\"ls\":1,\"lvd\":11.5,\"flt\":\"\",\"ai\":48,\"aih\":24,\"ao\":18,\"aoh\":24,\"pm\":45,\"vmp\":17,"
                            "\"voc\":21.1,\"ta\":[-10,-10],\"th\":23,\"tb\":[7,7]}}");
    }
  }
  CHECK_TEXT(texts, "day 10: Silas: battery 11.7V; at 11.5V the solar charger switches its LOAD output off, and this TankAlarm with it if LOAD feeds it.\n"
                    "day 10: Silas: battery 12.1V, clear of the solar charger's LOAD cut-off at 11.5V again.\n");
}

int main() {
  testRegistersAgainstTheProfile();
  testScale();
  testConditions();
  testNamesInAnyRoom();
  testRounds();
  testRoundsStopAtAMiss();
  testRoundsPassOverARefusal();
  testRoundsTakeWhatWasGiven();
  testRoundsWithASilentRegister();
  testRoundsWithRequestsNotMade();
  testRoundsLeaveTheCutoff();
  testRoundsHoldWhatBelongsTogether();
  testNearByVoltage();
  testNearByFastPolls();
  testNearByState();
  testCutAndOnAgain();
  testCutAfterReport();
  testLoadNotUsed();
  testMarginsByBank();
  testCutoffTaken();
  testCutoffOfAnotherBank();
  testCutoffWithItsCurrent();
  testCutoffAfterAFailedPoll();
  testGaps();
  testClearTime();
  testTwoParts();
  testWarningBeforeItsCutoff();
  testSights();
  testSightsByWalks();
  testStateInTheReport();
  testOwedUntilTold();
  testCutByWalks();
  testFaults();
  testFaultOverBeforeTold();
  testFaultsOfADay();
  testFaultsWordByWord();
  testAmpHours();
  testAmpHoursOfSlowClients();
  testSweeps();
  testTemperatures();
  testBlock();
  testBlockWithoutARegister();
  testNotes();
  testTexts();
  testRecordOfAlarms();
  testRecordOfDays();
  testRepeats();
  testNewsAgain();
  testHeldBack();
  testHeldFaults();
  testTextsInAnyOrder();
  testFaultTextsInAnyOrder();
  testOwedAlarms();
  testSiteKept();
  testHeldNotes();
  testEmailIdsTime();
  testFaultAgain();
  testLateNotes();
  testNotesTwice();
  testAnyOrder();
  testRunsInOrder();
  testRunMark();
  testRunNumber();
  testRunsByNumber();
  testAmpHoursOfADay();
  testDayWithoutAWord();
  testCutoffOfOneSecond();
  testPage();
  testPageOfOldWord();
  testFromEndToEnd();
  printf("charger_watch: %lu checks, %lu failures\n", gChecks, gFailures);
  return gFailures == 0 ? 0 : 1;
}
