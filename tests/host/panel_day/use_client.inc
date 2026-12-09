// Host tests of the site's use on the client, in TankAlarm-112025-Common/src/TankAlarm_PanelDay.h:
// the energy that the charger's LOAD output gave, as the watch sums it over the day's time
// (Watch::addPoll()'s `loadAmps`, Day::useSec and Day::useWattSec), the day's "use" in the daily
// report (writeDay()), and the use in the watch's flash copy (writeState(), readState()).
//
// Included by panel_day_test.cpp after its tests of the client's flash copy, whose helpers these
// tests use: Rig, runDay(), healthyDay(), sampleOf(), the samples kNight, kSun and kDead, the
// clock kMidnight, sameState(), sameChange(), stateText(), readStateText() and
// readChangedState().

// ---------------------------------------------------------------------------------------------
// The client: the site's use
// ---------------------------------------------------------------------------------------------

// A clock and a watch whose polls read the LOAD current as well: `amps`, not a number for a poll
// that did not take it.
struct UseRig {
  Watch watch;
  uint32_t nowMs;

  explicit UseRig(uint32_t startMs = 1000UL) : nowMs(startMs) {}

  Change poll(const Sample &s, float amps) { return watch.addPoll(nowMs, s, 0, amps); }

  // One poll, `ms` after the one before.
  Change after(uint32_t ms, const Sample &s, float amps) {
    nowMs += ms;
    return poll(s, amps);
  }

  // `minutes` polls a minute apart, each standing for the minute before it.
  void run(const Sample &s, float amps, uint32_t minutes) {
    for (uint32_t i = 0; i < minutes; ++i) {
      after(kMinuteMs, s, amps);
    }
  }
};

// The use that the daily report gives for `day`, Wh, or -1 when it gives none.
static double reportedUse(const Day &day) {
  JsonDocument doc;
  writeDay(day, false, 0, doc.to<JsonObject>());
  return doc["use"].isNull() ? -1.0 : doc["use"].as<double>();
}

static void testUseSums() {
  // A poll a minute, each with 0.2 A out of LOAD at 13.0 V: 2.6 W for the minute before it, by
  // night and in the sun alike. A day of them is 62.4 Wh. The first poll after the start stands
  // for no time, and adds no use either.
  const Sample night = sampleOf(13.0f, 0.0f, 0.03f);
  const Sample sun = sampleOf(13.0f, 18.5f, 2.4f);
  UseRig rig;
  rig.poll(night, 0.2f);
  CHECK(rig.watch.today().useSec == 0 && rig.watch.today().useWattSec == 0.0f);
  for (uint32_t minute = 0; minute < 1440; ++minute) {
    rig.after(kMinuteMs, minute >= 420 && minute < 1020 ? sun : night, 0.2f);
  }
  CHECK(rig.watch.today().seenSec == kDaySec && rig.watch.today().useSec == kDaySec);
  CHECK(rig.watch.today().sunSec == 600 * 60);
  CHECK(near(rig.watch.today().useWattSec, 13.0 * 0.2 * 86400.0, 0.5));
  CHECK(near(reportedUse(rig.watch.today()), 62.4, 1e-9));
  // The day ends at the report with its use, and the next one starts with none.
  const Day ended = rig.watch.finishDay(rig.nowMs);
  CHECK(ended.useSec == kDaySec && near(ended.useWattSec, 224640.0, 0.5));
  CHECK(rig.watch.today().useSec == 0 && rig.watch.today().useWattSec == 0.0f && empty(rig.watch.today()));
  rig.run(night, 0.5f, 1);
  CHECK(rig.watch.today().useSec == 60 && near(rig.watch.today().useWattSec, 390.0, 1e-3));

  // A poll that is given no LOAD current, as the client gave none before, adds no use: the
  // watches of the other tests (Rig) have none, and their days go out without it.
  Rig plain;
  plain.start(kNight);
  runDay(plain, healthyDay);
  CHECK(plain.watch.today().seenSec == kDaySec && plain.watch.today().useSec == 0);
  CHECK(plain.watch.today().useWattSec == 0.0f);
  CHECK(reportedUse(plain.watch.today()) < 0.0);

  // A poll's use is for the time since the poll before it, as its time is: up to STEP_CAP_MS ...
  UseRig gap;
  gap.poll(kNight, 0.1f);
  gap.after(STEP_CAP_MS, kNight, 0.1f);
  CHECK(gap.watch.today().seenSec == 900 && gap.watch.today().useSec == 900);
  CHECK(near(gap.watch.today().useWattSec, 12.8 * 0.1 * 900.0, 1e-3));
  // ... and none when the poll comes later than that, as it stands for no time: what the LOAD
  // output gave meanwhile was not read. The poll after it stands for its minute again. The gap
  // is in neither the time nor the use, so the day still tells of its use.
  gap.after(STEP_CAP_MS + 1, kNight, 0.1f);
  CHECK(gap.watch.today().seenSec == 900 && gap.watch.today().useSec == 900);
  CHECK(near(gap.watch.today().useWattSec, 12.8 * 0.1 * 900.0, 1e-3));
  gap.run(kNight, 0.1f, 1);
  CHECK(gap.watch.today().seenSec == 960 && gap.watch.today().useSec == 960);
  CHECK(near(reportedUse(gap.watch.today()), 0.3, 1e-9));
  // Polls set an hour apart stand for up to three and a half hours (Watch::setPollInterval()),
  // and so does their use.
  UseRig hourly;
  hourly.watch.setPollInterval(3600000UL);
  hourly.poll(kNight, 0.5f);
  hourly.after(12600000UL, kNight, 0.5f);
  CHECK(hourly.watch.today().useSec == 12600);
  CHECK(near(hourly.watch.today().useWattSec, 12.8 * 0.5 * 12600.0, 0.01));
  hourly.after(12600001UL, kNight, 0.5f);
  CHECK(hourly.watch.today().seenSec == 12600 && hourly.watch.today().useSec == 12600);

  // Nor does the first poll after the polls stopped (pollsStopped()), or after a restart
  // (restore()), add any use: it stands for no time.
  UseRig stopped;
  stopped.poll(kNight, 0.1f);
  stopped.run(kNight, 0.1f, 2);
  stopped.watch.pollsStopped();
  stopped.run(kNight, 0.1f, 1);
  CHECK(stopped.watch.today().seenSec == 120 && stopped.watch.today().useSec == 120);
  const State kept = stopped.watch.state();
  stopped.watch.restore(kept);
  stopped.run(kNight, 0.1f, 1);
  CHECK(stopped.watch.today().seenSec == 120 && stopped.watch.today().useSec == 120);
  stopped.run(kNight, 0.1f, 1);
  CHECK(stopped.watch.today().seenSec == 180 && stopped.watch.today().useSec == 180);

  // A daily report between two polls: the poll after it adds only the seconds since the report,
  // to the new day's use as to its time. The seconds before the report are in neither day.
  UseRig split;
  split.poll(kNight, 0.25f);
  split.run(kNight, 0.25f, 3);
  const Day before = split.watch.finishDay(split.nowMs + 20000UL);
  CHECK(before.seenSec == 180 && before.useSec == 180);
  CHECK(near(before.useWattSec, 12.8 * 0.25 * 180.0, 1e-3));
  CHECK(empty(split.watch.today()));
  split.run(kNight, 0.25f, 1);
  CHECK(split.watch.today().seenSec == 40 && split.watch.today().useSec == 40);
  CHECK(near(split.watch.today().useWattSec, 12.8 * 0.25 * 40.0, 1e-4));
  CHECK(near(reportedUse(split.watch.today()), 0.0, 1e-9));  // 128 watt-seconds: 0.04 Wh
  // Parts of a second are carried to the next poll, for the use as for the time: 1430 polls
  // 60.4 s apart cover 86372 s (the watt-seconds to within what 1430 sums of floats lose, 3 of
  // 221112). And after a report 0.7 s after a poll that left half a second over, the next poll's
  // 62 seconds are 61 in the new day, in both.
  UseRig parts;
  parts.poll(kNight, 0.2f);
  for (int i = 0; i < 1430; ++i) {
    parts.after(60400UL, kNight, 0.2f);
  }
  CHECK(parts.watch.today().seenSec == 86372 && parts.watch.today().useSec == 86372);
  CHECK(near(parts.watch.today().useWattSec, 12.8 * 0.2 * 86372.0, 5.0));
  UseRig half;
  half.poll(kNight, 0.2f);
  half.after(61500UL, kNight, 0.2f);
  CHECK(half.watch.today().useSec == 61);
  half.watch.finishDay(half.nowMs + 700UL);
  half.after(61500UL, kNight, 0.2f);
  CHECK(half.watch.today().seenSec == 61 && half.watch.today().useSec == 61);
  CHECK(near(half.watch.today().useWattSec, 12.8 * 0.2 * 61.0, 1e-3));

  // A current that the poll did not take is no reading: the poll's time counts, without use, and
  // the day goes out without its use, also when the polls after it read one. So is one below
  // zero, and an infinite one. At the first poll after a start, which stands for no time, it
  // takes nothing from the day.
  const float kNone[] = {NAN, -0.01f, -INFINITY, INFINITY};
  for (size_t i = 0; i < sizeof(kNone) / sizeof(kNone[0]); ++i) {
    UseRig none;
    none.poll(kNight, 0.2f);
    none.run(kNight, 0.2f, 2);
    none.run(kNight, kNone[i], 1);
    CHECK(none.watch.today().seenSec == 180 && none.watch.today().useSec == 120);
    CHECK(near(none.watch.today().useWattSec, 12.8 * 0.2 * 120.0, 1e-3));
    none.run(kNight, 0.2f, 1);
    CHECK(none.watch.today().seenSec == 240 && none.watch.today().useSec == 180);
    CHECK(reportedUse(none.watch.today()) < 0.0);
    UseRig first;
    first.poll(kNight, kNone[i]);
    first.run(kNight, 0.2f, 3);
    CHECK(first.watch.today().useSec == 180 && near(reportedUse(first.watch.today()), 0.1, 1e-9));
  }
  // 0 A is a reading: nothing on the LOAD output, or the output switched off. The day tells of
  // 0 Wh, which is not the same as telling of none.
  UseRig zero;
  zero.poll(kNight, 0.0f);
  zero.run(kNight, 0.0f, 60);
  CHECK(zero.watch.today().useSec == 3600 && zero.watch.today().useWattSec == 0.0f);
  CHECK(reportedUse(zero.watch.today()) == 0.0);
  // A battery voltage that is not above zero gives no power: the seconds had a reading, of 0 W.
  UseRig flat;
  flat.poll(sampleOf(0.0f, 0.0f, 0.0f), 0.5f);
  flat.after(kMinuteMs, sampleOf(0.0f, 0.0f, 0.0f), 0.5f);
  flat.after(kMinuteMs, sampleOf(-12.8f, 0.0f, 0.0f), 0.5f);
  CHECK(flat.watch.today().seenSec == 120 && flat.watch.today().useSec == 120);
  CHECK(flat.watch.today().useWattSec == 0.0f);
  // A power beyond what may be (WATTS_MAX) counts as that much, also one whose product of the
  // voltage and the current is no number that a float holds; one under it counts as it is.
  UseRig wild;
  wild.poll(kNight, 1.0e6f);
  wild.after(kMinuteMs, kNight, 1.0e6f);
  CHECK(wild.watch.today().useWattSec == WATTS_MAX * 60.0f);
  wild.after(kMinuteMs, kNight, 3.0e38f);
  CHECK(wild.watch.today().useWattSec == WATTS_MAX * 120.0f);
  UseRig edge;
  edge.poll(kNight, 0.0f);
  edge.after(1000UL, kNight, 1562.4f);  // 19998.72 W
  CHECK(near(edge.watch.today().useWattSec, 12.8 * 1562.4, 0.01));
  edge.after(1000UL, kNight, 1562.6f);  // 20001.28 W
  CHECK(near(edge.watch.today().useWattSec, 12.8 * 1562.4 + 20000.0, 0.01));
  // A poll that is passed over adds no use, whatever its LOAD current: one without the battery's
  // voltage, and one with neither the panel's voltage nor the charge current. The poll after
  // them stands for the time since the poll before them, with its own current.
  UseRig passed;
  passed.poll(kNight, 0.2f);
  passed.run(kNight, 0.2f, 1);
  passed.after(kMinuteMs, sampleOf(NAN, 18.0f, 1.0f), 5.0f);
  passed.after(kMinuteMs, sampleOf(12.8f, NAN, NAN), 5.0f);
  CHECK(passed.watch.today().seenSec == 60 && passed.watch.today().useSec == 60);
  CHECK(near(passed.watch.today().useWattSec, 12.8 * 0.2 * 60.0, 1e-3));
  passed.after(kMinuteMs, kNight, 0.3f);
  CHECK(passed.watch.today().seenSec == 240 && passed.watch.today().useSec == 240);
  CHECK(near(passed.watch.today().useWattSec, 12.8 * 0.2 * 60.0 + 12.8 * 0.3 * 180.0, 0.01));
  // The seconds of the use do not wrap, as the day's time does not (testCountersDoNotWrap()).
  State full;
  memset(&full, 0, sizeof(full));
  full.day.seenSec = 0xFFFFFFF0UL;
  full.day.useSec = 0xFFFFFFF0UL;
  full.day.useWattSec = 1.0e9f;
  UseRig capped;
  capped.watch.restore(full);
  capped.poll(kNight, 0.1f);
  capped.run(kNight, 0.1f, 2);
  CHECK(capped.watch.today().seenSec == 0xFFFFFFFFUL && capped.watch.today().useSec == 0xFFFFFFFFUL);
  CHECK(reportedUse(capped.watch.today()) > 0.0);

  // A day with any use in it is not empty (empty()), though the watch makes none without time.
  Day day;
  memset(&day, 0, sizeof(day));
  CHECK(empty(day));
  day.useSec = 1;
  CHECK(!empty(day));
  day.useSec = 0;
  day.useWattSec = 0.5f;
  CHECK(!empty(day));
  day.useWattSec = 0.0f;
  CHECK(empty(day));
}

static void testUseKey() {
  // The field's TankAlarm on LOAD, about 1.2 W: the use comes after the best power, in Wh to
  // tenths, and before the hours without steady sun.
  Day day;
  memset(&day, 0, sizeof(day));
  day.seenSec = 86220;  // 1437 minutes
  day.sunSec = 36749;
  day.panelMaxV = 19.2449f;
  day.bestW = 54.86f;
  day.useSec = 86220;
  day.useWattSec = 103464.0f;  // 28.74 Wh
  JsonDocument doc;
  writeDay(day, false, 0, doc["panel"].to<JsonObject>());
  char text[160];
  serializeJson(doc, text, sizeof(text));
  CHECK_TEXT(text, "{\"panel\":{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9,\"use\":28.7}}");
  JsonDocument alarmDoc;
  writeDay(day, true, 26 * kHourSec, alarmDoc.to<JsonObject>());
  serializeJson(alarmDoc, text, sizeof(text));
  CHECK_TEXT(text, "{\"seen\":1437,\"sun\":612,\"vMax\":19.2,\"wMax\":54.9,\"use\":28.7,\"dark\":26}");

  // Tenths of a watt-hour, the half up: 105300 watt-seconds are 29.25 Wh, which is 29.3, and a
  // watt-second less is 29.2.
  struct Rounding {
    float wattSec;
    double wattHours;
  };
  const Rounding kRounding[] = {
      {105300.0f, 29.3}, {105299.0f, 29.2}, {0.0f, 0.0}, {179.0f, 0.0}, {181.0f, 0.1}, {360.0f, 0.1},
  };
  for (size_t i = 0; i < sizeof(kRounding) / sizeof(kRounding[0]); ++i) {
    day.useWattSec = kRounding[i].wattSec;
    CHECK(near(reportedUse(day), kRounding[i].wattHours, 1e-9));
  }

  // Left out unless polls covered some of the day and every second of it had a reading: one
  // second short, none at all, and more seconds than the day's time, which cannot be.
  day.useWattSec = 103464.0f;
  day.useSec = 86219;
  CHECK(reportedUse(day) < 0.0);
  day.useSec = 0;
  CHECK(reportedUse(day) < 0.0);
  day.useSec = 86221;
  CHECK(reportedUse(day) < 0.0);
  day.useSec = 86220;
  CHECK(near(reportedUse(day), 28.7, 1e-9));
  // A day that polls did not cover has nothing to take a use per 24 hours of, also with the
  // readings of a poll that stood for no time in it.
  Day none;
  memset(&none, 0, sizeof(none));
  CHECK(reportedUse(none) < 0.0);
  none.panelMaxV = 18.5f;
  none.bestW = 32.6f;
  CHECK(reportedUse(none) < 0.0);
  // A second is time: its use is told, however small (its minutes are 0).
  Day second;
  memset(&second, 0, sizeof(second));
  second.seenSec = 1;
  second.useSec = 1;
  second.useWattSec = 1000.0f;
  JsonDocument secondDoc;
  writeDay(second, false, 0, secondDoc.to<JsonObject>());
  serializeJson(secondDoc, text, sizeof(text));
  CHECK_TEXT(text, "{\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"use\":0.3}");

  // A use beyond 24 hours at WATTS_MAX is told as that much (WATT_HOURS_MAX), as the profile's
  // energy is; one under it as it is.
  Day big = day;
  big.seenSec = 0xFFFFFFFFUL;
  big.useSec = 0xFFFFFFFFUL;
  big.useWattSec = 2.0e9f;  // 555,555.6 Wh
  CHECK(near(reportedUse(big), 480000.0, 1e-9));
  big.useWattSec = 479999.9f * 3600.0f;
  CHECK(near(reportedUse(big), 479999.9, 1e-6));
  big.useWattSec = 1.0e38f;
  CHECK(near(reportedUse(big), 480000.0, 1e-9));
}

static void testUseFlashCopy() {
  // An hour and a half of polls with 0.1 A out of LOAD at 12.8 V: 6912 watt-seconds. The copy
  // has them whole, with their seconds, after the day's other figures.
  UseRig rig;
  rig.poll(kNight, 0.1f);
  rig.run(kNight, 0.1f, 90);
  char text[STATE_JSON_MAX + 1];
  stateText(rig.watch, text, sizeof(text));
  CHECK_TEXT(text, "{\"ver\":1,\"seen\":5400,\"sun\":0,\"vMax\":0,\"wMax\":0.38,\"use\":6912,\"useS\":5400,"
                   "\"dark\":5400,\"al\":0,\"rep\":0,\"dV\":0,\"dSun\":0}");
  Watch read;
  CHECK(readStateText(text, &read));
  CHECK(sameState(read.state(), rig.watch.state()));
  CHECK(read.today().useSec == 5400 && read.today().useWattSec == 6912.0f);
  // After the restart the day goes on with its use: the first poll stands for no time, and the
  // polls after it add to both. The time since the copy is lost from the time and the use alike,
  // so the day still tells of its use.
  read.addPoll(77000UL, kNight, 0, 0.1f);
  CHECK(read.today().seenSec == 5400 && read.today().useSec == 5400);
  read.addPoll(137000UL, kNight, 0, 0.1f);
  CHECK(read.today().seenSec == 5460 && read.today().useSec == 5460);
  CHECK(near(reportedUse(read.today()), 1.9, 1e-9));

  // A day without a reading has neither key: a client that reads no LOAD current writes the copy
  // that it wrote before.
  Rig plain;
  plain.start(kNight);
  plain.run(kNight, 30);
  JsonDocument plainDoc;
  writeState(plain.watch, plainDoc.to<JsonObject>());
  CHECK(plainDoc["use"].isNull() && plainDoc["useS"].isNull());
  // A day some seconds of which had none keeps the seconds that had one.
  UseRig part;
  part.poll(kNight, 0.1f);
  part.run(kNight, NAN, 1);
  part.run(kNight, 0.1f, 2);
  JsonDocument partDoc;
  writeState(part.watch, partDoc.to<JsonObject>());
  CHECK(partDoc["seen"].as<uint32_t>() == 180 && partDoc["useS"].as<uint32_t>() == 120);
  CHECK(partDoc["use"].as<uint32_t>() == 154);  // 153.6
  Watch partRead;
  CHECK(readState(partDoc.as<JsonObjectConst>(), &partRead));
  CHECK(partRead.today().useSec == 120 && partRead.today().useWattSec == 154.0f);
  CHECK(reportedUse(partRead.today()) < 0.0);
  // A day whose readings were all of 0 A has both, with a use of 0: its seconds had a reading,
  // and after a restart the day still tells of its use, 0 Wh.
  UseRig idle;
  idle.poll(kNight, 0.0f);
  idle.run(kNight, 0.0f, 3);
  JsonDocument idleDoc;
  writeState(idle.watch, idleDoc.to<JsonObject>());
  CHECK(idleDoc["use"].is<uint32_t>() && idleDoc["use"].as<uint32_t>() == 0);
  CHECK(idleDoc["useS"].as<uint32_t>() == 180);
  Watch idleRead;
  CHECK(readState(idleDoc.as<JsonObjectConst>(), &idleRead));
  CHECK(idleRead.today().useSec == 180 && near(reportedUse(idleRead.today()), 0.0, 1e-9));

  // Whole watt-seconds, the half up, and a part of one under the half is none. A use beyond what
  // 32 bits hold is kept as the most they hold. (The seconds are many here, so that WATTS_MAX for
  // each of them is out of the way.)
  struct Whole {
    float wattSec;
    uint32_t kept;
  };
  const Whole kWhole[] = {
      {1000.5f, 1001UL},         {1000.49f, 1000UL},       {0.6f, 1UL},
      {0.4f, 0UL},               {8388609.0f, 8388609UL},  {3.9e9f, 3900000000UL},
      {4.0e9f, 4294967295UL},    {3.0e38f, 4294967295UL},
  };
  for (size_t i = 0; i < sizeof(kWhole) / sizeof(kWhole[0]); ++i) {
    State s;
    memset(&s, 0, sizeof(s));
    s.day.seenSec = 0xFFFFFFFFUL;
    s.day.useSec = 0xFFFFFFFFUL;
    s.day.useWattSec = kWhole[i].wattSec;
    Watch watch;
    watch.restore(s);
    JsonDocument doc;
    writeState(watch, doc.to<JsonObject>());
    CHECK(doc["use"].is<uint32_t>() && doc["use"].as<uint32_t>() == kWhole[i].kept);
    Watch back;
    CHECK(readState(doc.as<JsonObjectConst>(), &back));
    CHECK(back.today().useWattSec == (float)kWhole[i].kept);
  }
  // No more than WATTS_MAX for each second, which a sum of floats at that power passes by a
  // little: polls 59 s apart at WATTS_MAX pass it within some hundreds of polls. The copy has
  // the most, and reads back.
  UseRig most;
  most.poll(kNight, 1.0e6f);
  int polls = 0;
  while (polls < 2000 && !((double)most.watch.today().useWattSec > 20000.0 * most.watch.today().useSec)) {
    most.after(59000UL, kNight, 1.0e6f);
    ++polls;
  }
  CHECK(polls < 2000);
  JsonDocument mostDoc;
  writeState(most.watch, mostDoc.to<JsonObject>());
  CHECK(mostDoc["use"].as<uint32_t>() == 20000UL * most.watch.today().useSec);
  Watch mostRead;
  CHECK(readState(mostDoc.as<JsonObjectConst>(), &mostRead));
  CHECK(mostRead.today().useWattSec == 20000.0f * (float)most.watch.today().useSec);
  // The most is of the seconds that had a reading, not of the day's time: here 100 of 1000, with
  // a use a little over WATTS_MAX for each of the 100.
  State over;
  memset(&over, 0, sizeof(over));
  over.day.seenSec = 1000;
  over.day.useSec = 100;
  over.day.useWattSec = 2000100.0f;
  Watch overWatch;
  overWatch.restore(over);
  JsonDocument overDoc;
  writeState(overWatch, overDoc.to<JsonObject>());
  CHECK(overDoc["use"].as<uint32_t>() == 2000000UL && overDoc["useS"].as<uint32_t>() == 100);
  Watch overRead;
  CHECK(readState(overDoc.as<JsonObjectConst>(), &overRead));
  CHECK(overRead.today().useSec == 100 && overRead.today().useWattSec == 2000000.0f);

  // A copy of the version before the use has neither key. It reads, with no use, and the day it
  // holds goes out without its use: its seconds had no reading.
  JsonDocument older;
  CHECK(deserializeJson(older, text) == DeserializationError::Ok);
  older.remove("use");
  older.remove("useS");
  Watch old;
  CHECK(readState(older.as<JsonObjectConst>(), &old));
  CHECK(old.today().seenSec == 5400 && old.today().useSec == 0 && old.today().useWattSec == 0.0f);
  old.addPoll(77000UL, kNight, 0, 0.1f);
  old.addPoll(137000UL, kNight, 0, 0.1f);
  CHECK(old.today().seenSec == 5460 && old.today().useSec == 60);
  CHECK(reportedUse(old.today()) < 0.0);
  // The day after it does.
  old.finishDay(137000UL);
  old.addPoll(197000UL, kNight, 0, 0.1f);
  CHECK(old.today().useSec == 60 && near(reportedUse(old.today()), 0.0, 1e-9));
  // So does the day of a copy of the version before that holds none of the day's time: the
  // copy written as the day ended.
  Watch ended;
  CHECK(readStateText("{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":3600,\"al\":0,\"rep\":0,"
                      "\"dV\":0,\"dSun\":0}",
                      &ended));
  ended.addPoll(1000UL, kNight, 0, 0.1f);
  ended.addPoll(61000UL, kNight, 0, 0.1f);
  CHECK(ended.today().seenSec == 60 && ended.today().useSec == 60 && reportedUse(ended.today()) >= 0.0);
  // Both null is as both missing, as "ev" null is.
  JsonDocument nulls;
  CHECK(deserializeJson(nulls, text) == DeserializationError::Ok);
  nulls["use"] = nullptr;
  nulls["useS"] = nullptr;
  Watch nullsRead;
  CHECK(readState(nulls.as<JsonObjectConst>(), &nullsRead));
  CHECK(nullsRead.today().seenSec == 5400 && nullsRead.today().useSec == 0);

  // What the watch cannot have written is refused, and leaves the watch as it was: one key
  // without the other, ...
  UseRig otherRig;
  otherRig.poll(kSun, 0.3f);
  otherRig.run(kSun, 0.3f, 7);
  const Watch other = otherRig.watch;
  CHECK(other.today().useSec == 420);
  CHECK(readChangedState(text, "seen", -1, "5400", other));  // as it is: read
  CHECK(!readChangedState(text, "use", -1, nullptr, other));
  CHECK(!readChangedState(text, "useS", -1, nullptr, other));
  // ... a value that is not a whole number of 32 bits, ...
  const char *const kUseKeys[] = {"use", "useS"};
  const char *const kNotWhole[] = {"-1", "1.5", "\"6912\"", "4294967296", "true", "null", "[6912]", "{}"};
  for (size_t k = 0; k < 2; ++k) {
    for (size_t i = 0; i < sizeof(kNotWhole) / sizeof(kNotWhole[0]); ++i) {
      const bool taken = readChangedState(text, kUseKeys[k], -1, kNotWhole[i], other);
      CHECK(!taken);
      if (taken) {
        printf("  taken: %s = %s\n", kUseKeys[k], kNotWhole[i]);
      }
    }
  }
  // ... more seconds than the day's time, ...
  CHECK(readChangedState(text, "useS", -1, "5400", other));
  CHECK(!readChangedState(text, "useS", -1, "5401", other));
  // ... and more than WATTS_MAX for each of its seconds: 20 kW for 5400 s. A use of 0 is a
  // reading of nothing on LOAD.
  CHECK(readChangedState(text, "use", -1, "108000000", other));
  CHECK(!readChangedState(text, "use", -1, "108000001", other));
  CHECK(readChangedState(text, "use", -1, "0", other));
  CHECK(readChangedState(text, "useS", -1, "1", other));
  CHECK(!readChangedState(text, "useS", -1, "0", other));  // 6912 watt-seconds in no time
  // The most for the seconds is reckoned in 64 bits: 20 kW for 214748 s is 4,294,960,000
  // watt-seconds, which 32 bits hold, and for 214749 s more than they hold, so that every use
  // of 32 bits is within it.
  struct Wide {
    uint32_t useSec;
    uint32_t wattSec;
    bool taken;
  };
  const Wide kWide[] = {
      {214748UL, 4294960000UL, true},        {214748UL, 4294960001UL, false},
      {214749UL, 4294967295UL, true},        {0xFFFFFFFFUL, 4294967295UL, true},
  };
  for (size_t i = 0; i < sizeof(kWide) / sizeof(kWide[0]); ++i) {
    JsonDocument wide;
    CHECK(deserializeJson(wide, text) == DeserializationError::Ok);
    wide["seen"] = 4294967295UL;
    wide["useS"] = kWide[i].useSec;
    wide["use"] = kWide[i].wattSec;
    Watch watch = other;
    CHECK(readState(wide.as<JsonObjectConst>(), &watch) == kWide[i].taken);
    if (kWide[i].taken) {
      CHECK(watch.today().useSec == kWide[i].useSec && watch.today().useWattSec == (float)kWide[i].wattSec);
    } else {
      CHECK(sameState(watch.state(), other.state()));
    }
  }
}

static void testUseSizes() {
  // The use adds 8 bytes to the day, and so to the watch's state and to the watch. The same on
  // the Opta, as none of these has a member of more than 4 bytes.
  CHECK(sizeof(Day) == 24);
  CHECK(sizeof(State) == 468);
  CHECK(sizeof(Watch) == 496);
  // A usual flash copy, of a client that has run a day with its clock set and 1.2 W on LOAD,
  // takes 26 characters more than without the use (testStateSizes()): 730.
  Watch watch;
  uint32_t nowMs = 5000UL;
  uint32_t epoch = kMidnight;
  watch.addPoll(nowMs, kNight, epoch, 1.2f / kNight.batteryVolts);
  for (uint32_t minute = 0; minute < 1450; ++minute) {
    nowMs += kMinuteMs;
    epoch += 60;
    const Sample s = healthyDay(minute % 1440);
    watch.addPoll(nowMs, s, epoch, 1.2f / s.batteryVolts);
  }
  JsonDocument usual;
  writeState(watch, usual.to<JsonObject>());
  CHECK(measureJson(usual) == 730);
  CHECK(usual["use"].as<uint32_t>() == 104400 && usual["useS"].as<uint32_t>() == 87000);
  // The longest copy takes 1423 (testStateSizes()). STATE_JSON_MAX holds it with the zero that
  // ends it, rounded up to 64 as it was before the use (1408 for 1388).
  CHECK(STATE_JSON_MAX == (1423 + 1 + 63) / 64 * 64);

  // The version before the use reads no more than 256 characters of the copy (its
  // STATE_JSON_MAX), so it reads no copy that holds half hours. The shortest, of a watch whose
  // clock is set, after its first poll, which read no charge current, takes 399: every figure 0,
  // and the hand's 6 digits (7 from 15 January 2027 on). Cut to 256 characters it is no copy.
  Watch first;
  first.addPoll(5000UL, sampleOf(12.8f, 0.0f, 0.0f), kMidnight);
  JsonDocument firstDoc;
  writeState(first, firstDoc.to<JsonObject>());
  char shortest[STATE_JSON_MAX + 1];
  CHECK(serializeJson(firstDoc, shortest, sizeof(shortest)) == 399);
  CHECK(strstr(shortest, "{\"ver\":1,\"seen\":0,\"sun\":0,\"vMax\":0,\"wMax\":0,\"dark\":0,\"al\":0,\"rep\":0,\"dV\":0,"
                         "\"dSun\":0,\"hand\":997824,\"sl\":[0,0,0,") == shortest);
  shortest[256] = '\0';
  Watch cut;
  CHECK(!readStateText(shortest, &cut));
  // A copy without half hours, written before the clock was ever set, it reads when it is no
  // longer than that, and passes over the use there. With the use and an alarm still owed such a
  // copy is far shorter: 169 characters after 40 hours without sun at 0.1 A on LOAD, and 194 with
  // the sun's return owed instead, with the readings of the poll that brought it back.
  Watch noClock;
  uint32_t ms = 5000UL;
  noClock.addPoll(ms, kNight, 0, 0.1f);
  for (uint32_t minute = 0; minute < 40 * 60; ++minute) {
    ms += kMinuteMs;
    noClock.addPoll(ms, kDead, 0, 0.1f);
  }
  CHECK(noClock.alert() && noClock.owed().event == EVENT_DARK && noClock.slots().hand == 0);
  JsonDocument darkDoc;
  writeState(noClock, darkDoc.to<JsonObject>());
  CHECK(measureJson(darkDoc) == 169 && measureJson(darkDoc) <= 256);
  CHECK(darkDoc["useS"].as<uint32_t>() == 144000 && darkDoc["ev"].as<int>() == EVENT_DARK && darkDoc["hand"].isNull());
  noClock.said();
  for (uint32_t minute = 0; minute < 30; ++minute) {
    ms += kMinuteMs;
    noClock.addPoll(ms, kSun, 0, 0.1f);
  }
  CHECK(!noClock.alert() && noClock.owed().event == EVENT_BACK);
  JsonDocument backDoc;
  writeState(noClock, backDoc.to<JsonObject>());
  CHECK(measureJson(backDoc) == 194 && measureJson(backDoc) <= 256);
  CHECK(backDoc["use"].is<uint32_t>() && backDoc["ev"].as<int>() == EVENT_BACK && backDoc["evI"].is<float>());
}

// By chance: two watches are given the same polls, at odd times, with gaps, stops, another
// spacing of the polls, daily reports between polls and restarts from the flash copy, the one
// with the LOAD current of each poll (in half the rounds now and then none: not a number, below
// zero, or infinite) and the other without. They keep the same in all but the day's use: the
// same events, time without steady sun and half hours (half the rounds have a clock), and the
// same day besides. The use follows the day's time: each poll adds to useSec the seconds that it
// adds to seenSec when it read the current, and none when it did not, and to useWattSec its
// power for those seconds. The report tells of the use for each day every second of which had a
// reading, and for no other. Some restarts read a copy without the use, as a version before it
// wrote them.
static void testUseWalk() {
  uint32_t seed = 20261208UL;
  unsigned reports = 0;
  unsigned told = 0;
  unsigned olderCopies = 0;
  unsigned noTime = 0;
  unsigned noReading = 0;
  for (int round = 0; round < 40; ++round) {
    seed = seed * 1664525UL + 1013904223UL;
    const bool clock = round % 2 == 0;
    const bool lacking = round % 4 >= 2;
    Watch with;
    Watch without;
    uint32_t nowMs = (seed >> 8) % 100000UL * 1000UL;
    uint64_t clockMs = 0;  // since kMidnight
    double account = 0.0;  // the day's use as the walk sums it, watt-seconds
    bool whole = true;     // every second of the day so far had a reading
    for (int step = 0; step < 4000; ++step) {
      seed = seed * 1664525UL + 1013904223UL;
      const uint32_t chance = (seed >> 8) % 1000;
      if (chance < 5) {
        // A daily report, before the next poll or not.
        seed = seed * 1664525UL + 1013904223UL;
        const uint32_t reportMs = nowMs + (seed >> 8) % 70000UL;
        const Day d = with.finishDay(reportMs);
        const Day d0 = without.finishDay(reportMs);
        CHECK(d.seenSec == d0.seenSec && d.sunSec == d0.sunSec && d0.useSec == 0);
        CHECK((d.useSec == d.seenSec) == whole);
        const double use = reportedUse(d);
        CHECK((use >= 0.0) == (whole && d.seenSec > 0));
        if (use >= 0.0) {
          CHECK(fabs(use - account / 3600.0) <= 0.051 + 3e-4 * account / 3600.0);
          ++told;
        }
        // The rest of the day's figures are those of the watch without the use.
        JsonDocument a;
        JsonDocument b;
        writeDay(d, true, 3 * kHourSec, a.to<JsonObject>());
        writeDay(d0, true, 3 * kHourSec, b.to<JsonObject>());
        a.remove("use");
        char ta[160];
        char tb[160];
        serializeJson(a, ta, sizeof(ta));
        serializeJson(b, tb, sizeof(tb));
        CHECK_TEXT(ta, tb);
        account = 0.0;
        whole = true;
        ++reports;
        continue;
      }
      if (chance < 9) {
        // A restart: each watch from its flash copy, the one with the use at times from a copy
        // without it.
        char text[STATE_JSON_MAX + 1];
        stateText(with, text, sizeof(text));
        JsonDocument doc;
        CHECK(deserializeJson(doc, text) == DeserializationError::Ok);
        const bool older = (seed >> 4) % 3 == 0;
        if (older) {
          doc.remove("use");
          doc.remove("useS");
        }
        Watch read;
        CHECK(readState(doc.as<JsonObjectConst>(), &read));
        char text0[STATE_JSON_MAX + 1];
        stateText(without, text0, sizeof(text0));
        Watch read0;
        CHECK(readStateText(text0, &read0));
        if (older) {
          CHECK(read.today().useSec == 0 && read.today().useWattSec == 0.0f);
          whole = read.today().seenSec == 0;
          account = 0.0;
          ++olderCopies;
        } else {
          CHECK(read.today().useSec == with.today().useSec);
          const double kept = with.today().useWattSec;
          CHECK(fabs((double)read.today().useWattSec - kept) <= 0.5 + 6e-8 * kept);
          account = read.today().useWattSec;
        }
        with = read;
        without = read0;
        continue;
      }
      if (chance < 12) {
        with.pollsStopped();
        without.pollsStopped();
        continue;
      }
      if (chance < 14) {
        // Another spacing of the polls, which the client says with a stop.
        seed = seed * 1664525UL + 1013904223UL;
        const uint32_t interval = 60000UL + (seed >> 8) % 3600000UL;
        with.setPollInterval(interval);
        without.setPollInterval(interval);
        with.pollsStopped();
        without.pollsStopped();
        continue;
      }
      // A poll: most a minute apart and a little, some under a second or a few seconds apart, and
      // some after a gap.
      seed = seed * 1664525UL + 1013904223UL;
      const uint32_t spacing = (seed >> 8) % 100;
      uint32_t stepMs;
      if (spacing < 3) {
        stepMs = 1000000UL + (seed >> 4) % 20000000UL;
      } else if (spacing < 8) {
        stepMs = (seed >> 4) % 5000UL;
      } else {
        stepMs = 58000UL + (seed >> 4) % 5000UL;
      }
      nowMs += stepMs;
      clockMs += stepMs;
      seed = seed * 1664525UL + 1013904223UL;
      const uint32_t kind = (seed >> 8) % 100;
      Sample s;
      if (kind < 40) {
        s = kNight;
      } else if (kind < 75) {
        s = kSun;
      } else if (kind < 88) {
        s = kDead;
      } else if (kind < 92) {
        s = sampleOf(13.4f, NAN, 2.0f);
      } else if (kind < 95) {
        s = sampleOf(12.9f, 17.0f, NAN);
      } else if (kind < 97) {
        s = sampleOf(NAN, 18.0f, 1.0f);  // passed over
      } else if (kind < 99) {
        s = sampleOf(12.8f, NAN, NAN);  // passed over
      } else {
        s = sampleOf(-1.0f, 0.0f, 0.0f);
      }
      seed = seed * 1664525UL + 1013904223UL;
      const uint32_t which = lacking ? (seed >> 8) % 100 : (seed >> 8) % 82;
      float amps;
      if (which < 77) {
        amps = 0.05f + (float)((seed >> 4) % 2000U) / 1000.0f;
      } else if (which < 80) {
        amps = 0.0f;
      } else if (which < 82) {
        amps = 1.0e6f;
      } else if (which < 90) {
        amps = NAN;
      } else if (which < 95) {
        amps = -0.02f;
      } else {
        amps = INFINITY;
      }
      const uint32_t epoch = clock ? kMidnight + (uint32_t)(clockMs / 1000U) : 0;
      const Day before = with.today();
      const Change change = with.addPoll(nowMs, s, epoch, amps);
      const Change change0 = without.addPoll(nowMs, s, epoch);
      CHECK(sameChange(change, change0));
      const Day &after = with.today();
      const uint32_t seen = after.seenSec - before.seenSec;
      const bool counted = isfinite(s.batteryVolts) && (isfinite(s.panelVolts) || isfinite(s.chargeAmps));
      const bool reading = counted && isfinite(amps) && amps >= 0.0f;
      CHECK(after.useSec - before.useSec == (reading ? seen : 0U));
      float watts = 0.0f;
      if (reading && s.batteryVolts > 0.0f) {
        watts = s.batteryVolts * amps;
        if (watts > WATTS_MAX) watts = WATTS_MAX;
      }
      const float added = watts * (float)seen;
      CHECK(fabs(((double)after.useWattSec - before.useWattSec) - added) <= 1.2e-7 * after.useWattSec);
      account += added;
      if (!reading && seen > 0) {
        whole = false;
        ++noReading;
      }
      if (counted && seen == 0) {
        ++noTime;
      }
      // Besides the use, the two watches are the same.
      State a = with.state();
      a.day.useSec = 0;
      a.day.useWattSec = 0.0f;
      CHECK(sameState(a, without.state()));
    }
  }
  printf("  (the walk of the use: %u reports, %u of them with the use, %u restarts from a copy without it, %u "
         "polls that stood for no time, %u that stood for time without a reading)\n",
         reports, told, olderCopies, noTime, noReading);
  CHECK(reports > 400 && told > 100 && olderCopies > 50 && noTime > 2000 && noReading > 5000);
}
