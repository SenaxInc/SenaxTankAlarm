// Host tests for which of the days held the server reads (daysRead()), and for how long "too
// small" is held (Reading::fullDays, fillShown()), in TankAlarm_PanelDay.h.
//
// Included by panel_day_test.cpp after battery_server.inc, whose helpers it uses (emptyPanel(),
// settingsOf(), useDay(), addWith(), widestBatteryPanel(), verdictText()) with the suite's own:
// markOf(), profileDay(), addProfileDay(), dayEnd(), makeProfile(), crowdedPanel(), ProfileSite,
// plainAscii(), samePanel(), statusText(), the profiles (kHillProfile, kTableProfile,
// kNotchProfile, kThreeDips) and kLongestSite.

// ---------------------------------------------------------------------------------------------
// Days whose profiles carry the same sun
// ---------------------------------------------------------------------------------------------

// A day of `prof` that ended at `end`, covered for `seenMin` with `sunMin` of sun.
static DayMark profileAt(uint32_t end, const char *prof, uint16_t peakWTenths, uint16_t wattHours, uint16_t seenMin,
                         uint16_t sunMin) {
  DayMark m = markOf(end, seenMin, sunMin);
  CHECK(setProfile(&m, prof, peakWTenths, wattHours));
  return m;
}

// Adds such a day against `label`, and gives what it changed.
static uint16_t addAt(ClientPanel &panel, uint32_t end, const char *prof, uint16_t peakWTenths, uint16_t wattHours,
                      uint16_t label, uint16_t seenMin = 1440, uint16_t sunMin = 600) {
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(profileAt(end, prof, peakWTenths, wattHours, seenMin, sunMin), 0, &changes, labelOnly(label)));
  return changes;
}

static void testDaysRead() {
  Strip strip;
  memset(&strip, 0, sizeof(strip));
  CHECK(daysRead(strip) == 0);
  // Days a day apart are all read, and a day without a profile is not.
  for (int day = 0; day < 4; ++day) {
    CHECK(strip.add(profileDay(day, kHillProfile, 555, 353)));
  }
  CHECK(strip.add(markOf(dayEnd(4), 1440, 600)));
  CHECK(daysRead(strip) == 0x0F);
  // Of two days less than 20 hours apart only the newer is read: 20 hours apart both are, a
  // second less only the newer.
  CHECK(PROFILE_APART_SEC == 20 * kHourSec);
  for (uint32_t less = 0; less < 2; ++less) {
    memset(&strip, 0, sizeof(strip));
    strip.add(profileDay(0, kHillProfile, 555, 353));
    strip.add(profileAt(dayEnd(0) + PROFILE_APART_SEC - less, kHillProfile, 555, 353, 1200, 600));
    CHECK(daysRead(strip) == (less == 0 ? 0x03U : 0x02U));
  }
  // Each day is measured from the newer one that is read: of days 10 hours apart every other one
  // is read, from the newest.
  memset(&strip, 0, sizeof(strip));
  for (uint32_t i = 0; i < 5; ++i) {
    strip.add(profileAt(dayEnd(0) + i * 10 * kHourSec, kHillProfile, 555, 353, 600, 0));
  }
  CHECK(daysRead(strip) == 0x15);
  // A day without a profile keeps no other from being read, however close.
  memset(&strip, 0, sizeof(strip));
  strip.add(profileDay(0, kHillProfile, 555, 353));
  strip.add(markOf(dayEnd(0) + kHourSec, 60, 0));
  CHECK(daysRead(strip) == 0x01);
  // All the days held, a day apart.
  memset(&strip, 0, sizeof(strip));
  for (int day = 0; day < STRIP_DAYS; ++day) {
    strip.add(profileDay(day, kHillProfile, 555, 353));
  }
  CHECK(strip.size() == STRIP_DAYS && daysRead(strip) == (1U << STRIP_DAYS) - 1U);
}

// The hour of the daily report moved earlier, from the evening to the next morning: the next
// report, ten hours after the one before, carries that one's sun again. It is not one more day of
// what that sun showed.
static void testReportHourMovedEarlier() {
  const uint32_t kLater = 10 * kHourSec;
  // Too small: four hungry days, the fourth's sun again, then the fifth day.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 555, 353, 70) == 0);
  }
  CHECK(addAt(panel, dayEnd(3) + kLater, kHillProfile, 555, 353, 70, 600, 0) == 0);
  Reading r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 4 && r.workDays == 4 && r.profiledDays == 4 && panel.verdicts == 0);
  CHECK(addAt(panel, dayEnd(4) + kLater, kHillProfile, 555, 353, 70) == CHANGE_SMALL_BEGAN);
  r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 5 && r.profiledDays == 5 && panel.owed == OWED_SMALL);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 5 days of the last week");

  // Shade: three days with the notch, the third's sun again, then the fourth day.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addProfileDay(panel, day, kNotchProfile, 555, 300, 0) == 0);
  }
  CHECK(addAt(panel, dayEnd(2) + kLater, kNotchProfile, 555, 300, 0, 600, 0) == 0);
  CHECK(shadeSlots(panel.strip, WITNESS_DAYS) == 0 && panel.verdicts == 0);
  CHECK(addAt(panel, dayEnd(3) + kLater, kNotchProfile, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  char alert[VERDICT_ALERT_TEXT_MAX];
  describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "on at least 4 of the last 4 days") != nullptr);
  // The envelope is of the days read as well: an older day that a newer one is read in place of
  // does not fill the notch in, though it has none.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addProfileDay(panel, day, kNotchProfile, 555, 300, 0) == 0);
  }
  CHECK(addAt(panel, dayEnd(3) - kLater, kHillProfile, 555, 353, 0, 840, 600) == 0);
  CHECK(addAt(panel, dayEnd(3), kNotchProfile, 555, 300, 0, 600, 600) == CHANGE_SHADE_BEGAN);
  CHECK(readDays(panel.strip, 0).profiledDays == 4 && panel.strip.size() == 5);

  // Weak: two working days at 18.1 W of a 70 W label, the second's sun again, then the third day.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 2; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 181, 111, 70) == 0);
  }
  CHECK(addAt(panel, dayEnd(1) + kLater, kHillProfile, 181, 111, 70, 600, 0) == 0);
  CHECK(readDays(panel.strip, 70).workDays == 2 && panel.verdicts == 0);
  CHECK(addAt(panel, dayEnd(2) + kLater, kHillProfile, 181, 111, 70) == CHANGE_WEAK_BEGAN);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 3 days gave 18.1 W, under half its rated 70 W");

  // A day that arrives late, which ended 12 hours before the newest: the newest has its sun.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addProfileDay(panel, day, kHillProfile, 555, 353, 70) == 0);
  }
  CHECK(addProfileDay(panel, 4, kHillProfile, 555, 353, 70) == 0);
  CHECK(addAt(panel, dayEnd(4) - 12 * kHourSec, kHillProfile, 555, 353, 70) == 0);
  CHECK(readDays(panel.strip, 70).smallDays == 4 && panel.strip.size() == 5);
}

// Every day hungry, and the report's hour moved once: still no more than 7 days of the last week.
static void testAllHungryWithAMovedReport() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  unsigned most = 0;
  for (int day = 0; day < 6; ++day) {
    addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  addAt(panel, dayEnd(5) + 10 * kHourSec, kHillProfile, 555, 353, 70, 600, 0);
  for (int day = 6; day < 14; ++day) {
    addAt(panel, dayEnd(day) + 10 * kHourSec, kHillProfile, 555, 353, 70);
    const unsigned now = readDays(panel.strip, 70).smallDays;
    most = now > most ? now : most;
  }
  CHECK(most == 7 && panel.verdicts == VERDICT_SMALL);
  char text[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 7 days of the last week");
}

// The client's solar-only mode: a report 20 hours after the one before, at 12:00 UTC, and another
// at the report's hour, 16:00, each with the profile of the 24 hours before it. One day is read
// for each day.
static void testSolarOnlyReports() {
  const uint32_t kNoon = 4 * kHourSec;  // dayEnd() is at 08:00 UTC
  const uint32_t kFour = 8 * kHourSec;
  // Shade on the fourth day with the notch, at its report of 12:00.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kNoon, kNotchProfile, 555, 300, 0, 1200, 360) == 0);
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchProfile, 555, 300, 0, 240, 240) == 0);
  }
  CHECK(readDays(panel.strip, 0).profiledDays == 3);
  CHECK(addAt(panel, dayEnd(3) + kNoon, kNotchProfile, 555, 300, 0, 1200, 360) == CHANGE_SHADE_BEGAN);
  CHECK(readDays(panel.strip, 0).profiledDays == 4);
  // Too small on the fifth hungry day.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kNoon, kHillProfile, 555, 353, 70, 1200, 360) == 0);
    CHECK(addAt(panel, dayEnd(day) + kFour, kHillProfile, 555, 353, 70, 240, 240) == 0);
  }
  CHECK(readDays(panel.strip, 70).smallDays == 4);
  CHECK(addAt(panel, dayEnd(4) + kNoon, kHillProfile, 555, 353, 70, 1200, 360) == CHANGE_SMALL_BEGAN);
}

// Two days read that ended 20 to 24 hours apart hold up to 4 hours of the same half hours: the
// newer day's first ones are the older day's last. A notch there is one day's, and is a witness
// once. The solar-only mode's report of 12:00 holds the day before's 12:00 to 16:00, which that
// day's report of 16:00 holds too; so does a report of 12:00 after the hour was moved from 16:00,
// 20 hours after the one before, a report of 15:00 after it was moved an hour earlier its 15:00
// to 16:00, and the report after one that went out 3 hours late those 3 hours.
static const char *const kNotchAt13 = "....................013456118999999887654310....";  // 13:00-14:00 UTC
static const char *const kNotchAt15 = "....................013456788919999887654310....";  // 15:00-15:30 UTC
static const char *const kNotchAt17 = "....................013456789999991187654310....";  // 17:00-18:00 UTC
// The day before's notch at 13:00, after a grey morning: the report of 13:00 holds them both.
static const char *const kGreyMorningAt13 = "....................000111118999999887654310....";
// A grey day without the notch: a quarter of the power (peak 13.9 W).
static const char *const kNoNotch = "....................013456788999999887654310....";
static void testSharedHalfHoursCountOnce() {
  const uint32_t kNoon = 4 * kHourSec;  // dayEnd() is at 08:00 UTC
  const uint32_t kOne = 5 * kHourSec;
  const uint32_t kThree = 7 * kHourSec;
  const uint32_t kFour = 8 * kHourSec;
  const uint32_t kSeven = 11 * kHourSec;
  // Solar-only: three days with the notch at 13:00, then the fourth's report of 12:00, which has
  // the third's notch again; the fourth's own comes with its report of 16:00.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kNoon, kNotchAt13, 555, 300, 0, 1200, 360) == 0);
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchAt13, 555, 300, 0, 240, 240) == 0);
  }
  CHECK(addAt(panel, dayEnd(3) + kNoon, kNotchAt13, 555, 300, 0, 1200, 360) == 0);
  CHECK(readDays(panel.strip, 0).profiledDays == 4);
  CHECK(shadeSlots(panel.strip, WITNESS_DAYS) == 0 && shadeSlots(panel.strip, 3) == (3ULL << 26));
  CHECK(panel.verdicts == 0 && panel.owed == 0);
  CHECK(addAt(panel, dayEnd(3) + kFour, kNotchAt13, 555, 300, 0, 240, 240) == CHANGE_SHADE_BEGAN);
  char alert[VERDICT_ALERT_TEXT_MAX];
  describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "shaded from 13:00 to 14:00 (UTC)") != nullptr);
  CHECK(strstr(alert, "on at least 4 of the last 4 days") != nullptr);
  // The hour moved from 16:00 to 12:00.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchAt13, 555, 300, 0) == 0);
  }
  CHECK(addAt(panel, dayEnd(3) + kNoon, kNotchAt13, 555, 300, 0, 1200, 360) == 0);
  CHECK(shadeSlots(panel.strip, WITNESS_DAYS) == 0 && panel.verdicts == 0);
  CHECK(addAt(panel, dayEnd(4) + kNoon, kNotchAt13, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  // An hour earlier, from 16:00 to 15:00, with the notch from 15:00 to 15:30.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchAt15, 555, 300, 0) == 0);
  }
  CHECK(addAt(panel, dayEnd(3) + kThree, kNotchAt15, 555, 300, 0, 1380, 600) == 0);
  CHECK(shadeSlots(panel.strip, WITNESS_DAYS) == 0 && panel.verdicts == 0);
  CHECK(addAt(panel, dayEnd(4) + kThree, kNotchAt15, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  // The third day's report went out at 19:00, 3 hours late, and the fourth's at 16:00: both hold
  // the third day's notch at 17:00. The report of the fifth day holds the fourth's.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 2; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchAt17, 555, 300, 0) == 0);
  }
  CHECK(addAt(panel, dayEnd(2) + kSeven, kNotchAt17, 555, 300, 0, 1620, 600) == 0);
  CHECK(addAt(panel, dayEnd(3) + kFour, kNotchAt17, 555, 300, 0, 1260, 600) == 0);
  CHECK(readDays(panel.strip, 0).profiledDays == 4 && panel.verdicts == 0);
  CHECK(addAt(panel, dayEnd(4) + kFour, kNotchAt17, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  // Days a day apart share none: shade on the fourth, as before.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchAt13, 555, 300, 0) == 0);
  }
  CHECK(addAt(panel, dayEnd(3) + kFour, kNotchAt13, 555, 300, 0) == CHANGE_SHADE_BEGAN);

  // Either day may be the one that shows it. The hour moved from 16:00 to 13:00, and the fourth
  // day's morning was grey: its report holds the third day's notch, after that grey morning,
  // which is no shoulder for it. The report of 16:00 that holds the same notch, with its own
  // morning before it, is the witness of it then, and the fourth day's notch, which the fifth
  // day's report holds, is the fourth witness.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchAt13, 555, 300, 0) == 0);
  }
  CHECK(addAt(panel, dayEnd(3) + kOne, kGreyMorningAt13, 555, 300, 0, 1260, 600) == 0);
  CHECK(shadeSlots(panel.strip, 3) == (3ULL << 26) && panel.verdicts == 0);
  CHECK(addAt(panel, dayEnd(4) + kOne, kNotchAt13, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  describeVerdictAlert(panel, VERDICT_SHADE, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "shaded from 13:00 to 14:00 (UTC)") != nullptr);
  CHECK(strstr(alert, "on at least 4 of the last 5 days") != nullptr);

  // While shade is said: four days with the notch, the hour moved from 16:00 to 12:00, and days
  // without it after, at a little over half the power (a lower sun, or thin haze), which give its
  // half hours lit while the envelope keeps the notch (60% and 68% of its shoulder). The fourth
  // day's notch is held twice, by its report of 16:00 and the next one of 12:00, and is one day's:
  // once the first three days have left the days held, a single day shows it, and no half hour
  // keeps shade said. The half hours kept then hold it: those days gave them under three quarters
  // of the shoulder kept (shadeSlotsLit()). A clear day without the notch ends it.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 4; ++day) {
    CHECK(addAt(panel, dayEnd(day) + kFour, kNotchAt13, 555, 300, 0) == (day == 3 ? CHANGE_SHADE_BEGAN : 0));
  }
  CHECK(addAt(panel, dayEnd(4) + kNoon, kNotchAt13, 555, 300, 0) == 0);
  uint16_t seen = 0;
  for (int day = 5; day < 16; ++day) {
    seen |= addAt(panel, dayEnd(day) + kNoon, kNoNotch, 290, 157, 0);
  }
  CHECK(seen == 0 && panel.verdicts == VERDICT_SHADE && panel.strip.size() == STRIP_DAYS);
  CHECK(shadeSlots(panel.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) == (3ULL << 26) && shadeSlots(panel.strip, 3) == 0);
  CHECK(addAt(panel, dayEnd(16) + kNoon, kNoNotch, 290, 157, 0) == 0);
  CHECK(shadeSlots(panel.strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT) == 0 && panel.verdicts == VERDICT_SHADE);
  CHECK(panel.shadeKept() == (3ULL << 26) && panel.strip.at(0).end == dayEnd(3) + kFour);
  CHECK(addAt(panel, dayEnd(17) + kNoon, kNoNotch, 555, 300, 0) == CHANGE_SHADE_ENDED);
  CHECK(panel.verdicts == 0 && panel.shadeKept() == 0);
}

// From the client's own polls: the report's hour moved from 05:00 to 06:00 UTC. The report an hour
// after the one before carries the same day's sun again, and is not a fifth day.
static void testReportHourMovedEndToEnd() {
  ProfileSite site(70, 1.0f, true, false);
  for (int day = 1; day <= 4; ++day) {
    site.day();
  }
  CHECK(site.lastChanges == 0);
  const DayMark fourth = *site.panel.strip.newest();
  for (uint32_t i = 0; i < 60; ++i) {
    site.rig.after(60, site.at(((site.rig.epoch - kMidnight) / 60U) % 1440U));
  }
  site.report();
  const DayMark moved = *site.panel.strip.newest();
  CHECK_TEXT(site.lastProfile, "..............02356789999998765320..............");
  CHECK(moved.end == fourth.end + kHourSec && moved.seenMin == 60 && moved.peakWTenths == fourth.peakWTenths &&
        moved.wattHours == fourth.wattHours);
  CHECK(site.lastChanges == 0 && readDays(site.panel.strip, 70).smallDays == 4);
  site.day();
  CHECK(site.lastChanges == CHANGE_SMALL_BEGAN && readDays(site.panel.strip, 70).smallDays == 5);
}

// The battery's margin counts the days read that were judged (SUNNY_PERCENT). A report moved
// earlier is read in place of the day whose sun it carries, and is not judged: that sun is then no
// sunny day, and is never one twice. The margin begins on the third day all the same, with two
// harvest days.
static void testMarginWithAMovedReport() {
  const Settings agm = settingsOf(0, 0, BATTERY_TYPE_AGM, 12);
  ClientPanel panel = emptyPanel();
  CHECK(addWith(panel, useDay(0, kHillProfile, 555, 99, 30), agm) == 0);
  CHECK(addWith(panel, useDay(1, kHillProfile, 555, 99, 30), agm) == 0);
  DayMark moved = useDay(1, kHillProfile, 555, 99, 12);
  moved.end += 10 * kHourSec;
  moved.seenMin = 600;
  moved.sunMin = 0;
  CHECK(addWith(panel, moved, agm) == 0);
  Reading r = readDays(panel.strip, 0);
  CHECK(r.profiledDays == 2 && r.sunnyDays == 1 && r.harvestDays == 1);
  DayMark third = useDay(2, kHillProfile, 555, 99, 30);
  third.end += 10 * kHourSec;
  CHECK(addWith(panel, third, agm) == CHANGE_MARGIN_BEGAN);
  r = readDays(panel.strip, 0);
  CHECK(r.profiledDays == 3 && r.sunnyDays == 2 && r.harvestDays == 2);
  CHECK(siteUse(panel) == 40 && marginOf(panel) == 24 && panel.verdicts == VERDICT_MARGIN);
}

// ---------------------------------------------------------------------------------------------
// Too small, held through days that show nothing of the battery
// ---------------------------------------------------------------------------------------------

// A panel said to be too small: hungry days 0 to 9, its alert sent.
static ClientPanel tooSmallPanel() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 10; ++day) {
    addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == OWED_SMALL);
  panel.told(OWED_SMALL);
  return panel;
}

static const uint16_t kSmallChanges = CHANGE_SMALL_BEGAN | CHANGE_SMALL_ENDED;

// A day without a profile against `label`, and what it changed.
static uint16_t addPlainDay(ClientPanel &panel, int day, uint16_t label) {
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(markOf(dayEnd(day), 1440, 600), 0, &changes, labelOnly(label)));
  return changes;
}

// Only the days of the two weeks up to the newest day held are read (USUAL_WINDOW_SEC, the two
// weeks of the usual sun): the strip holds STRIP_DAYS reports, which after a client was away reach
// back past them, to days that say nothing of the panel now. What was said stays held by the rules
// of judge(), on the days of the two weeks.
static void testDaysOfTheTwoWeeks() {
  // A day that ended exactly two weeks before the newest is read, and its polls count; a second
  // more, and neither.
  CHECK(USUAL_WINDOW_SEC == 14 * kDaySec);
  for (uint32_t more = 0; more < 2; ++more) {
    Strip strip{};
    DayMark old = profileAt(dayEnd(0) - more, kHillProfile, 600, 353, 1440, 600);
    old.bestWTenths = 620;
    strip.add(old);
    strip.add(profileDay(14, kHillProfile, 555, 353));
    CHECK(daysRead(strip) == (more == 0 ? 0x03U : 0x02U));
    const Reading r = readDays(strip, 70);
    CHECK(r.bestWTenths == (more == 0 ? 600 : 555) && r.polledWTenths == (more == 0 ? 620 : 549));
  }
  // The two weeks are up to the newest day held, read or not: one without a profile, too.
  Strip strip{};
  strip.add(profileDay(0, kHillProfile, 555, 353));
  strip.add(markOf(dayEnd(15), 1440, 600, 192, 200));
  CHECK(daysRead(strip) == 0);
  Reading r = readDays(strip, 70);
  CHECK(r.profiledDays == 0 && r.bestWTenths == 0 && r.polledWTenths == 200);

  // Copilot's case: eleven days at 60.0 W on a 70 W label, on which a full battery held the power
  // from mid-morning, their polls 64.0 W at the most; then a month away, then three days at
  // 18.0 W on which the battery took all the panel gave, their polls 19.0 W. The strip is full,
  // and the three days since are read: their best is under half the rated power, and they are
  // work days. The days before would hide it, set the bar of a sunny day at 54.0 W and give the
  // polls' best.
  strip = Strip{};
  for (int day = 0; day < 11; ++day) {
    DayMark m = profileDay(day, kTableProfile, 600, 300);
    m.bestWTenths = 640;
    CHECK(strip.add(m));
  }
  for (int day = 41; day < 44; ++day) {
    DayMark m = profileDay(day, kHillProfile, 180, 111);
    m.bestWTenths = 190;
    CHECK(strip.add(m));
  }
  CHECK(strip.size() == STRIP_DAYS && daysRead(strip) == 0x3800);
  r = readDays(strip, 70);
  CHECK(r.profiledDays == 3 && r.bestWTenths == 180 && r.mostWattHours == 111 && r.polledWTenths == 190);
  CHECK(r.workDays == 3 && r.below && r.weak && !r.small);
  CHECK(readDays(strip, 0).sunnyDays == 3);

  // The same day by day, after 0, 11, 12 and 30 days away: weak on the third day back once none of
  // the days before is of the two weeks (12 days away: the third day back ended 15 days after the
  // last of them), and nothing while one of them is. The days cannot tell a panel that failed while
  // the client was away from three dim days back on a healthy one, as a new client's first three
  // cannot: weak is said of those too, and a day back at WEAK_END_PERCENT of the rated power or
  // more, 40.0 W here, ends it.
  static const int kAway[] = {0, 11, 12, 30};
  for (int away : kAway) {
    ClientPanel panel;
    memset(&panel, 0, sizeof(panel));
    for (int day = 0; day < 11; ++day) {
      CHECK(addProfileDay(panel, day, kTableProfile, 600, 300, 70) == 0);
    }
    CHECK(panel.verdicts == 0);
    const int back = 11 + away;
    CHECK(addProfileDay(panel, back, kHillProfile, 180, 111, 70) == 0);
    CHECK(addProfileDay(panel, back + 1, kHillProfile, 180, 111, 70) == 0);
    const uint16_t third = addProfileDay(panel, back + 2, kHillProfile, 180, 111, 70);
    CHECK(third == (away >= 12 ? CHANGE_WEAK_BEGAN : 0));
    CHECK(panel.verdicts == (away >= 12 ? VERDICT_WEAK : 0));
    if (third != (away >= 12 ? CHANGE_WEAK_BEGAN : 0)) {
      printf("  %d days away: 0x%04X on the third day back\n", away, third);
    }
    CHECK(400U * 100U >= 70U * 10U * WEAK_END_PERCENT);
    CHECK(addProfileDay(panel, back + 3, kHillProfile, 400, 250, 70) == (away >= 12 ? CHANGE_WEAK_ENDED : 0));
    CHECK(panel.verdicts == 0);
  }

  // Weak said, then a month away. Overcast days back hold it: their best is under its line. A day
  // back without a profile (snow on the panel, say) leaves no day of the two weeks read, and holds
  // it while the polls of the two weeks stay under half the rated power, as two weeks without a
  // profile do; one at half or more ends it. The polls of the days before are not taken either:
  // theirs, 54.9 W (markOf()), would end it.
  for (int poll = 0; poll < 3; ++poll) {
    ClientPanel panel;
    memset(&panel, 0, sizeof(panel));
    for (int day = 0; day < 3; ++day) {
      addProfileDay(panel, day, kHillProfile, 181, 111, 70);
    }
    CHECK(panel.verdicts == VERDICT_WEAK);
    uint16_t changes = 0xFFFF;
    if (poll == 0) {
      changes = addProfileDay(panel, 33, kHillProfile, 100, 60, 70);
      changes |= addProfileDay(panel, 34, kHillProfile, 100, 60, 70);
      CHECK(changes == 0 && panel.verdicts == VERDICT_WEAK && readDays(panel.strip, 70).profiledDays == 2);
      continue;
    }
    CHECK(panel.addDay(markOf(dayEnd(33), 1440, 600, 192, poll == 1 ? 200 : 400), 0, &changes, labelOnly(70)));
    CHECK(changes == (poll == 1 ? 0 : CHANGE_WEAK_ENDED));
    CHECK(panel.verdicts == (poll == 1 ? VERDICT_WEAK : 0));
  }

  // Shade: three days with the dip before a month away and one after it are not four witnesses;
  // the fourth day back is.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  uint16_t seen = 0;
  for (int day = 0; day < 3; ++day) {
    seen |= addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  }
  for (int day = 33; day < 36; ++day) {
    seen |= addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  }
  CHECK(seen == 0 && panel.verdicts == 0);
  CHECK(addProfileDay(panel, 36, kNotchProfile, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  // Eleven days without the dip before a month away do not fill it in for the days since: shade
  // on the fourth day back, as for a new client.
  memset(&panel, 0, sizeof(panel));
  seen = 0;
  for (int day = 0; day < 11; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 555, 353, 0);
  }
  for (int day = 41; day < 44; ++day) {
    seen |= addProfileDay(panel, day, kNotchProfile, 555, 300, 0);
  }
  CHECK(seen == 0 && panel.verdicts == 0);
  CHECK(addProfileDay(panel, 44, kNotchProfile, 555, 300, 0) == CHANGE_SHADE_BEGAN);
  // Shade held by the half hours that last bore it out, then a month away: overcast days back
  // hold it, and a clear day back without the dip, on which the battery took all the panel gave,
  // ends it.
  panel = heldShade();
  seen = 0;
  for (int day = 48; day < 52; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 100, 60, 0);
  }
  CHECK(seen == 0 && panel.verdicts == VERDICT_SHADE && readDays(panel.strip, 0).profiledDays == 4);
  CHECK(addProfileDay(panel, 52, kHillProfile, 555, 353, 0) == CHANGE_SHADE_ENDED);

  // Too small, then a month away (a client whose battery is flat sends no report). A day back
  // without a profile holds it, as days that show nothing of the battery do, and so does a day back
  // at the panel's level, with an overcast day after it.
  panel = tooSmallPanel();
  CHECK(addPlainDay(panel, 40, 70) == 0);
  CHECK(addProfileDay(panel, 41, kHillProfile, 555, 353, 70) == 0);
  CHECK(addProfileDay(panel, 42, kHillProfile, 100, 60, 70) == 0);
  CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == 0);
  // An overcast first day back ends it: it is all the days read, and under half the rated power at
  // its best, as two weeks of heavy overcast are (judge()). The days since say it again once five
  // of the last seven show it, and its alert goes out again.
  panel = tooSmallPanel();
  CHECK(addProfileDay(panel, 40, kHillProfile, 100, 60, 70) == CHANGE_SMALL_ENDED);
  seen = 0;
  for (int day = 41; day < 45; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  CHECK(seen == 0 && panel.verdicts == 0);
  CHECK(addProfileDay(panel, 45, kHillProfile, 555, 353, 70) == CHANGE_SMALL_BEGAN && panel.owed == OWED_SMALL);
}

static void testSmallHeldThroughDaysThatSayNothing() {
  char text[ATTENTION_TEXT_MAX];
  // Five days without a report (a client whose battery is flat sends none), then the same hungry
  // days: it is held throughout, and its alert goes out once.
  ClientPanel panel = tooSmallPanel();
  CHECK(addProfileDay(panel, 15, kHillProfile, 555, 353, 70) == 0);
  Reading r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 2 && r.fullDays == 0 && panel.verdicts == VERDICT_SMALL && panel.status() == STATUS_SMALL);
  // The words say why, and not "on 2 days".
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on most days of a week, "
                   "and too few days since have shown it filling");
  CHECK(addProfileDay(panel, 16, kHillProfile, 555, 353, 70) == 0);
  CHECK(addProfileDay(panel, 17, kHillProfile, 555, 353, 70) == 0);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on 3 days of the last week");
  uint16_t seen = 0;
  for (int day = 18; day < 22; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  CHECK(seen == 0 && panel.verdicts == VERDICT_SMALL && panel.owed == 0);

  // Five overcast days: hills far under the panel's level, which show neither.
  panel = tooSmallPanel();
  seen = 0;
  for (int day = 10; day < 15; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 100, 60, 70);
  }
  r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 2 && r.fullDays == 0 && panel.verdicts == VERDICT_SMALL);
  for (int day = 15; day < 20; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  CHECK((seen & kSmallChanges) == 0 && panel.verdicts == VERDICT_SMALL && panel.owed == 0);

  // Five days without a profile (snow on the panel): the same.
  panel = tooSmallPanel();
  seen = 0;
  for (int day = 10; day < 15; ++day) {
    seen |= addPlainDay(panel, day, 70);
  }
  r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 2 && r.fullDays == 0 && panel.verdicts == VERDICT_SMALL);
  for (int day = 15; day < 20; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  CHECK((seen & kSmallChanges) == 0 && panel.verdicts == VERDICT_SMALL && panel.owed == 0);

  // Days that showed the battery filling before the hungry ones began do not end it: only those
  // of the last week count.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 5; ++day) {
    addProfileDay(panel, day, kTableProfile, 555, 353, 70);
  }
  for (int day = 5; day < 12; ++day) {
    addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  CHECK(panel.verdicts == VERDICT_SMALL);
  CHECK(addProfileDay(panel, 17, kHillProfile, 555, 353, 70) == 0);
  r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 2 && r.fullDays == 0 && panel.verdicts == VERDICT_SMALL && panel.strip.size() == 13);

  // Cloud that came and went is not the battery filling: its power came back after it.
  char cloud[SLOTS + 1];
  makeProfile(cloud, '.', 16, "036998653335775322210");
  CHECK(isShape(shapeOfText(cloud), SHAPE_WHOLE, false, false));
  panel = tooSmallPanel();
  seen = 0;
  for (int day = 10; day < 17; ++day) {
    seen |= addProfileDay(panel, day, cloud, 555, 250, 70);
  }
  r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 0 && r.fullDays == 0 && (seen & kSmallChanges) == 0 && panel.verdicts == VERDICT_SMALL);

  // Two weeks of snow on the panel while the client still reports: fourteen days without a day
  // read (no profile, or the client's own profile of a day without sun: every half hour '.', pk 0),
  // so that the strip then holds no day that is read. Days that show nothing of the battery do
  // not end it, however many: held throughout, and its alert goes out once.
  static const char *const kNoSunProfile = "................................................";
  for (int variant = 0; variant < 2; ++variant) {
    panel = tooSmallPanel();
    seen = 0;
    for (int day = 10; day < 24; ++day) {
      if (variant == 0) {
        seen |= addPlainDay(panel, day, 70);
      } else {
        seen |= addProfileDay(panel, day, kNoSunProfile, 0, 0, 70, 0);
      }
    }
    r = readDays(panel.strip, 70);
    CHECK(r.profiledDays == 0 && panel.strip.size() == STRIP_DAYS);
    CHECK((seen & kSmallChanges) == 0 && panel.verdicts == VERDICT_SMALL);
    for (int day = 24; day < 31; ++day) {
      seen |= addProfileDay(panel, day, kHillProfile, 555, 353, 70);
    }
    CHECK((seen & kSmallChanges) == 0 && panel.verdicts == VERDICT_SMALL && panel.owed == 0);
  }
  // Its alert, still owed after such a fortnight (the email could not go out), names no best of
  // the panel's: no day held gives one.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 10; ++day) {
    addProfileDay(panel, day, kHillProfile, 555, 353, 70);
  }
  for (int day = 10; day < 24; ++day) {
    addProfileDay(panel, day, kNoSunProfile, 0, 0, 70, 0);
  }
  CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == OWED_SMALL && readDays(panel.strip, 70).profiledDays == 0);
  char alert[VERDICT_ALERT_TEXT_MAX];
  describeVerdictAlert(panel, VERDICT_SMALL, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the solar panel looks too small for this site: the battery took all it gave on most days of "
                    "a week, and too few days since have shown it filling. It took everything from morning to evening, "
                    "so it did not fill. The site uses more than the panel puts back: a bigger panel or a smaller load.");
  CHECK(strstr(alert, "0.0 W") == nullptr && strstr(alert, "not the weak part") == nullptr);
  // With a day read it names the best half hour, as before: here a table day, none of the last week
  // on which the battery took all. Alone, it shows nothing of the battery: no day read gave more
  // after its best.
  CHECK(addProfileDay(panel, 24, kTableProfile, 555, 353, 70) == 0);
  r = readDays(panel.strip, 70);
  CHECK(r.profiledDays == 1 && r.smallDays == 0 && r.fullDays == 0 && panel.verdicts == VERDICT_SMALL);
  describeVerdictAlert(panel, VERDICT_SMALL, "North", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "The panel itself is not the weak part: its best half hour gave 55.5 W, against its rated "
                      "70 W.") != nullptr);

  // The one way such days end it: two weeks of days whose best is under WEAK_PERCENT of the rated
  // power (a glow through snow: 2.0 W against 70 W) are then all the days read, and that best is a
  // weak panel's, which a panel too small is not. On the thirteenth a hungry day is still held.
  // (A gap of the rules: the hungry days after them say too small again, with its email.)
  panel = tooSmallPanel();
  seen = 0;
  for (int day = 10; day < 23; ++day) {
    seen |= addProfileDay(panel, day, kHillProfile, 20, 12, 70);
  }
  CHECK(seen == 0 && panel.verdicts == VERDICT_SMALL);
  CHECK(addProfileDay(panel, 23, kHillProfile, 20, 12, 70) == (CHANGE_SMALL_ENDED | CHANGE_WEAK_BEGAN));
  r = readDays(panel.strip, 70);
  CHECK(r.below && r.bestWTenths == 20 && panel.verdicts == VERDICT_WEAK);
}

static void testSmallEndsWithTheBatteryFilling() {
  // After the days without a report, days that show the battery filling end it on the third.
  ClientPanel panel = tooSmallPanel();
  CHECK(addProfileDay(panel, 15, kTableProfile, 555, 353, 70) == 0);
  CHECK(addProfileDay(panel, 16, kTableProfile, 555, 353, 70) == 0);
  Reading r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 0 && r.fullDays == 2 && panel.verdicts == VERDICT_SMALL);
  CHECK(addProfileDay(panel, 17, kTableProfile, 555, 353, 70) == CHANGE_SMALL_ENDED);
  r = readDays(panel.strip, 70);
  CHECK(r.fullDays == 3 && panel.verdicts == 0 && panel.status() == STATUS_OK);

  // A load cut in summer: the battery fills early in the morning, while the sun is low, and holds
  // the day's best down to a quarter of what the hungry days gave. Those days show it filling all
  // the same, and it ends on the fifth, as with table days at the panel's level.
  char early[SLOTS + 1];
  makeProfile(early, '.', 16, "036998653333322222210");
  CHECK(isShape(shapeOfText(early), SHAPE_WHOLE, false, false));
  panel = tooSmallPanel();
  for (int day = 10; day < 14; ++day) {
    CHECK(addProfileDay(panel, day, early, 150, 60, 70) == 0);
  }
  r = readDays(panel.strip, 70);
  CHECK(r.smallDays == 3 && r.fullDays == 4 && panel.verdicts == VERDICT_SMALL);
  CHECK(addProfileDay(panel, 14, early, 150, 60, 70) == CHANGE_SMALL_ENDED);
  CHECK(readDays(panel.strip, 70).fullDays == 5 && panel.verdicts == 0);
}

// The envelope of a hungry day (kHillProfile at 55.5 W): at its highest 10545 (52.7 W), at 12:30
// UTC.
static void hungryEnvelope(uint32_t *envelope) {
  Strip strip;
  memset(&strip, 0, sizeof(strip));
  strip.add(profileDay(0, kHillProfile, 555, 353));
  powerEnvelope(strip, daysRead(strip), envelope);
}

// fillShown() of one day against the envelope of a hungry day.
static bool fillShownOf(const char *levels, uint16_t peakWTenths) {
  uint32_t envelope[SLOTS];
  hungryEnvelope(envelope);
  char prof[SLOTS + 1];
  makeProfile(prof, '.', 16, levels);
  DayMark m = markOf(dayEnd(1), 1440, 600);
  CHECK(setProfile(&m, prof, peakWTenths, 60));
  return fillShown(m, envelope);
}

static void testFillShown() {
  // Its best at 09:30 UTC: 95% of 15.0 W is 73% of the hungry day's 35% of 55.5 W then. At 10:00,
  // still at its best, it is 57% of the hungry day's 45%: less, while the sun is still well up.
  CHECK(FILL_PERCENT == 60 && BRIGHT_PERCENT == 30);
  CHECK(fillShownOf("036998653333322222210", 150));
  // ... and at 12.3 W it is 60%, at 12.2 W under it: an overcast morning.
  CHECK(fillShownOf("036998653333322222210", 123));
  CHECK(!fillShownOf("036998653333322222210", 122));
  // A level up again is not the sun coming back, two are.
  CHECK(fillShownOf("036998653343322222210", 150));
  CHECK(!fillShownOf("036998653353322222210", 150));
  // Without a half hour at the day's best nothing is shown.
  CHECK(!fillShownOf("036888653333322222210", 150));
  // At exactly FILL_PERCENT it is shown: 30.0 W where another day gave 50.0 W at its best, with
  // the hungry day's envelope after it (at 11:00 the day's 19.5 W are 54% of the hungry day's
  // 36.1 W).
  uint32_t envelope[SLOTS];
  hungryEnvelope(envelope);
  CHECK(envelope[25] == 19U * 555U && envelope[22] == 13U * 555U);
  envelope[19] = 19U * 500U;
  char atNine[SLOTS + 1];
  makeProfile(atNine, '.', 16, "036987653333322222210");
  DayMark exact = markOf(dayEnd(1), 1440, 600);
  CHECK(setProfile(&exact, atNine, 300, 60));
  CHECK(fillShown(exact, envelope));
  CHECK(setProfile(&exact, atNine, 299, 60));
  CHECK(!fillShown(exact, envelope));
  // Then less: under FILL_PERCENT of the envelope at a half hour after the best. At 11:30 the
  // day's 16.5 W are exactly 60% of an envelope of 27.5 W there: not less. Any more there, and
  // they are.
  CHECK(setProfile(&exact, atNine, 300, 60));
  uint32_t onlyThere[SLOTS];
  memset(onlyThere, 0, sizeof(onlyThere));
  onlyThere[19] = 19U * 500U;
  onlyThere[23] = 5500U;
  CHECK(!fillShown(exact, onlyThere));
  onlyThere[23] = 5501U;
  CHECK(fillShown(exact, onlyThere));
  // ... while the sun is still well up: the envelope there at least BRIGHT_PERCENT of its highest,
  // 30.0 W of 100.0 W. A half hour before the best does not count, however much less it gave.
  onlyThere[23] = 6000U;
  onlyThere[17] = 20000U;
  CHECK(fillShown(exact, onlyThere));
  onlyThere[17] = 20001U;
  CHECK(!fillShown(exact, onlyThere));
  // A day alone shows nothing, nor one of days that are all alike: no day gave more after its
  // best.
  Strip alike;
  memset(&alike, 0, sizeof(alike));
  alike.add(exact);
  powerEnvelope(alike, daysRead(alike), onlyThere);
  CHECK(onlyThere[19] == 19U * 300U && onlyThere[23] == 11U * 300U && onlyThere[40] == 0);
  CHECK(!fillShown(exact, onlyThere));
  DayMark same = exact;
  same.end = dayEnd(2);
  alike.add(same);
  powerEnvelope(alike, daysRead(alike), onlyThere);
  CHECK(daysRead(alike) == 3 && !fillShown(exact, onlyThere) && !fillShown(same, onlyThere));
  // The sun's time runs on around the clock: the best before midnight UTC and the power down after,
  // under what a hungry day the day before gave then.
  char across[SLOTS + 1];
  char hungry[SLOTS + 1];
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    across[slot] = '.';
    hungry[slot] = '.';
  }
  across[SLOTS] = '\0';
  hungry[SLOTS] = '\0';
  const char *const kAcross = "036998653333322222210";
  const char *const kHungryAcross = "0123456789876543210";
  for (uint8_t k = 0; kAcross[k] != '\0'; ++k) {
    across[(40 + k) % SLOTS] = kAcross[k];
  }
  for (uint8_t k = 0; kHungryAcross[k] != '\0'; ++k) {
    hungry[(40 + k) % SLOTS] = kHungryAcross[k];
  }
  Strip strip;
  memset(&strip, 0, sizeof(strip));
  DayMark before = markOf(dayEnd(0), 1440, 600);
  CHECK(setProfile(&before, hungry, 150, 60));
  strip.add(before);
  DayMark m = markOf(dayEnd(1), 1440, 600);
  CHECK(setProfile(&m, across, 150, 60));
  strip.add(m);
  CHECK(daysRead(strip) == 3);
  powerEnvelope(strip, daysRead(strip), envelope);
  CHECK(envelope[43] == 19U * 150U && envelope[0] == 17U * 150U && envelope[20] == 0);
  CHECK(fillShown(m, envelope));
  across[(40 + 13) % SLOTS] = '6';  // after midnight, the power comes back
  CHECK(setProfile(&m, across, 150, 60));
  CHECK(!fillShown(m, envelope));
}

// Days that the weather cut in two, after a week of hungry days that said too small. The profiles
// are modelled on those of the suite's own stand-ins (sim/day_sim.py): the 70 W panel on a 75 Ah
// battery at half charge under a 1.2 A load. On none of these days did the charger leave bulk: the
// battery took all the panel gave, and never came near full.
static void testSmallHeldThroughHalfOvercastDays() {
  const char *const kHungry = "..............013457899999988654210.............";          // 55.4 W, 353 Wh
  const char *const kFogUntilOne = "..............000001111111998764310.............";    // 52.5 W, 168 Wh
  const char *const kCloudAfterNoon = "..............013457899991111100000.............";  // 54.9 W, 216 Wh
  CHECK(isShape(shapeOfText(kFogUntilOne, 525), SHAPE_WHOLE, false, false));
  CHECK(isShape(shapeOfText(kCloudAfterNoon, 549), SHAPE_WHOLE, true, false));
  for (int which = 0; which < 2; ++which) {
    ClientPanel panel;
    memset(&panel, 0, sizeof(panel));
    for (int day = 0; day < 7; ++day) {
      addProfileDay(panel, day, kHungry, 554, 353, 70);
    }
    CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == OWED_SMALL);
    panel.told(OWED_SMALL);
    if (which == 0) {
      // Fog (15% of the sun) until 13:00, then sun: the day's best comes in the afternoon, where
      // it is what the hungry days gave, and the power follows theirs down from there. That is a
      // battery that took all, and no day of it shows the battery filling: too small is held, and
      // its email goes out once.
      uint16_t seen = 0;
      for (int day = 7; day < 14; ++day) {
        seen |= addProfileDay(panel, day, kFogUntilOne, 525, 168, 70);
      }
      const Reading r = readDays(panel.strip, 70);
      CHECK(r.smallDays == 0 && r.fullDays == 0);
      CHECK((seen & kSmallChanges) == 0 && panel.verdicts == VERDICT_SMALL);
      seen = 0;
      for (int day = 14; day < 21; ++day) {
        seen |= addProfileDay(panel, day, kHungry, 554, 353, 70);
      }
      CHECK((seen & kSmallChanges) == 0 && panel.verdicts == VERDICT_SMALL && panel.owed == 0);
    } else {
      // A clear morning, then heavy cloud (15% of the sun) from 12:30 to sunset: a gap of the
      // rules, held here as it is. The power alone cannot tell such a day from one on which the
      // battery filled at noon and then took only the site's small load: after its best it falls
      // far under what the hungry days gave, and the sun does not bring it back. So each reads as
      // the battery filling, and on the fifth, with no more than 2 hungry days left in the last
      // week, too small ends. The hungry days after say it again, with a second email. The
      // battery's own voltage on the day would tell the two apart.
      for (int day = 7; day < 14; ++day) {
        const uint16_t changes = addProfileDay(panel, day, kCloudAfterNoon, 549, 216, 70);
        CHECK(changes == (day == 11 ? CHANGE_SMALL_ENDED : 0));
      }
      const Reading r = readDays(panel.strip, 70);
      CHECK(r.smallDays == 0 && r.fullDays == 7 && panel.verdicts == 0);
      for (int day = 14; day < 21; ++day) {
        const uint16_t changes = addProfileDay(panel, day, kHungry, 554, 353, 70);
        CHECK((changes & kSmallChanges) == (day == 18 ? CHANGE_SMALL_BEGAN : 0));
      }
      CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == OWED_SMALL);
    }
  }
}

// The words while too small is held for want of days that show the battery filling, at their
// longest. The days that follow the crowded panel's (crowdedPanel()) have no profile, so that only
// the last two hungry days are of the last week.
static ClientPanel afterDaysWithoutProfile(ClientPanel panel, int days) {
  const uint32_t newest = panel.strip.newest()->end;
  for (int i = 1; i <= days; ++i) {
    DayMark m = markOf(newest + (uint32_t)i * kDaySec, 1440, 1440);
    m.useWh = panel.strip.newest()->useWh;
    uint16_t changes = 0;
    CHECK(panel.addDay(m, 0, &changes, panel.settings()));
  }
  return panel;
}

static void testHeldSmallTexts() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  const ClientPanel wideSmall = afterDaysWithoutProfile(crowdedPanel(kThreeDips, 13107), 5);
  Reading r = readDays(wideSmall.strip, 13107);
  CHECK(wideSmall.verdicts == (VERDICT_SMALL | VERDICT_SHADE) && r.smallDays == 2 && r.fullDays == 0);
  CHECK(describeAttention(wideSmall, text, sizeof(text), -360));
  CHECK_TEXT(text, "the solar panel looks too small for this site: the battery took all it gave on most days of a week, "
                   "and too few days since have shown it filling; it looks shaded from 05:00 to 05:30 and 06:30 to "
                   "07:00 and other times (server time)");
  CHECK(strlen(text) == 230 && strlen(text) < VERDICTS_TEXT_MAX);
  // The clause alone, under the widest (testBatteryTextSizes()):
  char clause[VERDICTS_TEXT_MAX];
  verdictText(wideSmall, VERDICT_SMALL, clause, sizeof(clause));
  CHECK(strlen(clause) == 144 && strlen(clause) < 173);
  // ... in the daily email, after the dropping out:
  ClientPanel wideDrop = wideSmall;
  wideDrop.usualSunMin = 1440;
  CHECK(wideDrop.status() == STATUS_DROPPING);
  CHECK(describeAttention(wideDrop, text, sizeof(text), -360));
  CHECK(strlen(text) == 299 && strlen(text) < ATTENTION_TEXT_MAX && plainAscii(text));
  // ... in the alert, with the days without their start:
  char cutProfile[SLOTS + 1];
  makeProfile(cutProfile, '-', 20, "5678999876543210");
  const ClientPanel wideCut = afterDaysWithoutProfile(crowdedPanel(cutProfile, 13107), 5);
  r = readDays(wideCut.strip, 13107);
  CHECK(wideCut.verdicts == VERDICT_SMALL && r.smallDays == 2 && r.cutDays == 2);
  describeVerdictAlert(wideCut, VERDICT_SMALL, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "on most days of a week, and too few days since have shown it filling. It took everything") !=
        nullptr);
  CHECK(strstr(alert, "On 2 of those days the client's readings missed the sunrise") != nullptr);
  CHECK(strlen(alert) == 592 && strlen(alert) < VERDICT_ALERT_TEXT_MAX && plainAscii(alert));
  // ... and on the site page.
  JsonDocument doc;
  CHECK(writeStatus(wideDrop, doc.to<JsonObject>(), -360));
  CHECK(!doc.overflowed() && measureJson(doc) == 358);

  // With all that may be said with it, the battery's words at their widest: still shorter than
  // the longest of all (testBatteryTextSizes()), which have the margin, which too small never has.
  // The words of the site page, with the shade, the note and the backup:
  const Settings widestNote = settingsOf(10000, 5000, BATTERY_TYPE_AGM, 24);
  ClientPanel widest = afterDaysWithoutProfile(widestBatteryPanel(widestNote, 0), 5);
  widest.verdicts = (uint8_t)(VERDICT_SMALL | VERDICT_SHADE | VERDICT_BIG_NEAR | VERDICT_BACKUP);
  r = readDays(widest.strip, widest.labelW);
  CHECK(r.smallDays == 2 && r.fullDays == 0);
  char all[VERDICTS_TEXT_MAX];
  verdictText(widest, VERDICT_ALL, all, sizeof(all));
  CHECK(strncmp(all, "the solar panel looks too small for this site: the battery took all it gave on most days", 88) == 0);
  CHECK(strlen(all) == 502 && strlen(all) < 531);
  // ... and the daily email's line, after the dropping out, with the shade, too big and the backup:
  ClientPanel widestLine = widest;
  widestLine.verdicts = (uint8_t)(VERDICT_SMALL | VERDICT_SHADE | VERDICT_BIG | VERDICT_BACKUP);
  widestLine.labelW = 1000;
  widestLine.usualSunMin = 1440;
  CHECK(widestLine.status() == STATUS_DROPPING);
  CHECK(describeAttention(widestLine, text, sizeof(text), -360));
  CHECK(strlen(text) == 552 && strlen(text) < 581);
}

// ---------------------------------------------------------------------------------------------
// Weak, held through days of which none is read
// ---------------------------------------------------------------------------------------------

// The client's own profile of a day without sun (snow on the panel): every half hour known and
// none with sun, pk 0.
static const char *const kSnowProfile = "................................................";
// The words of weak held with no day read: the rated power, and no figure of the days, which
// would be 0.0 W in 0 days. The best half hour when days were last read was under WEAK_END_PERCENT
// of it, and no day since has shown half of it: none has a best half hour, and none gave half at a
// poll (testWeakHeldThroughSettingsAndPolls()).
static const char *const kHeldWeakWords =
    "the solar panel looks weak: its best half hour was about half its rated 70 W or less when last seen, and no "
    "day since has shown half of it";
// ... and of a rated power raised to 140 W since.
static const char *const kHeld140Words =
    "the solar panel looks weak: its best half hour was about half its rated 140 W or less when last seen, and no "
    "day since has shown half of it";
// The words where the 14 days read are under half and no working day gave their best: the rated
// power alone, against the half hours of the days read (testWeakWordsOfAFullBattery()).
static const char *const kFullBatteryWeakWords =
    "the solar panel looks weak: its best half hour in 14 days gave under half its rated 70 W";

// What weak's words claim that the days held do not bear out, or nullptr when every claim holds.
// Each figure is held to what it names. "its best half hour in N days gave [X W, ]S its rated R W"
// names the half hours of the days read: N of them, their best X (given only where a working day
// gave it) and its share S: under half, about half from half up to WEAK_END_PERCENT, over half from
// there. "its best half hour was about half its rated R W or less when last seen, and no day since
// has shown half of it" names the best half hour when days were last read (`lastSeen`) and every
// day held since: none read, and none with a poll at half. The polls that the site page shows
// beside the words (the newest day's best, "w") are those days'. Words of any other form are taken
// for untrue. `clause` is the weak clause, or a text that has it.
static const char *weakWordsUntrue(const ClientPanel &panel, const char *clause, uint16_t lastSeen) {
  const char *words = strstr(clause, "looks weak: ");
  if (words == nullptr) {
    return "no words of weak";
  }
  words += strlen("looks weak: ");
  const uint16_t read = daysRead(panel.strip);
  unsigned days = 0;
  uint16_t best = 0;    // the best half hour of the days read
  uint16_t polled = 0;  // the best poll of the days held
  for (uint8_t i = 0; i < panel.strip.size(); ++i) {
    const DayMark &m = panel.strip.at(i);
    polled = m.bestWTenths > polled ? m.bestWTenths : polled;
    if (isRead(read, i)) {
      ++days;
      best = m.peakWTenths > best ? m.peakWTenths : best;
    }
  }
  const uint32_t rated = (uint32_t)panel.labelW * 10UL;  // tenths of a watt
  char want[160];
  snprintf(want, sizeof(want),
           "its best half hour was about half its rated %u W or less when last seen, and no day since has shown half "
           "of it",
           (unsigned)panel.labelW);
  if (strncmp(words, want, strlen(want)) == 0) {
    if (days > 0) {
      return "the words of no day read, with days read";
    }
    if ((uint32_t)polled * 100UL >= rated * WEAK_PERCENT) {
      return "no day since has shown half, beside a poll at half";
    }
    if ((uint32_t)lastSeen * 100UL >= rated * WEAK_END_PERCENT) {
      return "about half or less, of a best half hour over it";
    }
    return nullptr;
  }
  static const char kBest[] = "its best half hour in ";
  if (strncmp(words, kBest, strlen(kBest)) != 0) {
    return "words of no known form";
  }
  const char *p = words + strlen(kBest);
  char *end = nullptr;
  const unsigned long n = strtoul(p, &end, 10);
  if (end == p || n != days) {
    return "not the count of the days read";
  }
  const char *gave = n == 1 ? " day gave " : " days gave ";
  if (strncmp(end, gave, strlen(gave)) != 0) {
    return "words of no known form";
  }
  p = end + strlen(gave);
  if (*p >= '0' && *p <= '9') {
    const unsigned long whole = strtoul(p, &end, 10);
    if (end[0] != '.' || end[1] < '0' || end[1] > '9' || strncmp(end + 2, " W, ", 4) != 0) {
      return "words of no known form";
    }
    if (whole * 10UL + (unsigned long)(end[1] - '0') != best) {
      return "a figure other than the best half hour of the days read";
    }
    if (!readDays(panel.strip, panel.labelW).bestWorking) {
      return "a figure that no working day gave";
    }
    p = end + 6;
  }
  const char *share = (uint32_t)best * 100UL < rated * WEAK_PERCENT       ? "under half"
                      : (uint32_t)best * 100UL < rated * WEAK_END_PERCENT ? "about half"
                                                                          : "over half";
  snprintf(want, sizeof(want), "%s its rated %u W", share, (unsigned)panel.labelW);
  if (strncmp(p, want, strlen(want)) != 0) {
    return "not the share of the best half hour";
  }
  p += strlen(want);
  return *p == '\0' || *p == ';' || *p == '.' ? nullptr : "words of no known form";
}

// Whether weak's words, where it is said, are true of the days held (weakWordsUntrue()). Keeps in
// `lastSeen` the best half hour of the days read, for when none is; prints the first few untrue.
static bool weakWordsHold(const ClientPanel &panel, uint16_t *lastSeen) {
  const Reading r = readDays(panel.strip, panel.labelW);
  if (r.profiledDays > 0) {
    *lastSeen = r.bestWTenths;
  }
  if ((panel.verdicts & VERDICT_WEAK) == 0) {
    return true;
  }
  char text[VERDICTS_TEXT_MAX];
  verdictText(panel, VERDICT_WEAK, text, sizeof(text));
  const char *untrue = weakWordsUntrue(panel, text, *lastSeen);
  static unsigned shown = 0;
  if (untrue != nullptr && shown < 5) {
    ++shown;
    printf("  untrue, %s: %s\n", untrue, text);
  }
  return untrue == nullptr;
}

// A day of a weak panel without a profile (a client that sends none), against `label`: its best
// poll gave 20.3 W unless `bestWTenths` says otherwise, under half the rated 70 W, as its best half
// hour of 18.1 W on the days read is.
static uint16_t addWeakPlainDay(ClientPanel &panel, int day, uint16_t label, uint16_t bestWTenths = 203) {
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(markOf(dayEnd(day), 1440, 600, 192, bestWTenths), 0, &changes, labelOnly(label)));
  return changes;
}

// A day under snow, as the client's report gives it (testVerifierSnowFortnight() in the server's
// harness): every half hour of its profile known and none with sun, 2.1 V on the panel at most,
// and nothing at any poll.
static uint16_t addSnowDay(ClientPanel &panel, int day, uint16_t label) {
  DayMark m = profileDay(day, kSnowProfile, 0, 0, 0);
  m.maxVTenths = 21;
  m.bestWTenths = 0;
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(m, 0, &changes, labelOnly(label)));
  return changes;
}

// A panel said to be weak on days 0 to 2 (a best half hour of 18.1 W, against its rated 70 W), its email
// sent or still owed, then `nothing` days from day 3 of which none is read: without a profile (a
// client that sends none) and under half the rated power at every poll, or under snow.
static ClientPanel weakThenNothingRead(int nothing, bool snow, bool sent) {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 3; ++day) {
    addProfileDay(panel, day, kHillProfile, 181, 111, 70);
  }
  CHECK(panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK);
  if (sent) {
    panel.told(OWED_WEAK);
  }
  for (int day = 3; day < 3 + nothing; ++day) {
    if (snow) {
      addSnowDay(panel, day, 70);
    } else {
      addWeakPlainDay(panel, day, 70);
    }
  }
  return panel;
}

// Whether a text gives no figure of days of which none is read: no best of 0.0 W, and no 0 days.
static bool noFigureOfNothing(const char *text) {
  return strstr(text, "0.0 W") == nullptr && strstr(text, " 0 day") == nullptr;
}

static void testWeakHeldThroughDaysWithNothingRead() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  // Weak from the third day, its email sent; then fourteen reports of which none is read, so that
  // the strip then holds no day read; then the weak days again. Days with nothing to read neither
  // begin it nor end it: it is said once, held throughout, and its email goes out once. (Before,
  // the fourteenth ended it, and the third weak day after it said it again, with a second email.)
  for (int snow = 0; snow < 2; ++snow) {
    ClientPanel panel;
    memset(&panel, 0, sizeof(panel));
    unsigned began = 0;
    unsigned ended = 0;
    unsigned emails = 0;
    unsigned untrue = 0;
    uint16_t lastSeen = 0;
    for (int day = 0; day < 23; ++day) {
      uint16_t changes = 0;
      if (day < 3 || day >= 17) {
        changes = addProfileDay(panel, day, kHillProfile, 181, 111, 70);
      } else if (snow != 0) {
        changes = addSnowDay(panel, day, 70);
      } else {
        changes = addWeakPlainDay(panel, day, 70);
      }
      began += (changes & CHANGE_WEAK_BEGAN) != 0 ? 1U : 0U;
      ended += (changes & CHANGE_WEAK_ENDED) != 0 ? 1U : 0U;
      // It begins with a day read, whose best the serial log's line gives.
      if ((changes & CHANGE_WEAK_BEGAN) != 0) {
        CHECK(readDays(panel.strip, 70).bestWTenths == 181);
      }
      if ((panel.owed & OWED_WEAK) != 0) {
        ++emails;
        panel.told(OWED_WEAK);
      }
      CHECK(panel.verdicts == (day >= 2 ? VERDICT_WEAK : 0));
      if (day == 16) {
        CHECK(readDays(panel.strip, 70).profiledDays == 0 && panel.strip.size() == STRIP_DAYS);
      }
      // Its words are true of the days held each day, read or not.
      untrue += weakWordsHold(panel, &lastSeen) ? 0U : 1U;
    }
    CHECK(began == 1 && ended == 0 && emails == 1 && untrue == 0);
    if (began != 1 || ended != 0 || emails != 1) {
      printf("  weak through days with nothing read, snow %d: began %u, ended %u, emails %u\n", snow, began, ended,
             emails);
    }
  }

  // The words with no day read: the rated power, and no figure of the days. In the daily email,
  // as the panel's status and after the dropping out, and on the site page, without the best half
  // hour ("pk"), as tests/host/panel_badge has it.
  const ClientPanel held = weakThenNothingRead(14, false, true);
  Reading r = readDays(held.strip, 70);
  CHECK(r.profiledDays == 0 && !r.below && held.strip.size() == STRIP_DAYS);
  CHECK(held.verdicts == VERDICT_WEAK && held.owed == 0 && held.status() == STATUS_WEAK);
  verdictText(held, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, kHeldWeakWords);
  CHECK(describeAttention(held, text, sizeof(text)));
  CHECK_TEXT(text, kHeldWeakWords);
  CHECK(noFigureOfNothing(text));
  ClientPanel heldDrop = held;
  heldDrop.usualSunMin = 1440;
  CHECK(heldDrop.status() == STATUS_DROPPING);
  CHECK(describeAttention(heldDrop, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel drops out: sun on it for 10.0 h in the last day, 24.0 h is usual; it looks weak: "
                   "its best half hour was about half its rated 70 W or less when last seen, and no day since has "
                   "shown half of it");
  char status[512];
  statusText(held, status, sizeof(status));
  CHECK_TEXT(status, "{\"st\":\"weak\",\"at\":1797753600,\"day\":1797753600,\"sun\":600,\"v\":19.2,\"w\":20.3,"
                     "\"usual\":600,\"vd\":1,\"txt\":\"the solar panel looks weak: its best half hour was about half "
                     "its rated 70 W or less when last seen, and no day since has shown half of it\",\"lbl\":70}");
  // Under snow the newest day had no sun, which is the status; the words are the same.
  const ClientPanel snowed = weakThenNothingRead(14, true, true);
  CHECK(readDays(snowed.strip, 70).profiledDays == 0 && snowed.verdicts == VERDICT_WEAK);
  CHECK(snowed.status() == STATUS_DARK_DAY);
  statusText(snowed, status, sizeof(status));
  CHECK(strstr(status, "{\"st\":\"darkDay\",") == status && strstr(status, "\"pk\"") == nullptr);
  CHECK(strstr(status, kHeldWeakWords) != nullptr);

  // The email, still owed after such a fortnight (it could not go out), gives the same words, and
  // leaves out what the best half hour is, which goes with its figure.
  ClientPanel owed = weakThenNothingRead(14, true, false);
  CHECK(owed.verdicts == VERDICT_WEAK && owed.owed == OWED_WEAK);
  describeVerdictAlert(owed, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the solar panel looks weak: its best half hour was about half its rated 70 W or less "
                    "when last seen, and no day since has shown half of it. Look for dirt or damage on the panel, a "
                    "failed bypass diode or a poor connection, and check the label figures in the client's "
                    "settings.");
  CHECK(noFigureOfNothing(alert) && strstr(alert, "mean of") == nullptr);
  // Through the server's file and back it is the same, still owed, and judged again the same.
  char line[CLIENT_LINE_MAX + 1];
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  CHECK(writeClientLine("dev:860000000000002", owed, line, sizeof(line)) > 0);
  CHECK(readClientLine(line, uid, sizeof(uid), &read) && samePanel(read, owed));
  CHECK(read.owed == OWED_WEAK && judge(read.verdicts, read.strip, read.labelW) == VERDICT_WEAK);
  // A day read brings the figure back, and the sentence of the days that set it with it.
  CHECK(addProfileDay(owed, 17, kHillProfile, 181, 111, 70) == 0 && owed.owed == OWED_WEAK);
  describeVerdictAlert(owed, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "North: the solar panel looks weak: its best half hour in 1 day gave 18.1 W, under half its rated "
                      "70 W. On 1 of those days the battery took all the panel gave") == alert);

  // It still ends on a day read that gives WEAK_END_PERCENT of the rated power or more at its best
  // (38.5 W of 70 W), and when no rated power is entered. A day read under half holds it, as
  // before. (What else ends it while no day is read: testWeakHeldThroughSettingsAndPolls().)
  ClientPanel ending = weakThenNothingRead(14, false, true);
  CHECK(addProfileDay(ending, 17, kHillProfile, 349, 200, 70) == 0 && ending.verdicts == VERDICT_WEAK);
  CHECK(addProfileDay(ending, 18, kHillProfile, 385, 200, 70) == CHANGE_WEAK_ENDED && ending.verdicts == 0);
  ending = weakThenNothingRead(14, true, true);
  CHECK(addProfileDay(ending, 17, kHillProfile, 385, 200, 70) == CHANGE_WEAK_ENDED && ending.verdicts == 0);
  ending = weakThenNothingRead(14, false, false);
  CHECK(addWeakPlainDay(ending, 17, 0) == CHANGE_WEAK_ENDED && ending.verdicts == 0 && ending.owed == 0);

  // The words at their widest, with what may be said with them (the margin gives way to weak, and
  // shade needs days read: below): the note and the backup on the site page, too big and the backup
  // in the daily email's line after the dropping out, and the email for the longest site name. Each
  // is shorter than the longest (testBatteryTextSizes()).
  const Settings widestNote = settingsOf(10000, 5000, BATTERY_TYPE_AGM, 24);
  ClientPanel widest = afterDaysWithoutProfile(widestBatteryPanel(widestNote, 0), 14);
  widest.verdicts = (uint8_t)(VERDICT_WEAK | VERDICT_BIG_NEAR | VERDICT_BACKUP);
  CHECK(readDays(widest.strip, widest.labelW).profiledDays == 0);
  char all[VERDICTS_TEXT_MAX];
  verdictText(widest, VERDICT_ALL, all, sizeof(all));
  CHECK(strncmp(all, "the solar panel looks weak: its best half hour was about half its rated 10000 W or less when "
                     "last seen, and no day since has shown half of it; the battery (5000 Ah) is on the big side",
                183) == 0);
  CHECK(strlen(all) == 413 && strlen(all) < 531 && noFigureOfNothing(all));
  // (The clause alone, at a rated power of five digits, as the widest is: under the widest clause.)
  char clause[VERDICTS_TEXT_MAX];
  verdictText(widest, VERDICT_WEAK, clause, sizeof(clause));
  CHECK(strlen(clause) == 141 && strlen(clause) < 173);
  ClientPanel widestLine = widest;
  widestLine.verdicts = (uint8_t)(VERDICT_WEAK | VERDICT_BIG | VERDICT_BACKUP);
  widestLine.labelW = 1000;
  widestLine.usualSunMin = 1440;
  CHECK(widestLine.status() == STATUS_DROPPING);
  CHECK(describeAttention(widestLine, text, sizeof(text), -360));
  CHECK(strlen(text) == 462 && strlen(text) < 581 && noFigureOfNothing(text));
  describeVerdictAlert(widest, VERDICT_WEAK, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strlen(alert) == 343 && strlen(alert) < 744 && plainAscii(alert) && noFigureOfNothing(alert));
  // Shade held by its kept half hours through the same days, which cannot show it gone: the widest
  // that can be said with weak while no day is read. Still shorter than the longest.
  ClientPanel widestShade = widest;
  widestShade.verdicts = (uint8_t)(widestShade.verdicts | VERDICT_SHADE);
  keepShadeAtHighest(widestShade, shadeSlotsToTell(widestBatteryPanel(widestNote, 0).strip));
  verdictText(widestShade, VERDICT_ALL, all, sizeof(all));
  CHECK(strstr(all, "shown half of it; it looks shaded from 05:00 to 05:30 and 06:30 to 07:00 and other times (server "
                    "time); the battery (5000 Ah) is on the big side") != nullptr);
  CHECK(strlen(all) == 499 && strlen(all) < 531 && noFigureOfNothing(all));
  ClientPanel widestShadeLine = widestLine;
  widestShadeLine.verdicts = (uint8_t)(widestShadeLine.verdicts | VERDICT_SHADE);
  widestShadeLine.keepShade(widestShade.shadeKept(), widestShade.shadeShoulders);
  CHECK(describeAttention(widestShadeLine, text, sizeof(text), -360));
  CHECK(strlen(text) == 548 && strlen(text) < 581 && noFigureOfNothing(text));
  // With days read and no working day's best, under half and a little over it (under
  // WEAK_END_PERCENT), the words give no figure, only the share of the rated power
  // (testWeakWordsOfAFullBattery()), and shade can be said with them: days that are tables with the
  // three dips, on which the battery was full by mid-morning, and the widest of the rest. Still
  // shorter than the longest.
  static const char *const kTableWithDips = "................0999992992992999990.............";
  const auto tablesWithDips = [&](uint16_t peakWTenths) {
    ClientPanel panel = emptyPanel();
    for (uint32_t i = 0; i < STRIP_DAYS; ++i) {
      DayMark m = markOf(dayEnd(0) + i * PROFILE_APART_SEC, 1440, 1440);
      CHECK(setProfile(&m, kTableWithDips, peakWTenths, 65535));
      m.useWh = 65535;
      uint16_t changes = 0;
      CHECK(panel.addDay(m, 0, &changes, widestNote));
    }
    return panel;
  };
  // The best under half and a little over it: of the rated 10000 W, and of the line's 1000 W.
  const uint16_t kPeaks[2][2] = {{49999, 4999}, {54999, 5499}};
  // The widths of the text of all, the daily email's line and the email.
  const size_t kWidths[2][3] = {{449, 498, 293}, {449, 498, 293}};
  for (int about = 0; about < 2; ++about) {
    ClientPanel shaded = tablesWithDips(kPeaks[about][0]);
    shaded.verdicts = (uint8_t)(VERDICT_WEAK | VERDICT_SHADE | VERDICT_BIG_NEAR | VERDICT_BACKUP);
    const Reading r = readDays(shaded.strip, shaded.labelW);
    CHECK(r.profiledDays == 14 && !r.bestWorking && r.below == (about == 0) && !shapeOfText(kTableWithDips).working);
    CHECK(shadeSlotsToTell(shaded.strip) == shadeSlotsToTell(widestBatteryPanel(widestNote, 0).strip));
    verdictText(shaded, VERDICT_ALL, all, sizeof(all));
    CHECK(strstr(all, about == 0 ? "the solar panel looks weak: its best half hour in 14 days gave under half its rated "
                                   "10000 W; it looks shaded from 05:00 to 05:30 and 06:30 to 07:00 and other times "
                                   "(server time); the battery (5000 Ah) is on the big side"
                                 : "the solar panel looks weak: its best half hour in 14 days gave about half its rated "
                                   "10000 W; it looks shaded from 05:00 to 05:30 and 06:30 to 07:00 and other times "
                                   "(server time); the battery (5000 Ah) is on the big side") == all);
    CHECK(strlen(all) == kWidths[about][0] && strlen(all) < 531 && noFigureOfNothing(all));
    ClientPanel shadedLine = tablesWithDips(kPeaks[about][1]);
    shadedLine.verdicts = (uint8_t)(VERDICT_WEAK | VERDICT_SHADE | VERDICT_BIG | VERDICT_BACKUP);
    shadedLine.labelW = 1000;
    shadedLine.usualSunMin = 1440;
    CHECK(shadedLine.status() == STATUS_DROPPING);
    CHECK(describeAttention(shadedLine, text, sizeof(text), -360));
    CHECK(strstr(text, about == 0 ? "; it looks weak: its best half hour in 14 days gave under half its rated 1000 W;"
                                  : "; it looks weak: its best half hour in 14 days gave about half its rated 1000 W;") !=
          nullptr);
    CHECK(strlen(text) == kWidths[about][1] && strlen(text) < 581 && noFigureOfNothing(text));
    describeVerdictAlert(shaded, VERDICT_WEAK, kLongestSite, -360, alert, sizeof(alert));
    CHECK(strlen(alert) == kWidths[about][2] && strlen(alert) < 744 && plainAscii(alert));
  }
}

// Weak held with no day read, against what the days held still show of the panel and what the
// settings now say of it. Such days give no best half hour, but each gives the best power of its
// polls: one at half the rated power or more shows a panel that is not weak, and ends it. And it
// was judged against the rated power of the days read: a higher one now keeps it said, as what the
// days showed is less of it (a bigger panel, fitted since, ends it with a day read at
// WEAK_END_PERCENT of the new figure, which a day on which its battery filled need not give),
// while a lower one may be less than twice what the panel gave, which nothing judges while no day
// is read, so it ends. (Before, both kept it said: beside a day that gave 54.9 W at a poll, and
// against a rated power of 35 W of which the panel's 18.1 W was over half, with its email, still
// owed, then going out to say so.)
static void testWeakHeldThroughSettingsAndPolls() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  // A day without a profile whose best poll gave half the rated power ends it; one a tenth of a
  // watt under half holds it.
  ClientPanel panel = weakThenNothingRead(14, false, true);
  CHECK(addWeakPlainDay(panel, 17, 70, 349) == 0 && panel.verdicts == VERDICT_WEAK);
  CHECK(addWeakPlainDay(panel, 18, 70, 350) == CHANGE_WEAK_ENDED && panel.verdicts == 0 && panel.owed == 0);
  // ... and after snow, with its email still owed, which then has nothing to say.
  panel = weakThenNothingRead(14, true, false);
  CHECK(panel.owed == OWED_WEAK);
  CHECK(addWeakPlainDay(panel, 17, 70, 350) == CHANGE_WEAK_ENDED && panel.owed == 0);
  describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "");
  // Days without a profile that came while the days read were held end it as the last of those
  // leaves the strip, when one of them gave half the rated power at a poll: the client's clock was
  // lost after the weak days, and its days gave 54.9 W.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 181, 111, 70);
  panel.told(panel.owed);
  for (int day = 3; day < 17; ++day) {
    const uint16_t changes = addPlainDay(panel, day, 70);
    CHECK(changes == (day < 16 ? 0 : CHANGE_WEAK_ENDED));
    CHECK(panel.verdicts == (day < 16 ? VERDICT_WEAK : 0));
  }
  CHECK(!describeAttention(panel, text, sizeof(text)) && panel.status() == STATUS_OK);

  // A lower rated power ends it while no day held is read: the panel's 18.1 W is over half of 35 W.
  // Its email, still owed, goes nowhere: the server waits for this day, which takes it back.
  panel = weakThenNothingRead(14, true, false);
  CHECK(addSnowDay(panel, 17, 35) == CHANGE_WEAK_ENDED && panel.verdicts == 0 && panel.owed == 0);
  CHECK(panel.labelW == 35);
  describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "");
  // ... and so does one lower by a watt: nothing judges the panel against it with no day read.
  panel = weakThenNothingRead(14, false, true);
  CHECK(addWeakPlainDay(panel, 17, 69) == CHANGE_WEAK_ENDED && panel.verdicts == 0);
  // A higher rated power holds it, and its words and its email, still owed, give the new figure.
  panel = weakThenNothingRead(14, true, false);
  CHECK(addSnowDay(panel, 17, 140) == 0 && panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK);
  verdictText(panel, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, kHeld140Words);
  CHECK(weakWordsUntrue(panel, text, 181) == nullptr);
  describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the solar panel looks weak: its best half hour was about half its rated 140 W or less "
                    "when last seen, and no day since has shown half of it. Look for dirt or damage on the panel, a "
                    "failed bypass diode or a poor connection, and check the label figures in the client's "
                    "settings.");
  CHECK(addSnowDay(panel, 18, 140) == 0 && panel.verdicts == VERDICT_WEAK);
  // A lower one after it ends it, also one back at the rated power of the days read (70 W): the
  // panel keeps only the rated power of its last day, and with no day read a lower one is not
  // judged.
  CHECK(addSnowDay(panel, 19, 70) == CHANGE_WEAK_ENDED && panel.owed == 0);
  // A rated power taken out ends it, as before, and entered again it does not bring it back.
  panel = weakThenNothingRead(14, false, true);
  CHECK(addWeakPlainDay(panel, 17, 0) == CHANGE_WEAK_ENDED);
  CHECK(addWeakPlainDay(panel, 18, 70) == 0 && panel.verdicts == 0);

  // With days read, the rated power judges them as before, a lower one too: 18.1 W is under half
  // of 40 W, and not of 35 W.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 181, 111, 70);
  CHECK(addProfileDay(panel, 3, kHillProfile, 181, 111, 40) == 0 && panel.verdicts == VERDICT_WEAK);
  CHECK((addProfileDay(panel, 4, kHillProfile, 181, 111, 35) & CHANGE_WEAK_ENDED) != 0);
  CHECK((panel.verdicts & VERDICT_WEAK) == 0);
}

// The words of weak, its email, the daily email's line and the site page give the best of the days
// read only when a working day gave it (Reading::bestWorking): the panel set that one, and not the
// battery. On the other days a full battery may have set it, and it is not the panel's, so then
// they give no figure, only the share of the rated power that the best half hour of the days read
// gave. (Before, they gave the best of the days read whenever one of them was a working day: "8.5 W
// at its best in 14 days", the full battery's, and "pk" of it.)
static void testWeakWordsOfAFullBattery() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  char status[512];
  // The overcast fortnight of a healthy panel at a light load (overcastFortnightDay()). The day
  // before weak is said, the best of the days held is the full battery's 8.5 W, of the clear day
  // before the overcast, and the page gives no best half hour, though the overcast days are working
  // days.
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 21; ++day) {
    const StripDay &d = overcastFortnightDay(day);
    CHECK(addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin) == 0);
  }
  Reading r = readDays(panel.strip, 70);
  CHECK(panel.verdicts == 0 && r.bestWTenths == 85 && r.below && r.workDays == 0);
  CHECK(shapeOfText(overcastFortnightDay(8).prof).working && !shapeOfText(overcastFortnightDay(7).prof).working);
  statusText(panel, status, sizeof(status));
  CHECK(strstr(status, "{\"st\":\"ok\",") == status && strstr(status, "\"pk\"") == nullptr &&
        strstr(status, ",\"lbl\":70}") != nullptr);
  // With that day no longer held, the best is the overcast days', a working day's: weak is said, and
  // the words, its email and the page give it.
  const StripDay &overcast = overcastFortnightDay(21);
  CHECK(addProfileDay(panel, 21, overcast.prof, overcast.peakWTenths, overcast.wattHours, 70, overcast.sunMin) ==
        CHANGE_WEAK_BEGAN);
  const char *const kOvercastWords =
      "the solar panel looks weak: its best half hour in 14 days gave 6.7 W, under half its rated 70 W";
  verdictText(panel, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, kOvercastWords);
  describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the solar panel looks weak: its best half hour in 14 days gave 6.7 W, under half its rated "
                    "70 W. On 14 of those days the battery took all the panel gave through the middle of the day, so "
                    "the panel set that figure and not the battery. Look for dirt or damage on the panel, a failed "
                    "bypass diode or a poor connection, and check the label figures in the client's settings.");
  statusText(panel, status, sizeof(status));
  CHECK(strstr(status, "\"vd\":1,\"txt\":\"the solar panel looks weak: its best half hour in 14 days gave 6.7 W, "
                       "under half its rated 70 W\",\"pk\":6.7,\"lbl\":70}") != nullptr);
  // The next day, clear with the battery full again, sets the best of the days held: the words, the
  // email (still owed), the daily email's line and the page give no figure, only its share of the
  // rated power. Weak is held (testWeakNotFromHeldDays()).
  const StripDay &full = overcastFortnightDay(22);
  CHECK(addProfileDay(panel, 22, full.prof, full.peakWTenths, full.wattHours, 70, full.sunMin) == 0);
  CHECK(panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK);
  r = readDays(panel.strip, 70);
  CHECK(r.profiledDays == 14 && r.bestWTenths == 85 && r.below && r.workDays == 0);
  char kHeldAlert[VERDICT_ALERT_TEXT_MAX];
  snprintf(kHeldAlert, sizeof(kHeldAlert),
           "North: %s. Look for dirt or damage on the panel, a failed bypass diode or a poor connection, and check "
           "the label figures in the client's settings.",
           kFullBatteryWeakWords);
  char words[600];
  snprintf(words, sizeof(words), "\"vd\":1,\"txt\":\"%s\",\"lbl\":70}", kFullBatteryWeakWords);
  verdictText(panel, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, kFullBatteryWeakWords);
  CHECK(weakWordsUntrue(panel, text, 0) == nullptr);
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, kFullBatteryWeakWords);
  describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, kHeldAlert);
  statusText(panel, status, sizeof(status));
  CHECK(strstr(status, words) != nullptr && strstr(status, "\"pk\"") == nullptr);
  // ... and so while the overcast days leave the days held, and once none is held.
  for (int day = 23; day < 40; ++day) {
    const StripDay &d = overcastFortnightDay(day);
    CHECK(addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin) == 0);
    if (day == 30 || day == 39) {
      CHECK(describeAttention(panel, text, sizeof(text)));
      CHECK_TEXT(text, kFullBatteryWeakWords);
      statusText(panel, status, sizeof(status));
      CHECK(strstr(status, words) != nullptr && strstr(status, "\"pk\"") == nullptr);
    }
  }

  // Weak said where a full battery set the best of the days held: the days before a false weak of
  // the simulated seasons (a healthy panel of 70 W, 100 Ah, a load of 0.25 A cut to 0.1 A, in
  // winter). Three working days at 14.1 to 14.8 W say it, beside days on which the battery was full
  // and the charger set the power, one of which gave 16.5 W. The email gives no figure, only its
  // share of the rated power, and does not say that the panel set it. (Before: "16.5 W at its best
  // in 14 days ... so the panel set that figure and not the battery".)
  static const StripDay kHeldBest[17] = {
      {"..............01489987655454444420..............", 212, 110, 575},
      {"..............04999876665555555540..............", 173, 102, 577},
      {"..............05999876666555555540..............", 157, 95, 579},
      {"..............01247999986666664210..............", 141, 79, 576},
      {"..............01246899987666664210..............", 148, 82, 577},
      {"..............02998876666555543510..............", 163, 92, 585},
      {"..............01246899987666664210..............", 148, 82, 581},
      {"..............15998866665555432100..............", 165, 86, 584},
      {"..............01235678999987653210..............", 66, 37, 577},
      {"..............01235688999987653210..............", 67, 38, 579},
      {"..............01699786655555444420..............", 160, 86, 593},
      {"..............28799977666665555530..............", 100, 63, 596},
      {"..............02998977666666666661..............", 87, 57, 598},
      {"..............28999876666666666662..............", 88, 61, 601},
      {"..............27999876666666666651..............", 89, 59, 602},
      {"..............49999766666666666663..............", 89, 62, 605},
      {".............049999766666666666663..............", 89, 62, 608},
  };
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 17; ++day) {
    const StripDay &d = kHeldBest[day];
    CHECK(addProfileDay(panel, day, d.prof, d.peakWTenths, d.wattHours, 70, d.sunMin) ==
          (day == 16 ? CHANGE_WEAK_BEGAN : 0));
  }
  r = readDays(panel.strip, 70);
  CHECK(r.bestWTenths == 165 && r.workDays == 3 && r.weak && !shapeOfText(kHeldBest[7].prof, 165).working);
  CHECK(panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK);
  describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, kHeldAlert);
  statusText(panel, status, sizeof(status));
  CHECK(strstr(status, words) != nullptr && strstr(status, "\"pk\"") == nullptr);
}

// A day of `prof` (nullptr for a day without a profile) at `peakWTenths`, whose best poll gave
// `pollWTenths`, against the rated 70 W: what it changed.
static uint16_t addPolledDay(ClientPanel &panel, int day, const char *prof, uint16_t peakWTenths,
                             uint16_t pollWTenths) {
  DayMark m = prof != nullptr ? profileDay(day, prof, peakWTenths, 250) : markOf(dayEnd(day), 1440, 600);
  m.bestWTenths = pollWTenths;
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(m, 0, &changes, labelOnly(70)));
  return changes;
}

// Weak's words in each case, in every place the server gives them, true of the days held and of
// the figures shown beside them (weakWordsUntrue()): the words themselves (describeVerdicts(), as
// on the site page's badge), the daily email's line (describeAttention(), as the panel's status and
// after the dropping out), the email (describeVerdictAlert()) and the site page's status
// (writeStatus(): "txt", "pk" only with the figure, and beside them "w", the newest day's best
// poll). With days read the words name the best half hour of those days, as the rule reads them:
// with its figure where a working day gave it (Reading::bestWorking), and its share of the rated
// power, under half, or about half from half up to WEAK_END_PERCENT, where weak is held (judge());
// the email then says on how many days the panel set the figure. A poll is not a half hour: one
// over the best half hour, or at half the rated power and more, beside them is no contradiction.
// With no day read they say what the half hours were when last seen, and that no day since has
// shown half the rated power: true of the polls, the newest day's among them, as a poll at half
// ends weak then. (Before: "18.1 W at its best in 3 days" beside a day that gave 54.9 W at its
// best poll, "its best in 4 days was about half its rated 70 W" beside one at 61%, and "no day
// since has shown half of it" beside one at half, with days read.) (The server's serial line when
// weak begins, under half, with the figure or without it, gives the same words: its harness,
// testVerifierWeakHeldOnFullBatteryDays() and testVerifierWeakBegunBesideAFullBattery().)
static void testWeakWordsInEveryPlace() {
  struct Case {
    const char *what;
    const char *words;  // the clause
    unsigned rated;     // the rated power, W
    const char *pk;     // the status's best half hour, or nullptr for none
    unsigned workDays;  // the email's count of the days on which the panel set the figure, or 0
    const char *poll;   // the newest day's best poll on the site page ("w"), beside the words
    uint16_t lastSeen;  // with no day read now, the best half hour when days were last read
  };
  static const Case kCases[] = {
      {"a working day's best under half",
       "the solar panel looks weak: its best half hour in 3 days gave 18.1 W, under half its rated 70 W", 70,
       "\"pk\":18.1,", 3, "\"w\":54.9,", 0},
      {"a working day's best a little over half",
       "the solar panel looks weak: its best half hour in 6 days gave 36.0 W, about half its rated 70 W", 70,
       "\"pk\":36,", 6, "\"w\":54.9,", 0},
      {"a full battery's best under half",
       "the solar panel looks weak: its best half hour in 4 days gave under half its rated 70 W", 70, nullptr, 0,
       "\"w\":54.9,", 0},
      {"a full battery's best a little over half",
       "the solar panel looks weak: its best half hour in 4 days gave about half its rated 70 W", 70, nullptr, 0,
       "\"w\":54.9,", 0},
      {"no day read after a best under half", kHeldWeakWords, 70, nullptr, 0, "\"w\":20.3,", 181},
      {"no day read after a best a little over half", kHeldWeakWords, 70, nullptr, 0, "\"w\":20.3,", 360},
      {"no day read, under snow", kHeldWeakWords, 70, nullptr, 0, "\"w\":0,", 181},
      {"no day read, a higher rated power since", kHeld140Words, 140, nullptr, 0, "\"w\":0,", 181},
      {"a full battery's best a little over half, beside a poll at 61%",
       "the solar panel looks weak: its best half hour in 4 days gave about half its rated 70 W", 70, nullptr, 0,
       "\"w\":42.8,", 0},
      {"a full battery's best under half, beside a poll at 57%",
       "the solar panel looks weak: its best half hour in 4 days gave under half its rated 70 W", 70, nullptr, 0,
       "\"w\":40.2,", 0},
      {"a full battery's best under half, beside a day not read with a poll at half",
       "the solar panel looks weak: its best half hour in 4 days gave under half its rated 70 W", 70, nullptr, 0,
       "\"w\":36,", 0},
      {"a working day's best under half, beside a higher poll",
       "the solar panel looks weak: its best half hour in 3 days gave 18.1 W, under half its rated 70 W", 70,
       "\"pk\":18.1,", 3, "\"w\":20.8,", 0},
      {"a working day's best a little over half, beside a poll at 61%",
       "the solar panel looks weak: its best half hour in 6 days gave 36.5 W, about half its rated 70 W", 70,
       "\"pk\":36.5,", 6, "\"w\":42.8,", 0},
      {"a working day's best at the line, in a file written by hand",
       "the solar panel looks weak: its best half hour in 3 days gave 38.5 W, over half its rated 70 W", 70,
       "\"pk\":38.5,", 3, "\"w\":44,", 0},
      {"a full battery's best at the line, in a file written by hand",
       "the solar panel looks weak: its best half hour in 4 days gave over half its rated 70 W", 70, nullptr, 0,
       "\"w\":44,", 0},
  };
  for (size_t c = 0; c < sizeof(kCases) / sizeof(kCases[0]); ++c) {
    const Case &k = kCases[c];
    ClientPanel panel = emptyPanel();
    switch (c) {
      case 0:
        for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 181, 111, 70);
        break;
      case 1:
      case 5:
        for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 349, 250, 70);
        for (int day = 3; day < 6; ++day) CHECK(addProfileDay(panel, day, kHillProfile, 360, 250, 70) == 0);
        if (c == 5) {
          for (int day = 6; day < 20; ++day) CHECK(addWeakPlainDay(panel, day, 70) == 0);
        }
        break;
      case 2:
        // Tables, on which the battery was full by mid-morning, are no working days.
        for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 181, 111, 70);
        CHECK(addProfileDay(panel, 3, kTableProfile, 349, 200, 70) == 0);
        break;
      case 3:
        for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 349, 250, 70);
        CHECK(addProfileDay(panel, 3, kTableProfile, 360, 250, 70) == 0);
        break;
      case 4:
        panel = weakThenNothingRead(14, false, false);
        break;
      case 6:
      case 7:
        panel = weakThenNothingRead(14, true, false);
        if (c == 7) {
          CHECK(addSnowDay(panel, 17, 140) == 0);
        }
        break;
      case 8:
        for (int day = 0; day < 3; ++day) addPolledDay(panel, day, kHillProfile, 349, 380);
        CHECK(addPolledDay(panel, 3, kTableProfile, 365, 428) == 0);
        break;
      case 9:
      case 10:
        for (int day = 0; day < 3; ++day) addPolledDay(panel, day, kHillProfile, 181, 208);
        CHECK(addPolledDay(panel, 3, kTableProfile, 349, 402) == 0);
        if (c == 10) {
          CHECK(addPolledDay(panel, 4, nullptr, 0, 360) == 0);
        }
        break;
      case 11:
        for (int day = 0; day < 3; ++day) addPolledDay(panel, day, kHillProfile, 181, 208);
        break;
      case 12:
        for (int day = 0; day < 3; ++day) addPolledDay(panel, day, kHillProfile, 349, 380);
        for (int day = 3; day < 6; ++day) CHECK(addPolledDay(panel, day, kHillProfile, 365, 428) == 0);
        break;
      case 13:
        for (int day = 0; day < 3; ++day) addPolledDay(panel, day, kHillProfile, 385, 440);
        panel.verdicts = VERDICT_WEAK;
        break;
      default:
        for (int day = 0; day < 3; ++day) addPolledDay(panel, day, kHillProfile, 349, 380);
        addPolledDay(panel, 3, kTableProfile, 385, 440);
        panel.verdicts = VERDICT_WEAK;
        break;
    }
    const unsigned long failed = gFailures;
    const Reading r = readDays(panel.strip, panel.labelW);
    const bool dark = panel.status() == STATUS_DARK_DAY;
    CHECK(panel.verdicts == VERDICT_WEAK && panel.labelW == k.rated && dark == (c == 6 || c == 7));
    CHECK(panel.status() == (dark ? STATUS_DARK_DAY : STATUS_WEAK));
    CHECK(r.bestWorking == (k.pk != nullptr) && (r.profiledDays == 0) == (k.lastSeen != 0) &&
          (k.workDays == 0 || r.workDays == k.workDays));
    // The words, as the site page's badge gives them: true of the days held, and of the figures
    // shown beside them.
    char text[ATTENTION_TEXT_MAX];
    verdictText(panel, VERDICT_WEAK, text, sizeof(text));
    CHECK_TEXT(text, k.words);
    verdictText(panel, VERDICT_ALL, text, sizeof(text));
    CHECK_TEXT(text, k.words);
    const char *untrue = weakWordsUntrue(panel, text, k.lastSeen);
    CHECK(untrue == nullptr);
    // The daily email's line: the words as the panel's status, or under snow the day without sun in
    // their place; and after the dropping out, the same words of "it".
    char want[VERDICT_ALERT_TEXT_MAX];
    CHECK(describeAttention(panel, text, sizeof(text)));
    if (dark) {
      CHECK(strstr(text, "no sun on the solar panel in the last day") == text && strstr(text, "weak") == nullptr);
    } else {
      CHECK_TEXT(text, k.words);
      ClientPanel dropping = panel;
      dropping.usualSunMin = 1440;
      CHECK(dropping.status() == STATUS_DROPPING && describeAttention(dropping, text, sizeof(text)));
      snprintf(want, sizeof(want), "the solar panel drops out: sun on it for 10.0 h in the last day, 24.0 h is usual; it %s",
               k.words + strlen("the solar panel "));
      CHECK_TEXT(text, want);
      CHECK(weakWordsUntrue(dropping, text, k.lastSeen) == nullptr);
    }
    // The email: the words, and with the figure the days on which the panel set it.
    char work[160];
    work[0] = '\0';
    if (k.workDays > 0) {
      snprintf(work, sizeof(work),
               " On %u of those days the battery took all the panel gave through the middle of the day, so the panel "
               "set that figure and not the battery.",
               k.workDays);
    }
    snprintf(want, sizeof(want),
             "North: %s.%s Look for dirt or damage on the panel, a failed bypass diode or a poor connection, and "
             "check the label figures in the client's settings.",
             k.words, work);
    char alert[VERDICT_ALERT_TEXT_MAX];
    describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
    CHECK_TEXT(alert, want);
    CHECK(weakWordsUntrue(panel, alert, k.lastSeen) == nullptr);
    // The site page's status: the words, the best half hour only with the figure, and beside them
    // the newest day's best poll.
    char status[640];
    statusText(panel, status, sizeof(status));
    snprintf(want, sizeof(want), "\"st\":\"%s\",", dark ? "darkDay" : "weak");
    CHECK(strstr(status, want) != nullptr && strstr(status, k.poll) != nullptr);
    snprintf(want, sizeof(want), "\"vd\":1,\"txt\":\"%s\",%s\"lbl\":%u}", k.words, k.pk != nullptr ? k.pk : "",
             k.rated);
    CHECK(strstr(status, want) != nullptr);
    CHECK((strstr(status, "\"pk\"") != nullptr) == (k.pk != nullptr));
    if (gFailures != failed) {
      verdictText(panel, VERDICT_WEAK, text, sizeof(text));
      printf("  weak's words, %s: %s (%s)\n", k.what, text, untrue != nullptr ? untrue : "true");
    }
  }
}

// ---------------------------------------------------------------------------------------------
// Where weak ends, and the days before a higher rated power
// ---------------------------------------------------------------------------------------------

// A day of `prof` at `peakWTenths` against `label`, with the emails that the server then sends at
// the report counted, as they are owed, and told.
static uint16_t addAndTell(ClientPanel &panel, int day, const char *prof, uint16_t peakWTenths, uint16_t label,
                           unsigned *weakEmails, unsigned *smallEmails) {
  const uint16_t changes = addProfileDay(panel, day, prof, peakWTenths, 250, label);
  *weakEmails += (panel.owed & OWED_WEAK) != 0 ? 1U : 0U;
  *smallEmails += (panel.owed & OWED_SMALL) != 0 ? 1U : 0U;
  panel.told(panel.owed);
  return changes;
}

// Whether the panel goes through the server's file and back as it is: readClient() refuses what
// the rules never say, such as weak with too small.
static bool throughTheFile(const ClientPanel &panel) {
  char line[CLIENT_LINE_MAX + 1];
  char uid[CLIENT_ID_MAX + 1];
  ClientPanel read;
  return writeClientLine("dev:860000000000003", panel, line, sizeof(line)) > 0 &&
         readClientLine(line, uid, sizeof(uid), &read) && samePanel(read, panel);
}

// A panel whose best sits at half its rated power: weak is said once, and a day a little over half
// (35.1 W of 70 W) holds it, without too small in its place, and leaves the two weeks again
// without a second email. WEAK_END_PERCENT of it, 38.5 W, ends it, and too small begins where the
// battery took all. (Before, the day at 35.1 W ended weak and began too small, with an email, and
// weak came back with a second one as that day left the two weeks.)
static void testWeakEndsOverItsLine() {
  char early[SLOTS + 1];
  makeProfile(early, '.', 20, "157997777531");  // a battery that filled in the afternoon
  const char *const kProfiles[] = {kHillProfile, early};
  for (int k = 0; k < 2; ++k) {
    ClientPanel panel = emptyPanel();
    unsigned weak = 0;
    unsigned small = 0;
    for (int day = 0; day < 21; ++day) {
      addAndTell(panel, day, kProfiles[k], day == 6 ? 351 : 349, 70, &weak, &small);
      CHECK(panel.verdicts == (day < 2 ? 0 : VERDICT_WEAK));
    }
    CHECK(weak == 1 && small == 0);
  }
  // 38.4 W holds it; 38.5 W ends it, and too small begins: the battery took all on those days.
  ClientPanel panel = emptyPanel();
  unsigned weak = 0;
  unsigned small = 0;
  for (int day = 0; day < 6; ++day) addAndTell(panel, day, kHillProfile, 349, 70, &weak, &small);
  CHECK(addAndTell(panel, 6, kHillProfile, 384, 70, &weak, &small) == 0 && panel.verdicts == VERDICT_WEAK);
  CHECK(addAndTell(panel, 7, kHillProfile, 385, 70, &weak, &small) == (CHANGE_WEAK_ENDED | CHANGE_SMALL_BEGAN));
  CHECK(weak == 1 && small == 1 && panel.verdicts == VERDICT_SMALL);

  // A lower rated power is judged as the days stand now: weak ends where their best is not under
  // half of it (36.0 W of 69 W), as it would not begin there. Kept, or higher, it holds.
  const uint16_t kLabels[] = {70, 69, 140};
  for (size_t i = 0; i < sizeof(kLabels) / sizeof(kLabels[0]); ++i) {
    panel = emptyPanel();
    for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 349, 250, 70);
    CHECK(addProfileDay(panel, 3, kHillProfile, 360, 250, 70) == 0 && panel.verdicts == VERDICT_WEAK);
    const uint16_t changes = addProfileDay(panel, 4, kHillProfile, 360, 250, kLabels[i]);
    if (kLabels[i] < 70) {
      CHECK(changes == (CHANGE_WEAK_ENDED | CHANGE_SMALL_BEGAN) && panel.verdicts == VERDICT_SMALL);
    } else {
      CHECK(changes == 0 && panel.verdicts == VERDICT_WEAK);
    }
  }

  // Weak and too small are never said together, whatever the days and the rated powers, and each
  // panel that the rules leave goes through the server's file.
  const uint16_t kBests[] = {300, 349, 350, 351, 360, 384, 385, 400, 420};
  const uint16_t kLaterLabels[] = {60, 66, 69, 70, 71, 76, 140};
  unsigned both = 0;
  unsigned lost = 0;
  unsigned untrue = 0;
  for (size_t a = 0; a < 2; ++a) {
    for (size_t b = 0; b < sizeof(kBests) / sizeof(kBests[0]); ++b) {
      for (size_t l = 0; l < sizeof(kLaterLabels) / sizeof(kLaterLabels[0]); ++l) {
        panel = emptyPanel();
        uint16_t lastSeen = 0;
        for (int day = 0; day < 13; ++day) {
          const uint16_t best = day < 3 ? kBests[a] : kBests[b];
          addProfileDay(panel, day, day % 3 == 2 ? early : kHillProfile, best, 250, day < 6 ? 70 : kLaterLabels[l]);
          both += (panel.verdicts & (VERDICT_WEAK | VERDICT_SMALL)) == (VERDICT_WEAK | VERDICT_SMALL) ? 1U : 0U;
          lost += throughTheFile(panel) ? 0U : 1U;
          untrue += weakWordsHold(panel, &lastSeen) ? 0U : 1U;
        }
      }
    }
  }
  CHECK(both == 0 && lost == 0 && untrue == 0);

  // The words while it is held over half: "about half its rated" power, on the site page, in the
  // daily email's line and in the email still owed. Under half they say so, and at the line or
  // over, in a file written by hand, over half.
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 349, 250, 70);
  verdictText(panel, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 3 days gave 34.9 W, under half its rated 70 W");
  CHECK(addProfileDay(panel, 3, kHillProfile, 360, 250, 70) == 0 && panel.owed == OWED_WEAK);
  verdictText(panel, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 4 days gave 36.0 W, about half its rated 70 W");
  CHECK(describeAttention(panel, text, sizeof(text)));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 4 days gave 36.0 W, about half its rated 70 W");
  char status[512];
  statusText(panel, status, sizeof(status));
  CHECK(strstr(status, "\"st\":\"weak\"") != nullptr &&
        strstr(status, "\"vd\":1,\"txt\":\"the solar panel looks weak: its best half hour in 4 days gave 36.0 W, about "
                       "half its rated 70 W\",\"pk\":36,\"lbl\":70") != nullptr);
  describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the solar panel looks weak: its best half hour in 4 days gave 36.0 W, about half its rated "
                    "70 W. On 4 of those days the battery took all the panel gave through the middle of the day, so the "
                    "panel set that figure and not the battery. Look for dirt or damage on the panel, a failed bypass "
                    "diode or a poor connection, and check the label figures in the client's settings.");
  // At half and up to the line.
  CHECK(addProfileDay(panel, 4, kHillProfile, 350, 250, 70) == 0);
  CHECK(addProfileDay(panel, 5, kHillProfile, 384, 250, 70) == 0 && panel.verdicts == VERDICT_WEAK);
  verdictText(panel, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 6 days gave 38.4 W, about half its rated 70 W");
  // Held by a best of half exactly, which is not under half.
  ClientPanel atHalf = emptyPanel();
  for (int day = 0; day < 3; ++day) addProfileDay(atHalf, day, kHillProfile, 300, 250, 70);
  CHECK(addProfileDay(atHalf, 3, kHillProfile, 350, 250, 70) == 0 && atHalf.verdicts == VERDICT_WEAK);
  verdictText(atHalf, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 4 days gave 35.0 W, about half its rated 70 W");
  // Said in a file written by hand of days that give the line.
  ClientPanel byHand = emptyPanel();
  for (int day = 0; day < 3; ++day) addProfileDay(byHand, day, kHillProfile, 385, 250, 70);
  byHand.verdicts = VERDICT_WEAK;
  verdictText(byHand, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel looks weak: its best half hour in 3 days gave 38.5 W, over half its rated 70 W");
  CHECK(weakWordsUntrue(byHand, text, 0) == nullptr);
}

// A second panel: the rated power raised from 70 W to 140 W (count 1 to 2), or entered for the
// first time with it. The 14 days held are the single panel's, 55.4 W at their best while the
// battery took all it gave (too small is said where 70 W was entered). Against 140 W they read as a
// weak panel, but they are of the panel before the change: weak begins only on WEAK_DAYS work days
// after it. Neither an overcast day of the two panels nor, after it, days on which the battery
// fills every morning (the charger then holding the two panels' best half hour under 70 W) begin
// it. The same panel with its rated power corrected upward is weak: said on the third work day
// after the change, and no sooner. (Before, weak began at the first report with 140 W, with an
// email, and was held for weeks on the days the battery filled: after a rise from 70 W, and after
// one from none until a first rated power marked the days as well.)
static void testWeakNotBegunByDaysBeforeAHigherRatedPower() {
  static const char *const kHungry = "..............013457899999988654210.............";
  static const char *const kOvercast = "..............012456789999987654210.............";
  static const char *const kFull = "...........023589765433322222222222222210.......";
  ClientPanel panel;
  const uint16_t kRatedBefore[] = {70, 0};
  for (const uint16_t ratedBefore : kRatedBefore) {
    memset(&panel, 0, sizeof(panel));
    for (int day = 0; day < 14; ++day) addProfileDay(panel, day, kHungry, 554, 353, ratedBefore);
    CHECK(panel.verdicts == (ratedBefore > 0 ? VERDICT_SMALL : 0) && panel.raisedAt == 0);
    panel.told(OWED_ALL);
    CHECK((addProfileDay(panel, 14, kOvercast, 297, 184, 140) & CHANGE_WEAK_BEGAN) == 0);
    CHECK((panel.verdicts & VERDICT_WEAK) == 0 && (panel.owed & OWED_WEAK) == 0 && panel.raisedAt == dayEnd(13));
    CHECK((addProfileDay(panel, 15, kOvercast, 297, 184, 140) & CHANGE_WEAK_BEGAN) == 0);
    unsigned weakDays = 0;
    for (int day = 16; day < 44; ++day) {
      CHECK((addProfileDay(panel, day, kFull, 562, 303, 140) & CHANGE_WEAK_BEGAN) == 0);
      weakDays += (panel.verdicts & VERDICT_WEAK) != 0 ? 1U : 0U;
    }
    CHECK(weakDays == 0 && panel.owed == 0 && panel.raisedAt == dayEnd(13));
  }
  // The rated power corrected upward, the panel the same.
  memset(&panel, 0, sizeof(panel));
  for (int day = 0; day < 14; ++day) addProfileDay(panel, day, kHungry, 554, 353, 70);
  panel.told(OWED_ALL);
  CHECK((addProfileDay(panel, 14, kHungry, 554, 353, 140) & CHANGE_WEAK_BEGAN) == 0);
  CHECK((addProfileDay(panel, 15, kHungry, 554, 353, 140) & CHANGE_WEAK_BEGAN) == 0);
  CHECK((addProfileDay(panel, 16, kHungry, 554, 353, 140) & CHANGE_WEAK_BEGAN) != 0);
  CHECK(panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK);

  // A first rated power marks the days held as a higher one does, and a lower one marks none. The
  // mark is the end of the newest day held before the day that brings the rise, also when that day
  // is a late one, and it stays until the next rise.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 181, 111, 0);
  CHECK(addProfileDay(panel, 3, kHillProfile, 181, 111, 70) == 0 && panel.raisedAt == dayEnd(2));
  CHECK(addProfileDay(panel, 4, kHillProfile, 181, 111, 60) == 0 && panel.raisedAt == dayEnd(2));
  CHECK(addProfileDay(panel, 5, kHillProfile, 181, 111, 60) == CHANGE_WEAK_BEGAN && panel.raisedAt == dayEnd(2));
  CHECK(addProfileDay(panel, 6, kHillProfile, 181, 111, 70) == 0 && panel.raisedAt == dayEnd(5));
  CHECK(panel.verdicts == VERDICT_WEAK);  // said, it is held as before
  CHECK(addProfileDay(panel, 8, kHillProfile, 181, 111, 70) == 0 && panel.raisedAt == dayEnd(5));
  CHECK(addProfileDay(panel, 7, kHillProfile, 181, 111, 80) == 0 && panel.raisedAt == dayEnd(8));
  CHECK(addProfileDay(panel, 9, kHillProfile, 181, 111, 0) == CHANGE_WEAK_ENDED && panel.raisedAt == dayEnd(8));
  // Taken out and entered again higher, as with a bigger panel: the days held up to the day that
  // brings it begin no weak, and those after it do.
  CHECK(addProfileDay(panel, 10, kHillProfile, 181, 111, 140) == 0 && panel.raisedAt == dayEnd(9));
  CHECK(addProfileDay(panel, 11, kHillProfile, 181, 111, 140) == 0);
  CHECK(addProfileDay(panel, 12, kHillProfile, 181, 111, 140) == CHANGE_WEAK_BEGAN);
}

// The mark of a rise goes through the server's file, so that a restart within the two weeks after
// it begins no weak from the days before it either: the panel read back judges the days that follow
// as the one kept in RAM does. A line without it would have weak said at once.
static void testRaisedAtThroughTheFile() {
  static const char *const kHungry = "..............013457899999988654210.............";
  static const char *const kOvercast = "..............012456789999987654210.............";
  static const char *const kFull = "...........023589765433322222222222222210.......";
  ClientPanel kept = emptyPanel();
  for (int day = 0; day < 14; ++day) addProfileDay(kept, day, kHungry, 554, 353, 70);
  kept.told(OWED_ALL);
  addProfileDay(kept, 14, kOvercast, 297, 184, 140);
  CHECK(kept.raisedAt == dayEnd(13) && (kept.verdicts & VERDICT_WEAK) == 0);
  char line[CLIENT_LINE_MAX + 1];
  char uid[CLIENT_ID_MAX + 1];
  CHECK(writeClientLine("dev:860000000000004", kept, line, sizeof(line)) > 0);
  char head[64];
  snprintf(head, sizeof(head), ",140,0,0,0,%lu,", (unsigned long)dayEnd(13));
  CHECK(strstr(line, head) != nullptr);
  ClientPanel restarted;
  memset(&restarted, 0x77, sizeof(restarted));
  CHECK(readClientLine(line, uid, sizeof(uid), &restarted) && samePanel(restarted, kept));
  CHECK(restarted.raisedAt == dayEnd(13));
  ClientPanel without = restarted;
  without.raisedAt = 0;
  for (int day = 15; day < 29; ++day) {
    const uint16_t inRam = addProfileDay(kept, day, kFull, 562, 303, 140);
    CHECK(addProfileDay(restarted, day, kFull, 562, 303, 140) == inRam && samePanel(restarted, kept));
    CHECK((restarted.verdicts & VERDICT_WEAK) == 0);
    const uint16_t changes = addProfileDay(without, day, kFull, 562, 303, 140);
    CHECK((changes & CHANGE_WEAK_BEGAN) == (day == 15 ? CHANGE_WEAK_BEGAN : 0));
  }
}

// Weak held by days read a little over half its rated power (35.1, 36.0 or 38.4 W of 70 W, under
// WEAK_END_PERCENT), then two weeks of days of which none is read, under snow or without a profile:
// it is held, and its words with no day read are true of that best as of one under half, on the
// site page, in the daily email's line and in the email still owed. (Before, they said that it
// gave under half its rated power at its best.)
static void testWeakOverHalfThenNothingRead() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  char status[512];
  char want[VERDICT_ALERT_TEXT_MAX];
  const uint16_t kOverHalf[] = {351, 360, 384};
  for (size_t b = 0; b < sizeof(kOverHalf) / sizeof(kOverHalf[0]); ++b) {
    for (int snow = 0; snow < 2; ++snow) {
      for (int sent = 0; sent < 2; ++sent) {
        ClientPanel panel = emptyPanel();
        for (int day = 0; day < 3; ++day) addProfileDay(panel, day, kHillProfile, 349, 250, 70);
        for (int day = 3; day < 6; ++day) {
          CHECK(addProfileDay(panel, day, kHillProfile, kOverHalf[b], 250, 70) == 0);
        }
        Reading r = readDays(panel.strip, 70);
        CHECK(panel.verdicts == VERDICT_WEAK && panel.owed == OWED_WEAK);
        CHECK(r.bestWTenths == kOverHalf[b] && !r.below);
        if (sent != 0) {
          panel.told(OWED_WEAK);
        }
        uint16_t lastSeen = 0;
        CHECK(weakWordsHold(panel, &lastSeen) && lastSeen == kOverHalf[b]);
        for (int day = 6; day < 20; ++day) {
          const uint16_t changes = snow != 0 ? addSnowDay(panel, day, 70) : addWeakPlainDay(panel, day, 70);
          CHECK(changes == 0 && panel.verdicts == VERDICT_WEAK && weakWordsHold(panel, &lastSeen));
        }
        r = readDays(panel.strip, 70);
        CHECK(r.profiledDays == 0 && panel.owed == (sent != 0 ? 0 : OWED_WEAK));
        verdictText(panel, VERDICT_ALL, text, sizeof(text));
        CHECK_TEXT(text, kHeldWeakWords);
        CHECK(strstr(text, "under half") == nullptr);
        statusText(panel, status, sizeof(status));
        snprintf(want, sizeof(want), "\"vd\":1,\"txt\":\"%s\",\"lbl\":70}", kHeldWeakWords);
        CHECK(strstr(status, want) != nullptr && strstr(status, "\"pk\"") == nullptr);
        if (snow == 0) {
          // Under snow the daily email's line tells of the day without sun instead.
          CHECK(describeAttention(panel, text, sizeof(text)));
          CHECK_TEXT(text, kHeldWeakWords);
        }
        describeVerdictAlert(panel, VERDICT_WEAK, "North", 0, alert, sizeof(alert));
        snprintf(want, sizeof(want),
                 "North: %s. Look for dirt or damage on the panel, a failed bypass diode or a poor connection, and "
                 "check the label figures in the client's settings.",
                 kHeldWeakWords);
        CHECK_TEXT(alert, want);
      }
    }
  }
}

// ---------------------------------------------------------------------------------------------
// What a file line may say
// ---------------------------------------------------------------------------------------------

static void testFileLineWeakWithMargin() {
  ClientPanel read;
  // Weak and the margin never go together (testBatteryFile() has the margin with too small): the
  // margin gives way to weak (judgeBattery(), testMarginHeldThroughDaysThatShowNothing()).
  CHECK(!readHeadAndDay("2,0,0,1796371260,0,0,33,70,0,1,12,0,0,0,1796371200,0,0,0,1796371200,0", nullptr, &read));
  CHECK(empty(read) && read.verdicts == 0);
  // The margin with shade is read.
  CHECK(readHeadAndDay("2,0,0,1796371260,0,0,36,0,0,1,12,0,0,0,0,0,1796371200,0,1796371200,0", nullptr, &read));
  CHECK(read.verdicts == (VERDICT_MARGIN | VERDICT_SHADE));
}
