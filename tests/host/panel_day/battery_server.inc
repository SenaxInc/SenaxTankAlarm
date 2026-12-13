// Host tests for the server's side of the battery's settings in TankAlarm_PanelDay.h: the
// settings it reads (readSettings()), the site's use that the daily reports carry (DayMark::useWh,
// useOf()), the three rules (judgeBattery(): too big, a panel that barely keeps up, little
// backup), their bits, statuses, file line and words.
//
// Included by panel_day_test.cpp after its own helpers, whose names it uses: markOf(),
// profileDay(), dayEnd(), readDayText(), readClientText(), readHeadAndDay(), clientText(),
// samePanel(), statusText(), plainAscii(), makeProfile(), the profiles (kHillProfile,
// kTableProfile, kNotchProfile, kThreeDips) and kLongestSite.

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

static Settings settingsOf(uint16_t labelW, uint16_t ah, uint8_t type, uint8_t volts) {
  Settings s;
  memset(&s, 0, sizeof(s));
  s.labelW = labelW;
  s.batteryAh = ah;
  s.batteryType = type;
  s.nominalV = volts;
  return s;
}

// The field: a KC70 (70 W) on a YELLOWTOP D31T, 75 Ah AGM at 12 V.
static Settings fieldSettings() { return settingsOf(70, 75, BATTERY_TYPE_AGM, 12); }

static ClientPanel emptyPanel() {
  ClientPanel panel;
  memset(&panel, 0, sizeof(panel));
  return panel;
}

// A day of `prof` with the site's use as a daily report's "use" gives it, Wh.
static DayMark useDay(int day, const char *prof, uint16_t peakWTenths, uint16_t wattHours, uint16_t useWh) {
  DayMark m = profileDay(day, prof, peakWTenths, wattHours);
  m.useWh = useWh;
  return m;
}

// A day without a profile, with the site's use.
static DayMark usePlain(int day, uint16_t useWh) {
  DayMark m = markOf(dayEnd(day), 1440, 600);
  m.useWh = useWh;
  return m;
}

// Adds a day against `s`, and gives what it changed.
static uint16_t addWith(ClientPanel &panel, const DayMark &m, const Settings &s) {
  uint16_t changes = 0xFFFF;
  CHECK(panel.addDay(m, 0, &changes, s));
  return changes;
}

// What rule 1 says of `s` alone: VERDICT_BIG, VERDICT_BIG_NEAR or 0.
static uint8_t sizeSaid(const Settings &s) {
  Strip none;
  memset(&none, 0, sizeof(none));
  Reading nothing;
  memset(&nothing, 0, sizeof(nothing));
  return judgeBattery(0, none, s, 0, nothing);
}

static bool isSettings(const Settings &s, uint16_t labelW, uint16_t ah, uint8_t type, uint8_t volts) {
  return s.labelW == labelW && s.batteryAh == ah && s.batteryType == type && s.nominalV == volts;
}

static Settings settingsText(const char *json) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
  return readSettings(doc.as<JsonVariantConst>());
}

// "{"batteryConfig":{<inside>}}" read.
static Settings batteryText(const char *inside) {
  char json[160];
  snprintf(json, sizeof(json), "{\"batteryConfig\":{%s}}", inside);
  return settingsText(json);
}

static void verdictText(const ClientPanel &panel, uint8_t which, char *out, size_t size) {
  memset(out, 0x7F, size);
  out[0] = '\0';
  describeVerdicts(panel, which, -360, out, size);
}

// ---------------------------------------------------------------------------------------------
// The day's use, from the report to a day's figure
// ---------------------------------------------------------------------------------------------

static void testReadDayUse() {
  DayMark m;
  uint16_t dark = 0;
  // No "use": the day has no figure.
  CHECK(readDayText("{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9}", kDay0, &m, &dark));
  CHECK(m.useWh == 0 && usePerDay(m) == 0);
  // Wh to tenths, kept as whole ones, rounded; a figure of nothing is 1, so that the day has it.
  struct Use {
    const char *use;
    uint16_t wh;
  };
  const Use kUses[] = {{"28.4", 28},   {"28.5", 29},       {"39", 39},           {"0", 1},          {"0.4", 1},
                       {"0.5", 1},     {"1.4", 1},         {"1.5", 2},           {"65534.4", 65534}, {"65534.5", 65535},
                       {"65535", 65535}, {"65536", 65535}, {"480000", 65535}};
  char json[160];
  for (size_t i = 0; i < sizeof(kUses) / sizeof(kUses[0]); ++i) {
    snprintf(json, sizeof(json), "{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9,\"use\":%s}", kUses[i].use);
    memset(&m, 0x77, sizeof(m));
    CHECK(readDayText(json, kDay0, &m, &dark));
    CHECK(m.useWh == kUses[i].wh);
    if (m.useWh != kUses[i].wh) {
      printf("  use %s: %u\n", kUses[i].use, (unsigned)m.useWh);
    }
  }
  // Not an energy: no figure, and the day is taken all the same, as one with a profile that is
  // not one is.
  const char *const kBadUses[] = {"-0.1", "-1", "480000.5", "1e9", "\"28\"", "null", "true", "[28]", "{}"};
  for (size_t i = 0; i < sizeof(kBadUses) / sizeof(kBadUses[0]); ++i) {
    snprintf(json, sizeof(json), "{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9,\"use\":%s}", kBadUses[i]);
    memset(&m, 0x77, sizeof(m));
    CHECK(readDayText(json, kDay0, &m, &dark));
    CHECK(m.useWh == 0 && m.seenMin == 1440 && m.sunMin == 600 && m.bestWTenths == 549);
  }
  // A day too long for its minutes keeps its share of use, as of sun, and 1 at the least.
  CHECK(readDayText("{\"seen\":131070,\"sun\":65535,\"vMax\":19.2,\"wMax\":54.9,\"use\":1000}", kDay0, &m, &dark));
  CHECK(m.seenMin == 65535 && m.sunMin == 32767 && m.useWh == 500);
  CHECK(usePerDay(m) == 11);
  CHECK(readDayText("{\"seen\":100000,\"sun\":0,\"vMax\":19.2,\"wMax\":54.9,\"use\":1000}", kDay0, &m, &dark));
  CHECK(m.useWh == 655);
  CHECK(readDayText("{\"seen\":100000,\"sun\":0,\"vMax\":19.2,\"wMax\":54.9,\"use\":1}", kDay0, &m, &dark));
  CHECK(m.useWh == 1);
  CHECK(readDayText("{\"seen\":65536,\"sun\":0,\"vMax\":19.2,\"wMax\":54.9,\"use\":65536}", kDay0, &m, &dark));
  CHECK(m.useWh == 65535);
  // Up to 0xFFFF minutes the figure is not scaled.
  CHECK(readDayText("{\"seen\":65535,\"sun\":0,\"vMax\":19.2,\"wMax\":54.9,\"use\":1000}", kDay0, &m, &dark));
  CHECK(m.useWh == 1000);
  // A use without a profile, and a profile without a use: each is the day's own.
  CHECK(readDayText("{\"seen\":1440,\"sun\":600,\"vMax\":19.2,\"wMax\":54.9,\"use\":39,"
                    "\"pk\":55.5,\"wh\":300,\"prof\":\"................0123456789876543210.............\"}",
                    kDay0, &m, &dark));
  CHECK(m.useWh == 39 && profiled(m) && m.wattHours == 300);
}

static void testUsePerDay() {
  DayMark m = markOf(dayEnd(0), 1440, 600);
  CHECK(usePerDay(m) == 0);
  m.useWh = 40;
  CHECK(usePerDay(m) == 40);
  // Per 24 hours covered, rounded half up.
  m.seenMin = 720;
  CHECK(usePerDay(m) == 80);
  m.seenMin = 1200;
  m.useWh = 33;
  CHECK(usePerDay(m) == 40);  // 39.6
  m.seenMin = 2880;
  m.useWh = 3;
  CHECK(usePerDay(m) == 2);  // 1.5
  m.seenMin = 2881;
  CHECK(usePerDay(m) == 1);  // just under 1.5
  // 1 at the least, and capped.
  m.seenMin = 65535;
  m.useWh = 1;
  CHECK(usePerDay(m) == 1);
  m.seenMin = 1439;
  m.useWh = 65535;
  CHECK(usePerDay(m) == 65535);
  m.seenMin = 1;
  CHECK(usePerDay(m) == 65535);
  // Nothing covered: no figure.
  m.seenMin = 0;
  CHECK(usePerDay(m) == 0);
}

// ---------------------------------------------------------------------------------------------
// The settings
// ---------------------------------------------------------------------------------------------

static void testReadSettings() {
  // The field, as the config page saves it.
  CHECK(isSettings(settingsText("{\"solarPanel\":{\"model\":\"Kyocera KC70\",\"watts\":70,\"count\":1},"
                                "\"batteryConfig\":{\"enabled\":true,\"batteryType\":1,\"nominalVoltage\":12,"
                                "\"capacityAh\":75,\"model\":\"YELLOWTOP D31T\"}}"),
                   70, 75, BATTERY_TYPE_AGM, 12));
  // Without a battery block there is no battery (the client takes AGM at 12 V for its alarms,
  // without watching it); the label is read as ever.
  CHECK(isSettings(settingsText("{\"solarPanel\":{\"watts\":70}}"), 70, 0, 0, 0));
  CHECK(isSettings(settingsText("{\"solarPanel\":{\"watts\":35,\"count\":2}}"), 70, 0, 0, 0));
  CHECK(isSettings(settingsText("{}"), 0, 0, 0, 0));
  CHECK(isSettings(settingsText("{\"batteryConfig\":true}"), 0, 0, 0, 0));
  CHECK(isSettings(settingsText("{\"batteryConfig\":[1,12,75]}"), 0, 0, 0, 0));
  CHECK(isSettings(settingsText("[]"), 0, 0, 0, 0));
  CHECK(isSettings(settingsText("null"), 0, 0, 0, 0));
  // An empty block: AGM at 12 V, as the client takes it, and no capacity.
  CHECK(isSettings(batteryText(""), 0, 0, BATTERY_TYPE_AGM, 12));
  // Enabled unless it is the boolean false. A battery that is not watched has no kind: nothing is
  // judged of it.
  CHECK(isSettings(batteryText("\"enabled\":false,\"batteryType\":2,\"nominalVoltage\":24,\"capacityAh\":75"), 0, 75, 0,
                   24));
  CHECK(isSettings(batteryText("\"enabled\":true,\"batteryType\":2"), 0, 0, BATTERY_TYPE_FLOODED, 12));
  CHECK(isSettings(batteryText("\"enabled\":0,\"batteryType\":2"), 0, 0, BATTERY_TYPE_FLOODED, 12));
  CHECK(isSettings(batteryText("\"enabled\":\"false\",\"batteryType\":2"), 0, 0, BATTERY_TYPE_FLOODED, 12));
  CHECK(isSettings(batteryText("\"enabled\":null,\"batteryType\":2"), 0, 0, BATTERY_TYPE_FLOODED, 12));
  // The kinds 1 to 8 are kept; none (0) and any other are none. Not a whole number: AGM.
  char inside[64];
  for (int type = 0; type <= 8; ++type) {
    snprintf(inside, sizeof(inside), "\"batteryType\":%d", type);
    CHECK(batteryText(inside).batteryType == type);
  }
  CHECK(batteryText("\"batteryType\":9").batteryType == 0);
  CHECK(batteryText("\"batteryType\":-1").batteryType == 0);
  CHECK(batteryText("\"batteryType\":257").batteryType == 0);
  CHECK(batteryText("\"batteryType\":1.5").batteryType == BATTERY_TYPE_AGM);
  CHECK(batteryText("\"batteryType\":\"2\"").batteryType == BATTERY_TYPE_AGM);
  CHECK(batteryText("\"batteryType\":null").batteryType == BATTERY_TYPE_AGM);
  // 12 V or 24 V; 12 when it is not a whole number; any other is none.
  CHECK(batteryText("\"nominalVoltage\":12").nominalV == 12);
  CHECK(batteryText("\"nominalVoltage\":24").nominalV == 24);
  CHECK(batteryText("\"nominalVoltage\":0").nominalV == 0);
  CHECK(batteryText("\"nominalVoltage\":36").nominalV == 0);
  CHECK(batteryText("\"nominalVoltage\":48").nominalV == 0);
  CHECK(batteryText("\"nominalVoltage\":-12").nominalV == 0);
  CHECK(batteryText("\"nominalVoltage\":268").nominalV == 0);
  CHECK(batteryText("\"nominalVoltage\":24.5").nominalV == 12);
  CHECK(batteryText("\"nominalVoltage\":\"24\"").nominalV == 12);
  CHECK(batteryText("\"nominalVoltage\":null").nominalV == 12);
  // The capacity: a whole number of Ah from 1 to BATTERY_AH_MAX.
  CHECK(batteryText("\"capacityAh\":75").batteryAh == 75);
  CHECK(batteryText("\"capacityAh\":1").batteryAh == 1);
  CHECK(batteryText("\"capacityAh\":5000").batteryAh == 5000);
  CHECK(batteryText("\"capacityAh\":0").batteryAh == 0);
  CHECK(batteryText("\"capacityAh\":5001").batteryAh == 0);
  CHECK(batteryText("\"capacityAh\":70075").batteryAh == 0);
  CHECK(batteryText("\"capacityAh\":75.5").batteryAh == 0);
  CHECK(batteryText("\"capacityAh\":\"75\"").batteryAh == 0);
  CHECK(batteryText("\"capacityAh\":-75").batteryAh == 0);
  CHECK(batteryText("\"capacityAh\":null").batteryAh == 0);
  CHECK(BATTERY_AH_MAX == 5000 && BATTERY_MODEL_MAX == 40);
}

// ---------------------------------------------------------------------------------------------
// Rule 1: the battery's size against its panel
// ---------------------------------------------------------------------------------------------

static void testChargeRate() {
  // The field: 3.7 A at a clear noon, C/20 (20.18 before rounding): on the big side.
  const Settings field = fieldSettings();
  CHECK(noonTenths(field) == 37);
  CHECK(chargeRate(field) == 20);
  CHECK(sizeSaid(field) == VERDICT_BIG_NEAR);
  // The figures that the words give: C/20 (3.8 A) with 71 W of panel, C/12 (6.3 A) with 118 W,
  // and for a flooded battery C/10 (7.5 A) with 142 W.
  CHECK(rateTenths(75, LEAST_RATE) == 38 && rateWatts(field, LEAST_RATE) == 71);
  CHECK(rateTenths(75, GOOD_RATE) == 63 && rateWatts(field, GOOD_RATE) == 118);
  CHECK(rateTenths(75, GOOD_RATE_FLOODED) == 75 && rateWatts(field, GOOD_RATE_FLOODED) == 142);
  CHECK(rateTenths(75, 0) == 0 && rateWatts(field, 0) == 0);
  // 150 Ah on the KC70: C/40, too big. 142 W would give C/20 (7.5 A), 236 W C/12 (12.5 A).
  const Settings big = settingsOf(70, 150, BATTERY_TYPE_AGM, 12);
  CHECK(noonTenths(big) == 37 && chargeRate(big) == 40 && sizeSaid(big) == VERDICT_BIG);
  CHECK(rateWatts(big, LEAST_RATE) == 142 && rateTenths(150, LEAST_RATE) == 75);
  CHECK(rateWatts(big, GOOD_RATE) == 236 && rateTenths(150, GOOD_RATE) == 125);
  // 50 W on 75 Ah: 2.6 A, C/28.
  const Settings small = settingsOf(50, 75, BATTERY_TYPE_AGM, 12);
  CHECK(noonTenths(small) == 26 && chargeRate(small) == 28 && sizeSaid(small) == VERDICT_BIG);
  CHECK(rateWatts(small, LEAST_RATE) == 71 && rateWatts(small, GOOD_RATE) == 118);
  // 20 W on 35 Ah: 1.0 A, C/33. 33 W gives C/20 (1.8 A), 55 W C/12 (3.0 A).
  const Settings tiny = settingsOf(20, 35, BATTERY_TYPE_AGM, 12);
  CHECK(noonTenths(tiny) == 10 && chargeRate(tiny) == 33 && sizeSaid(tiny) == VERDICT_BIG);
  CHECK(rateWatts(tiny, LEAST_RATE) == 33 && rateTenths(35, LEAST_RATE) == 18);
  CHECK(rateWatts(tiny, GOOD_RATE) == 55 && rateTenths(35, GOOD_RATE) == 30);
  // Two 70 W panels on 75 Ah at 24 V: 3.7 A, C/20, the note. 142 W for C/20, 236 W for C/12.
  const Settings two = settingsOf(140, 75, BATTERY_TYPE_AGM, 24);
  CHECK(noonTenths(two) == 37 && chargeRate(two) == 20 && sizeSaid(two) == VERDICT_BIG_NEAR);
  CHECK(rateWatts(two, LEAST_RATE) == 142 && rateWatts(two, GOOD_RATE) == 236);
  // The field's battery at 24 V on one panel: twice the rate, too big.
  CHECK(chargeRate(settingsOf(70, 75, BATTERY_TYPE_AGM, 24)) == 40);
  CHECK(noonTenths(settingsOf(70, 75, BATTERY_TYPE_AGM, 24)) == 18);
  // 100 W on 100 Ah of LiFePO4: 5.3 A, C/19, not judged (lithium needs no least rate).
  const Settings lithium = settingsOf(100, 100, BATTERY_TYPE_LIFEPO4, 12);
  CHECK(noonTenths(lithium) == 53 && chargeRate(lithium) == 0 && sizeSaid(lithium) == 0);

  // The lines, after rounding half up: C/12.48 is C/12, nothing; C/12.5 is C/13, the note.
  CHECK(chargeRate(settingsOf(1160, 769, BATTERY_TYPE_AGM, 12)) == 12);
  CHECK(sizeSaid(settingsOf(1160, 769, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(chargeRate(settingsOf(1160, 770, BATTERY_TYPE_AGM, 12)) == 13);
  CHECK(sizeSaid(settingsOf(1160, 770, BATTERY_TYPE_AGM, 12)) == VERDICT_BIG_NEAR);
  // C/20.49 is C/20, the note; C/20.5 is C/21, too big.
  CHECK(chargeRate(settingsOf(2900, 3156, BATTERY_TYPE_AGM, 12)) == 20);
  CHECK(sizeSaid(settingsOf(2900, 3156, BATTERY_TYPE_AGM, 12)) == VERDICT_BIG_NEAR);
  CHECK(chargeRate(settingsOf(2900, 3157, BATTERY_TYPE_AGM, 12)) == 21);
  CHECK(sizeSaid(settingsOf(2900, 3157, BATTERY_TYPE_AGM, 12)) == VERDICT_BIG);
  // A flooded battery is on the big side from C/11 (10.5 rounds up), the others from C/13.
  CHECK(chargeRate(settingsOf(2900, 1616, BATTERY_TYPE_FLOODED, 12)) == 10);
  CHECK(sizeSaid(settingsOf(2900, 1616, BATTERY_TYPE_FLOODED, 12)) == 0);
  CHECK(chargeRate(settingsOf(2900, 1617, BATTERY_TYPE_FLOODED, 12)) == 11);
  CHECK(sizeSaid(settingsOf(2900, 1617, BATTERY_TYPE_FLOODED, 12)) == VERDICT_BIG_NEAR);
  CHECK(sizeSaid(settingsOf(2900, 1617, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(sizeSaid(settingsOf(2900, 3156, BATTERY_TYPE_FLOODED, 12)) == VERDICT_BIG_NEAR);
  CHECK(sizeSaid(settingsOf(2900, 3157, BATTERY_TYPE_FLOODED, 12)) == VERDICT_BIG);
  // GEL and SLA are lead-acid too.
  CHECK(sizeSaid(settingsOf(70, 150, BATTERY_TYPE_GEL, 12)) == VERDICT_BIG);
  CHECK(sizeSaid(settingsOf(70, 150, BATTERY_TYPE_SLA, 12)) == VERDICT_BIG);
  CHECK(sizeSaid(settingsOf(70, 75, BATTERY_TYPE_SLA, 12)) == VERDICT_BIG_NEAR);
  CHECK(nearRate(settingsOf(70, 75, BATTERY_TYPE_GEL, 12)) == 13);
  CHECK(goodRate(settingsOf(70, 75, BATTERY_TYPE_GEL, 12)) == 12);
  CHECK(nearRate(settingsOf(70, 75, BATTERY_TYPE_FLOODED, 12)) == 11);
  CHECK(goodRate(settingsOf(70, 75, BATTERY_TYPE_FLOODED, 12)) == 10);

  // The largest figures, without overflow: 5000 Ah at 24 V on 1 W is C/188312; 1 Ah on 20000 W is
  // C/0, no rate.
  const Settings huge = settingsOf(1, 5000, BATTERY_TYPE_AGM, 24);
  CHECK(chargeRate(huge) == 188312 && noonTenths(huge) == 0 && sizeSaid(huge) == VERDICT_BIG);
  CHECK(rateWatts(huge, LEAST_RATE) == 9416 && rateWatts(huge, GOOD_RATE) == 15693);
  CHECK(rateWatts(huge, GOOD_RATE_FLOODED) == 18832);
  CHECK(rateTenths(5000, LEAST_RATE) == 2500 && rateTenths(5000, GOOD_RATE) == 4167);
  CHECK(chargeRate(settingsOf(65535, 5000, BATTERY_TYPE_AGM, 24)) == 3);
  CHECK(noonTenths(settingsOf(65535, 5000, BATTERY_TYPE_AGM, 12)) == 34801);
  const Settings bright = settingsOf(20000, 1, BATTERY_TYPE_AGM, 12);
  CHECK(chargeRate(bright) == 0 && noonTenths(bright) == 10620 && sizeSaid(bright) == 0);

  // Nothing is judged of the size of a battery that is not lead-acid, of one without a known
  // voltage, capacity or label.
  const uint8_t kNotLeadAcid[] = {0, BATTERY_TYPE_LIFEPO4, BATTERY_TYPE_LI_ION, BATTERY_TYPE_LIPO, BATTERY_TYPE_CUSTOM,
                                  9, 255};
  for (size_t i = 0; i < sizeof(kNotLeadAcid); ++i) {
    CHECK(chargeRate(settingsOf(70, 150, kNotLeadAcid[i], 12)) == 0);
    CHECK(sizeSaid(settingsOf(70, 150, kNotLeadAcid[i], 12)) == 0);
  }
  CHECK(chargeRate(settingsOf(70, 150, BATTERY_TYPE_AGM, 0)) == 0 && noonTenths(settingsOf(70, 150, 1, 0)) == 0);
  CHECK(chargeRate(settingsOf(70, 150, BATTERY_TYPE_AGM, 36)) == 0 && noonTenths(settingsOf(70, 150, 1, 36)) == 0);
  CHECK(chargeRate(settingsOf(0, 150, BATTERY_TYPE_AGM, 12)) == 0 && noonTenths(settingsOf(0, 150, 1, 12)) == 0);
  CHECK(chargeRate(settingsOf(70, 0, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(chargeRate(settingsOf(70, 5001, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(sizeSaid(settingsOf(70, 0, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(sizeSaid(settingsOf(0, 150, BATTERY_TYPE_AGM, 12)) == 0);
}

// The size of a battery through the panel: from the settings of each day taken.
static void testBigBattery() {
  // The field: the note, which begins and ends nothing, is owed nothing, and is no status. The
  // settings are kept as the ones last judged against.
  ClientPanel panel = emptyPanel();
  CHECK(addWith(panel, profileDay(0, kTableProfile, 555, 300), fieldSettings()) == 0);
  CHECK(panel.verdicts == VERDICT_BIG_NEAR && panel.owed == 0 && panel.status() == STATUS_OK);
  CHECK(panel.labelW == 70 && panel.batteryAh == 75 && panel.batteryType == BATTERY_TYPE_AGM && panel.nominalV == 12);
  CHECK(isSettings(panel.settings(), 70, 75, BATTERY_TYPE_AGM, 12));
  // 150 Ah from the next day on: too big, owed, and its status.
  const Settings big = settingsOf(70, 150, BATTERY_TYPE_AGM, 12);
  CHECK(addWith(panel, profileDay(1, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN);
  CHECK(panel.verdicts == VERDICT_BIG && panel.owed == OWED_BIG && panel.status() == STATUS_BIG);
  CHECK(panel.alertAt(alertKind(OWED_BIG)) == dayEnd(1));
  CHECK_TEXT(statusName(panel.status()), "bigBattery");
  // The same day again changes nothing, and neither does the next one.
  const ClientPanel before = panel;
  CHECK(addWith(panel, profileDay(1, kTableProfile, 555, 300), big) == 0);
  CHECK(samePanel(panel, before));
  CHECK(addWith(panel, profileDay(2, kTableProfile, 555, 300), big) == 0 && panel.owed == OWED_BIG);
  panel.told(OWED_BIG);
  CHECK(panel.owed == 0 && panel.verdicts == VERDICT_BIG);
  // Back to 75 Ah: it ends, and the note is said.
  CHECK(addWith(panel, profileDay(3, kTableProfile, 555, 300), fieldSettings()) == CHANGE_BIG_ENDED);
  CHECK(panel.verdicts == VERDICT_BIG_NEAR && panel.owed == 0 && panel.status() == STATUS_OK);
  // Said again, and ended before it was told: the owed alert is taken back.
  CHECK(addWith(panel, profileDay(4, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN && panel.owed == OWED_BIG);
  CHECK(addWith(panel, profileDay(5, kTableProfile, 555, 300), settingsOf(70, 150, BATTERY_TYPE_LIFEPO4, 12)) ==
        CHANGE_BIG_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0);
  // From nothing to too big, and from too big to nothing at all (no settings).
  CHECK(addWith(panel, profileDay(6, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN);
  CHECK(addWith(panel, profileDay(7, kTableProfile, 555, 300), Settings()) == CHANGE_BIG_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0 && isSettings(panel.settings(), 0, 0, 0, 0));
  // From the note to nothing: no change either.
  CHECK(addWith(panel, profileDay(8, kTableProfile, 555, 300), fieldSettings()) == 0);
  CHECK(panel.verdicts == VERDICT_BIG_NEAR);
  CHECK(addWith(panel, profileDay(9, kTableProfile, 555, 300), settingsOf(0, 75, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(panel.verdicts == 0 && panel.owed == 0);
  // An alarm note changes nothing of it.
  CHECK(addWith(panel, profileDay(10, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN);
  CHECK(panel.say(dayEnd(10) + 60, 27) && panel.verdicts == VERDICT_BIG && panel.status() == STATUS_NO_SUN);
}

// The day that began what an alert tells of (ClientPanel::alertAt()), of which the server makes the
// alert's email id, so that every try at the email has one id: kept while it is said, from the day
// taken that began it, a late one too, and taken back as it ends.
static void testAlertDays() {
  // The alert of kind k is owed as the bit 1 << k, and tells of its verdict.
  const uint8_t kVerdicts[] = {0,           VERDICT_WEAK,   VERDICT_SMALL, VERDICT_SHADE,
                               VERDICT_BIG, VERDICT_MARGIN, VERDICT_BACKUP};
  CHECK(ALERT_KINDS == sizeof(kVerdicts));
  for (uint8_t kind = 0; kind < ALERT_KINDS; ++kind) {
    CHECK(alertKind((uint8_t)(1U << kind)) == kind && VERDICT_OF_ALERT[kind] == kVerdicts[kind]);
  }
  // Each verdict keeps its own day, and none of another's.
  for (uint8_t kind = 1; kind < ALERT_KINDS; ++kind) {
    ClientPanel panel = emptyPanel();
    const uint8_t owes = (uint8_t)(1U << kind);
    panel.verdicts = kVerdicts[kind];
    CHECK(panel.verdictStep(0, owes, 0x4000, 0x8000, dayEnd(3)) == 0x4000 && panel.owed == owes);
    for (uint8_t other = 0; other < ALERT_KINDS; ++other) {
      CHECK(panel.alertAt(other) == (other == kind ? dayEnd(3) : 0));
    }
    // Said on, it keeps the day that began it; it ends, and has none.
    CHECK(panel.verdictStep(kVerdicts[kind], owes, 0x4000, 0x8000, dayEnd(4)) == 0 && panel.alertAt(kind) == dayEnd(3));
    panel.verdicts = 0;
    CHECK(panel.verdictStep(kVerdicts[kind], owes, 0x4000, 0x8000, dayEnd(5)) == 0x8000);
    CHECK(panel.owed == 0 && panel.alertAt(kind) == 0);
  }
  // No kind past the last.
  ClientPanel all = emptyPanel();
  all.dropAt = 1;
  for (uint8_t k = 0; k + 1U < ALERT_KINDS; ++k) all.verdictAt[k] = (uint32_t)(k + 2U);
  all.raisedAt = 99;
  for (uint8_t kind = 0; kind < ALERT_KINDS; ++kind) CHECK(all.alertAt(kind) == kind + 1U);
  CHECK(all.alertAt(ALERT_KINDS) == 0 && all.alertAt(255) == 0);

  // Through the days: too big begins with day 1, ...
  ClientPanel panel = emptyPanel();
  const Settings big = settingsOf(70, 150, BATTERY_TYPE_AGM, 12);
  CHECK(addWith(panel, profileDay(0, kTableProfile, 555, 300), fieldSettings()) == 0);
  CHECK(addWith(panel, profileDay(1, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN);
  CHECK(panel.alertAt(alertKind(OWED_BIG)) == dayEnd(1));
  // ... and keeps that day over the days after it, the same day again, its alert told and the file.
  CHECK(addWith(panel, profileDay(2, kTableProfile, 555, 300), big) == 0);
  CHECK(addWith(panel, profileDay(1, kTableProfile, 555, 300), big) == 0);
  panel.told(OWED_BIG);
  CHECK(panel.alertAt(alertKind(OWED_BIG)) == dayEnd(1));
  char text[CLIENT_JSON_MAX + 1];
  clientText(panel, text, sizeof(text));
  ClientPanel read;
  CHECK(readClientText(text, &read) && samePanel(read, panel) && read.alertAt(alertKind(OWED_BIG)) == dayEnd(1));
  // It ends, and has none.
  CHECK(addWith(panel, profileDay(3, kTableProfile, 555, 300), fieldSettings()) == CHANGE_BIG_ENDED);
  CHECK(panel.alertAt(alertKind(OWED_BIG)) == 0);
  // A late day that begins it again: the late day's end, not the newest day's.
  CHECK(addWith(panel, profileDay(5, kTableProfile, 555, 300), fieldSettings()) == 0);
  CHECK(addWith(panel, profileDay(4, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN);
  CHECK(panel.alertAt(alertKind(OWED_BIG)) == dayEnd(4) && panel.strip.newest()->end == dayEnd(5));
  // A report that the server handles again after a restart, before the file had its day, begins it
  // again with the same day: the email keeps its id.
  CHECK(addWith(panel, profileDay(6, kTableProfile, 555, 300), fieldSettings()) == CHANGE_BIG_ENDED);
  const ClientPanel written = panel;
  CHECK(addWith(panel, profileDay(7, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN);
  ClientPanel again = written;
  CHECK(addWith(again, profileDay(7, kTableProfile, 555, 300), big) == CHANGE_BIG_BEGAN);
  CHECK(panel.alertAt(alertKind(OWED_BIG)) == dayEnd(7) && samePanel(again, panel));
}

// The figures that the server keeps of the settings it was given: only those that its file reads
// back (readClient()). Any other is taken as none, as a figure of 0 is.
static void testSettingsKept() {
  ClientPanel panel = emptyPanel();
  addWith(panel, usePlain(0, 141), settingsOf(70, 5001, BATTERY_TYPE_AGM, 12));
  CHECK(isSettings(panel.settings(), 70, 0, BATTERY_TYPE_AGM, 12) && panel.verdicts == 0);
  addWith(panel, usePlain(1, 141), settingsOf(70, 150, 9, 12));
  CHECK(isSettings(panel.settings(), 70, 150, 0, 12) && panel.verdicts == 0);
  addWith(panel, usePlain(2, 141), settingsOf(70, 150, BATTERY_TYPE_AGM, 36));
  CHECK(isSettings(panel.settings(), 70, 150, BATTERY_TYPE_AGM, 0) && panel.verdicts == 0);
  addWith(panel, usePlain(3, 141), settingsOf(65535, 5000, BATTERY_TYPE_CUSTOM, 24));
  CHECK(isSettings(panel.settings(), 65535, 5000, BATTERY_TYPE_CUSTOM, 24));
  // What it keeps, its file reads back.
  char text[CLIENT_JSON_MAX + 1];
  clientText(panel, text, sizeof(text));
  ClientPanel read;
  CHECK(readClientText(text, &read) && samePanel(read, panel));
}

// ---------------------------------------------------------------------------------------------
// The site's use
// ---------------------------------------------------------------------------------------------

static Strip useStrip(const uint16_t *uses, size_t n, int firstDay = 0) {
  Strip strip;
  memset(&strip, 0, sizeof(strip));
  for (size_t i = 0; i < n; ++i) {
    CHECK(strip.add(usePlain(firstDay + (int)i, uses[i])));
  }
  return strip;
}

static void testUseOf() {
  const Settings v12 = settingsOf(0, 0, 0, 12);  // the voltage is all that the use needs
  const Settings v24 = settingsOf(0, 0, 0, 24);
  // The charger's own draw: 10 Wh a day at 12 V, 20 at 24 V.
  CHECK(chargerOwnWh(v12) == 10 && chargerOwnWh(v24) == 20 && chargerOwnWh(settingsOf(0, 0, 0, 0)) == 0);
  CHECK(chargerOwnWh(settingsOf(0, 0, 0, 36)) == 0 && chargerOwnWh(settingsOf(0, 0, 0, 48)) == 0);
  // The median of the days measured, with the charger's draw.
  const uint16_t kOdd[] = {30, 50, 40};
  CHECK(useOf(useStrip(kOdd, 3), v12, USE_DAYS) == 50);
  CHECK(useOf(useStrip(kOdd, 3), v24, USE_DAYS) == 60);
  // Of an even number, the mean of the middle two, rounded down.
  const uint16_t kEven[] = {30, 61, 40, 50};
  CHECK(useOf(useStrip(kEven, 4), v12, USE_DAYS) == 55);
  const uint16_t kTwo[] = {30, 41};
  CHECK(useOf(useStrip(kTwo, 2), v12, 2) == 45);
  // One odd day does not move it: a long download, a day at the low voltage disconnect.
  const uint16_t kOneOdd[] = {40, 40, 900, 40, 12};
  CHECK(useOf(useStrip(kOneOdd, 5), v12, USE_DAYS) == 50);
  // At least `minDays` days measured.
  CHECK(useOf(useStrip(kTwo, 2), v12, 3) == 0);
  CHECK(useOf(useStrip(kTwo, 2), v12, 1) == 45);
  CHECK(useOf(useStrip(kTwo, 1), v12, 1) == 40);
  CHECK(useOf(useStrip(kTwo, 1), v12, 0) == 40);
  CHECK(useOf(useStrip(kTwo, 0), v12, 0) == 0);
  const uint16_t kNone[] = {0, 0, 0};
  CHECK(useOf(useStrip(kNone, 3), v12, 0) == 0 && useOf(useStrip(kNone, 3), v12, 1) == 0);
  // The days that ended within 156 hours of the newest: a day 144 hours before it counts, one
  // 168 hours before it does not; nor does one a second over the 156 hours.
  Strip strip;
  memset(&strip, 0, sizeof(strip));
  strip.add(usePlain(1, 900));
  strip.add(usePlain(7, 30));
  CHECK(useOf(strip, v12, 2) == 475);
  strip.clear();
  strip.add(usePlain(0, 900));
  strip.add(usePlain(7, 30));
  CHECK(useOf(strip, v12, 2) == 0 && useOf(strip, v12, 1) == 40);
  strip.clear();
  DayMark edge = usePlain(0, 900);
  edge.end = dayEnd(7) - 156 * kHourSec;
  strip.add(edge);
  strip.add(usePlain(7, 30));
  CHECK(useOf(strip, v12, 2) == 475);
  strip.clear();
  edge.end -= 1;
  strip.add(edge);
  strip.add(usePlain(7, 30));
  CHECK(useOf(strip, v12, 2) == 0);
  // A day that polls covered too little of, and a day without the figure, are not counted.
  strip.clear();
  DayMark short20 = usePlain(5, 900);
  short20.seenMin = JUDGED_SEEN_MIN - 1;
  strip.add(short20);
  strip.add(usePlain(6, 0));
  strip.add(usePlain(7, 30));
  CHECK(useOf(strip, v12, 1) == 40 && useOf(strip, v12, 2) == 0);
  short20.seenMin = JUDGED_SEEN_MIN;
  short20.useWh = 50;  // 60 a day
  strip.add(short20);
  CHECK(useOf(strip, v12, 2) == 55);
  // The use per 24 hours covered: 33 Wh in a day of 20 hours is 40.
  strip.clear();
  DayMark twenty = usePlain(7, 33);
  twenty.seenMin = 1200;
  strip.add(twenty);
  CHECK(useOf(strip, v12, 1) == 50);
  // Under 40 mA on a typical day is nothing on the LOAD output: 11.52 Wh at 12 V, 23.04 at 24 V.
  const uint16_t k12[] = {12, 12, 12};
  const uint16_t k11[] = {11, 11, 11};
  const uint16_t k24[] = {24, 24, 24};
  const uint16_t k23[] = {23, 23, 23};
  CHECK(useOf(useStrip(k12, 3), v12, USE_DAYS) == 22);
  CHECK(useOf(useStrip(k11, 3), v12, USE_DAYS) == 0);
  CHECK(useOf(useStrip(k24, 3), v24, USE_DAYS) == 44);
  CHECK(useOf(useStrip(k23, 3), v24, USE_DAYS) == 0);
  CHECK(useOf(useStrip(k23, 3), v12, USE_DAYS) == 33);
  // Capped, and nothing at a voltage other than 12 or 24.
  const uint16_t kMost[] = {65535, 65535, 65535};
  CHECK(useOf(useStrip(kMost, 3), v24, USE_DAYS) == 65535);
  CHECK(useOf(useStrip(kOdd, 3), settingsOf(0, 0, 0, 0), USE_DAYS) == 0);
  CHECK(useOf(useStrip(kOdd, 3), settingsOf(0, 0, 0, 36), USE_DAYS) == 0);
  // Fourteen days held: only the last week's count, and the median is of those.
  const uint16_t kFortnight[] = {500, 500, 500, 500, 500, 500, 500, 30, 30, 30, 30, 30, 30, 30};
  CHECK(useOf(useStrip(kFortnight, 14), v12, USE_DAYS) == 40);
  CHECK(USE_DAYS == 3 && USE_END_DAYS == 1 && USE_FLOOR_MA == 40 && CHARGER_OWN_MA == 35);
}

// ---------------------------------------------------------------------------------------------
// Rule 2: a panel that barely keeps up
// ---------------------------------------------------------------------------------------------

// What the judged spec's rule said before the main session's correction (C1): a day held at the
// panel's level on which the battery took all it gave, and the most energy of any day held as the
// panel's harvest.
static bool oldRuleSaysMargin(const ClientPanel &panel) {
  const Settings s = panel.settings();
  const Reading r = readDays(panel.strip, panel.labelW);
  unsigned taken = 0;
  for (uint8_t i = 0; i < panel.strip.size(); ++i) {
    const DayMark &m = panel.strip.at(i);
    if (!profiled(m)) {
      continue;
    }
    const DayShape shape = shapeOf(m);
    if (shape.kind == SHAPE_NONE || (uint32_t)m.peakWTenths * 100UL < (uint32_t)r.bestWTenths * NEAR_PERCENT) {
      continue;
    }
    if (shape.kind == SHAPE_WHOLE && (uint32_t)m.wattHours * 100UL < (uint32_t)r.mostWattHours * NEAR_WH_PERCENT) {
      continue;
    }
    if (shape.allDay) {
      ++taken;
    }
  }
  const uint16_t use = useOf(panel.strip, s, USE_DAYS);
  return batteryRules(s) && (panel.verdicts & VERDICT_SMALL) == 0 && taken >= 1 && r.mostWattHours > 0 && use > 0 &&
         daysTenths(r.mostWattHours, use) < marginTenthsOf(s);
}

// Days `from` to `to` of `prof`, each with `wh` and the use `use`, against `s`. The changes of
// each day after the first go to `changes` when it is given (one for each day).
static void addDays(ClientPanel &panel, int from, int to, const char *prof, uint16_t peak, uint16_t wh, uint16_t use,
                    const Settings &s, uint16_t *changes = nullptr) {
  for (int day = from; day <= to; ++day) {
    const uint16_t c = addWith(panel, useDay(day, prof, peak, wh, use), s);
    if (changes != nullptr) {
      changes[day - from] = c;
    }
  }
}

static void testMargin() {
  // Neither a label nor a capacity is needed.
  const Settings agm = settingsOf(0, 0, BATTERY_TYPE_AGM, 12);
  // Three days on which the battery took all the panel gave, 99 Wh each, against 30 + 10 Wh a
  // day: 2.4 days of use. Said from the third day that has the use.
  ClientPanel panel = emptyPanel();
  uint16_t changes[16];
  addDays(panel, 0, 2, kHillProfile, 555, 99, 30, agm, changes);
  CHECK(changes[0] == 0 && changes[1] == 0 && changes[2] == CHANGE_MARGIN_BEGAN);
  CHECK(panel.verdicts == VERDICT_MARGIN && panel.owed == OWED_MARGIN && panel.status() == STATUS_MARGIN);
  CHECK_TEXT(statusName(STATUS_MARGIN), "margin");
  CHECK(siteUse(panel) == 40 && marginOf(panel) == 24);
  // Once said, it holds below 2.8 days: a harvest day of 111 Wh (2.7) holds it, one of 112 (2.8)
  // ends it, and the alert that was still owed is taken back.
  CHECK(addWith(panel, useDay(3, kHillProfile, 555, 111, 30), agm) == 0 && panel.verdicts == VERDICT_MARGIN);
  CHECK(marginOf(panel) == 27);
  CHECK(addWith(panel, useDay(4, kHillProfile, 555, 112, 30), agm) == CHANGE_MARGIN_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0 && marginOf(panel) == 28 && panel.status() == STATUS_OK);
  // It begins under 2.5: 100 Wh is 2.5 days, and is not said.
  panel = emptyPanel();
  addDays(panel, 0, 6, kHillProfile, 555, 100, 30, agm);
  CHECK(panel.verdicts == 0 && marginOf(panel) == 25);
  // Custom thresholds are judged as lead-acid, and so are the other lead-acid kinds.
  const uint8_t kAsLeadAcid[] = {BATTERY_TYPE_FLOODED, BATTERY_TYPE_GEL, BATTERY_TYPE_SLA, BATTERY_TYPE_CUSTOM};
  for (size_t i = 0; i < sizeof(kAsLeadAcid); ++i) {
    const Settings s = settingsOf(0, 0, kAsLeadAcid[i], 12);
    CHECK(marginTenthsOf(s) == 25);
    panel = emptyPanel();
    addDays(panel, 0, 2, kHillProfile, 555, 99, 30, s, changes);
    CHECK(changes[2] == CHANGE_MARGIN_BEGAN && panel.verdicts == VERDICT_MARGIN);
    panel = emptyPanel();
    addDays(panel, 0, 2, kHillProfile, 555, 100, 30, s);
    CHECK(panel.verdicts == 0);
  }
  // Lithium gives back more of its charge: under 2.1 days, and held below 2.4.
  const uint8_t kLithium[] = {BATTERY_TYPE_LIFEPO4, BATTERY_TYPE_LI_ION};
  for (size_t i = 0; i < sizeof(kLithium); ++i) {
    const Settings s = settingsOf(0, 0, kLithium[i], 12);
    CHECK(marginTenthsOf(s) == 21);
    panel = emptyPanel();
    addDays(panel, 0, 2, kHillProfile, 555, 84, 30, s);
    CHECK(panel.verdicts == 0 && marginOf(panel) == 21);
    panel = emptyPanel();
    addDays(panel, 0, 2, kHillProfile, 555, 83, 30, s, changes);
    CHECK(changes[2] == CHANGE_MARGIN_BEGAN && marginOf(panel) == 20);
    CHECK(addWith(panel, useDay(3, kHillProfile, 555, 95, 30), s) == 0 && marginOf(panel) == 23);
    CHECK(addWith(panel, useDay(4, kHillProfile, 555, 96, 30), s) == CHANGE_MARGIN_ENDED && marginOf(panel) == 24);
  }
  // At 24 V the charger draws 20 Wh a day: 3 x 99 Wh against 40 + 20 is 1.6 days.
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 555, 99, 40, settingsOf(0, 0, BATTERY_TYPE_AGM, 24));
  CHECK(panel.verdicts == VERDICT_MARGIN && siteUse(panel) == 60 && marginOf(panel) == 16);
  // No rules for the battery: none, LiPo, a kind that is not one, a voltage other than 12 or 24.
  const Settings kNoRules[] = {settingsOf(0, 0, 0, 12), settingsOf(0, 0, BATTERY_TYPE_LIPO, 12),
                               settingsOf(0, 0, 9, 12), settingsOf(0, 0, BATTERY_TYPE_AGM, 0),
                               settingsOf(0, 0, BATTERY_TYPE_AGM, 36)};
  for (size_t i = 0; i < sizeof(kNoRules) / sizeof(kNoRules[0]); ++i) {
    CHECK(!batteryRules(kNoRules[i]));
    panel = emptyPanel();
    addDays(panel, 0, 6, kHillProfile, 555, 20, 500, kNoRules[i]);
    CHECK(panel.verdicts == 0 && panel.owed == 0);
  }
  CHECK(batteryRules(settingsOf(0, 0, BATTERY_TYPE_AGM, 24)));
  CHECK(batteryRules(settingsOf(0, 0, BATTERY_TYPE_CUSTOM, 12)));

  // The use no longer measured: held by one measured day of the last week, and ended when none is
  // left. (The TankAlarm was moved to the battery's posts.)
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 555, 99, 30, agm);
  CHECK(panel.verdicts == VERDICT_MARGIN);
  addDays(panel, 3, 8, kHillProfile, 555, 99, 0, agm, changes);
  for (int i = 0; i < 6; ++i) {
    CHECK(changes[i] == 0);
  }
  CHECK(panel.verdicts == VERDICT_MARGIN && siteUse(panel) == 40);
  char said[VERDICTS_TEXT_MAX];
  verdictText(panel, VERDICT_ALL, said, sizeof(said));
  CHECK(strstr(said, "covered only 2.4 days of the site's use: 99 Wh, against 40 Wh a day") != nullptr);
  CHECK(addWith(panel, useDay(9, kHillProfile, 555, 99, 0), agm) == CHANGE_MARGIN_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0 && siteUse(panel) == 0 && marginOf(panel) == 0);
  // ... and a use under the floor is not measured either: 5 Wh a day on the LOAD output.
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 555, 20, 5, agm);
  CHECK(panel.verdicts == 0 && siteUse(panel) == 0);

  // Too small says more of such a panel. With the label, five days of the last week on which the
  // battery took all: too small begins, and the margin ends at the same day, its alert taken back.
  const Settings labelled = settingsOf(70, 0, BATTERY_TYPE_AGM, 12);
  panel = emptyPanel();
  addDays(panel, 0, 4, kHillProfile, 555, 99, 30, labelled, changes);
  CHECK(changes[2] == CHANGE_MARGIN_BEGAN && changes[3] == 0);
  CHECK(changes[4] == (CHANGE_SMALL_BEGAN | CHANGE_MARGIN_ENDED));
  CHECK(panel.verdicts == VERDICT_SMALL && panel.owed == OWED_SMALL && panel.status() == STATUS_SMALL);
  CHECK(panel.alertAt(alertKind(OWED_SMALL)) == dayEnd(4) && panel.alertAt(alertKind(OWED_MARGIN)) == 0);
  // While too small is said, the margin is not.
  addDays(panel, 5, 8, kHillProfile, 555, 99, 30, labelled, changes);
  for (int i = 0; i < 4; ++i) {
    CHECK(changes[i] == 0);
  }
  CHECK(panel.verdicts == VERDICT_SMALL);
  // The margin needs days on which the battery took all the panel gave: a battery that is full by
  // mid-morning says nothing of the panel, whatever the figures.
  panel = emptyPanel();
  addDays(panel, 0, 13, kTableProfile, 555, 20, 500, agm);
  CHECK(panel.verdicts == 0 && marginOf(panel) == 0 && readDays(panel.strip, 0).sunnyDays == 14);
  CHECK(MARGIN_TENTHS == 25 && MARGIN_TENTHS_LITHIUM == 21 && END_TENTHS == 3);
}

// The harvest (C1): the best sunny day on which the battery took all the panel gave.
static void testMarginHarvest() {
  // A healthy site with a surplus. On sunny days the battery is full by early afternoon (the table:
  // the day's energy is about the day's use and the night's), and the battery takes all the panel
  // gives only on hazy days. Nothing is said: the sunny days show no harvest. The rule that the
  // correction replaced said that the panel barely keeps up.
  const Settings field = fieldSettings();
  ClientPanel panel = emptyPanel();
  for (int day = 0; day < 14; ++day) {
    if (day % 3 == 2) {
      addWith(panel, useDay(day, kHillProfile, 450, 48, 30), field);  // hazy: 81% of the best
    } else {
      addWith(panel, useDay(day, kTableProfile, 555, 50, 30), field);
    }
  }
  Reading r = readDays(panel.strip, panel.labelW);
  CHECK(r.sunnyDays == 10 && r.harvestDays == 0 && harvestOf(r) == 0 && siteUse(panel) == 40);
  CHECK(panel.verdicts == VERDICT_BIG_NEAR && panel.owed == 0);
  CHECK(oldRuleSaysMargin(panel));
  // A site that falls short: on its sunny days the battery took all the panel gave, 150 Wh
  // against 60 + 10 a day (2.1 days). Cloudy days between them keep too small from being said.
  panel = emptyPanel();
  uint16_t changes[16];
  for (int day = 0; day < 14; ++day) {
    if (day % 2 == 0) {
      changes[day] = addWith(panel, useDay(day, kHillProfile, 555, 150, 60), field);
    } else {
      changes[day] = addWith(panel, useDay(day, kHillProfile, 200, 60, 60), field);  // cloud
    }
  }
  CHECK(changes[0] == 0 && changes[1] == 0 && changes[2] == CHANGE_MARGIN_BEGAN);
  for (int day = 3; day < 14; ++day) {
    CHECK(changes[day] == 0);
  }
  r = readDays(panel.strip, panel.labelW);
  CHECK(r.sunnyDays == 7 && r.harvestDays == 7 && harvestOf(r) == 150);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_MARGIN) && marginOf(panel) == 21);
  CHECK(oldRuleSaysMargin(panel));

  // The harvest days make up at least half of the sunny days: 2 of 5 say nothing, 3 of 5 do.
  const Settings agm = settingsOf(0, 0, BATTERY_TYPE_AGM, 12);
  panel = emptyPanel();
  addDays(panel, 0, 2, kTableProfile, 555, 60, 30, agm);
  addDays(panel, 3, 4, kHillProfile, 555, 99, 30, agm);
  r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 5 && r.harvestDays == 2 && harvestOf(r) == 0 && panel.verdicts == 0);
  CHECK(r.harvestWh == 99 && marginOf(panel) == 0 && siteUse(panel) == 40);
  panel = emptyPanel();
  addDays(panel, 0, 1, kTableProfile, 555, 60, 30, agm);
  addDays(panel, 2, 4, kHillProfile, 555, 99, 30, agm, changes);
  CHECK(changes[0] == 0 && changes[1] == CHANGE_MARGIN_BEGAN && changes[2] == 0);
  r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 5 && r.harvestDays == 3 && harvestOf(r) == 99 && panel.verdicts == VERDICT_MARGIN);
  // The harvest is the best harvest day, not the best day: the table's 120 Wh is no harvest.
  addWith(panel, useDay(5, kTableProfile, 555, 120, 30), agm);
  r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 6 && r.harvestDays == 3 && r.mostWattHours == 120 && harvestOf(r) == 99);
  CHECK(panel.verdicts == VERDICT_MARGIN && marginOf(panel) == 24);
  // ... and once it is said, the harvest days need make up only a quarter of the sunny days: with
  // six more table days they are under half, 3 of 12, and it holds with the harvest of 99 Wh; the
  // next table day makes 3 of 13, under a quarter, and it ends.
  addDays(panel, 6, 11, kTableProfile, 555, 120, 30, agm, changes);
  for (int k = 0; k < 6; ++k) {
    CHECK(changes[k] == 0);
  }
  CHECK(panel.verdicts == VERDICT_MARGIN);
  r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 12 && r.harvestDays == 3 && harvestOf(r) == 0 && harvestOf(r, true) == 99);
  CHECK(marginOf(panel) == 24 && HARVEST_END_DAYS == 1 && HARVEST_END_SHARE == 4);
  CHECK(addWith(panel, useDay(12, kTableProfile, 555, 120, 30), agm) == CHANGE_MARGIN_ENDED);
  r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 13 && r.harvestDays == 3 && harvestOf(r, true) == 0 && harvestKeepsUp(r));
  CHECK(panel.verdicts == 0 && panel.owed == 0 && marginOf(panel) == 0);

  // A battery that took all the panel gave through the middle of the day and filled in the
  // afternoon: sunny days, and no harvest day, as the day's energy is not the panel's whole day.
  const char *const kFullByAfternoon = "................0123456789873222110.............";
  const DayShape afternoon = shapeOf(profileDay(0, kFullByAfternoon, 555, 60));
  CHECK(afternoon.kind == SHAPE_WHOLE && afternoon.working && !afternoon.allDay);
  panel = emptyPanel();
  addDays(panel, 0, 2, kFullByAfternoon, 555, 60, 30, agm);
  r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 3 && r.harvestDays == 0 && panel.verdicts == 0 && marginOf(panel) == 0);

  // One harvest day in a fortnight is not enough to tell, nor is one alone.
  panel = emptyPanel();
  addWith(panel, useDay(0, kHillProfile, 555, 20, 30), agm);
  addDays(panel, 1, 13, kHillProfile, 300, 20, 30, agm);  // overcast: under 90% of the best
  r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 1 && r.harvestDays == 1 && harvestOf(r) == 0 && panel.verdicts == 0);
  CHECK(HARVEST_MIN_DAYS == 2 && SUNNY_PERCENT == 90);

  // With a label, a day under WEAK_PERCENT of it is not sunny: a weak panel is the weak verdict's
  // to report. 34.9 W of a 70 W label: weak, and no margin; 35.0 W: the margin.
  const Settings labelled = settingsOf(70, 0, BATTERY_TYPE_AGM, 12);
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 349, 20, 30, labelled);
  r = readDays(panel.strip, panel.labelW);
  CHECK(r.sunnyDays == 0 && panel.verdicts == VERDICT_WEAK);
  CHECK(marginOf(panel) == 0 && siteUse(panel) == 40);
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 350, 20, 30, labelled);
  r = readDays(panel.strip, panel.labelW);
  CHECK(r.sunnyDays == 3 && r.harvestDays == 3 && panel.verdicts == VERDICT_MARGIN);
  // ... and without the label the same weak days are sunny.
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 349, 20, 30, agm);
  CHECK(readDays(panel.strip, 0).sunnyDays == 3 && panel.verdicts == VERDICT_MARGIN);
  // So with a label an overcast fortnight has no sunny day; without one its best days are sunny.
  panel = emptyPanel();
  addDays(panel, 0, 13, kHillProfile, 200, 30, 60, labelled);
  CHECK(readDays(panel.strip, panel.labelW).sunnyDays == 0 && (panel.verdicts & VERDICT_MARGIN) == 0);
  panel = emptyPanel();
  addDays(panel, 0, 13, kHillProfile, 200, 30, 60, agm);
  CHECK(readDays(panel.strip, 0).sunnyDays == 14 && panel.verdicts == VERDICT_MARGIN);

  // A sunny day: of the two weeks up to the newest day, ...
  Strip strip;
  memset(&strip, 0, sizeof(strip));
  strip.add(profileDay(0, kHillProfile, 555, 99));
  strip.add(profileDay(1, kHillProfile, 555, 99));
  strip.add(profileDay(14, kTableProfile, 555, 60));
  r = readDays(strip, 0);
  CHECK(r.sunnyDays == 3 && r.harvestDays == 2 && r.harvestWh == 99);
  strip.add(profileDay(15, kTableProfile, 555, 60));
  r = readDays(strip, 0);
  CHECK(r.sunnyDays == 3 && r.harvestDays == 1);
  // ... judged, ...
  strip.clear();
  DayMark part = profileDay(0, kHillProfile, 555, 99);
  part.seenMin = JUDGED_SEEN_MIN - 1;
  strip.add(part);
  strip.add(profileDay(1, kHillProfile, 555, 99));
  r = readDays(strip, 0);
  CHECK(r.sunnyDays == 1 && r.harvestDays == 1);
  // ... whole (a day without its start is not), ...
  strip.clear();
  char cut[SLOTS + 1];
  strip.add(profileDay(0, makeProfile(cut, '-', 20, "5678999876543210"), 555, 99));
  strip.add(profileDay(1, kHillProfile, 555, 99));
  r = readDays(strip, 0);
  CHECK(r.sunnyDays == 1 && r.harvestDays == 1);
  // ... and with 90% of the best half hour: 45.0 W of 50.0 is sunny, 44.9 W is not.
  strip.clear();
  strip.add(profileDay(0, kHillProfile, 500, 99));
  strip.add(profileDay(1, kHillProfile, 450, 99));
  strip.add(profileDay(2, kHillProfile, 449, 99));
  r = readDays(strip, 0);
  CHECK(r.sunnyDays == 2 && r.harvestDays == 2);
  // A day without a profile is none.
  strip.add(markOf(dayEnd(3), 1440, 600));
  r = readDays(strip, 0);
  CHECK(r.sunnyDays == 2 && r.harvestDays == 2);
  // The harvest is the energy of the best harvest day, capped as a day's is.
  strip.clear();
  strip.add(profileDay(0, kHillProfile, 555, 65535));
  strip.add(profileDay(1, kHillProfile, 555, 1));
  r = readDays(strip, 0);
  CHECK(harvestOf(r) == 65535);
}

// ---------------------------------------------------------------------------------------------
// Rule 2, held: the margin once said, read with fewer harvest days and held through days that
// show nothing of the harvest
// ---------------------------------------------------------------------------------------------

// An overcast day: 20 W at its best, under SUNNY_PERCENT of a clear day and WEAK_PERCENT of a
// 70 W panel, so no sunny day; not working through the middle, so no weak panel either; and
// without a notch, so that the same day again and again is no shade.
static const char *const kOvercastProfile = "................0111234589854321110.............";
// A sunny day on which the battery took all the panel gave until the early afternoon, then
// filled: no harvest day.
static const char *const kAfternoonFillProfile = "................0123456789873222110.............";

// Day `day` of an unchanged site against the field's settings (70 W, 75 Ah of AGM at 12 V), with
// 60 Wh a day on the LOAD output (70 with the charger's own): clear (150 Wh, on which the battery
// took all the panel gave: 2.1 days of the use) or overcast. The margin's begins and ends are
// counted, and what the panel owes goes out at once.
static uint16_t siteDay(ClientPanel &panel, int day, bool clear, unsigned *began, unsigned *ended) {
  const uint16_t c = clear ? addWith(panel, useDay(day, kHillProfile, 555, 150, 60), fieldSettings())
                           : addWith(panel, useDay(day, kOvercastProfile, 200, 50, 60), fieldSettings());
  *began += (c & CHANGE_MARGIN_BEGAN) != 0 ? 1U : 0U;
  *ended += (c & CHANGE_MARGIN_ENDED) != 0 ? 1U : 0U;
  panel.told(panel.owed);
  return c;
}

static void testMarginHeldThroughDaysThatShowNothing() {
  const DayShape overcast = shapeOf(profileDay(0, kOvercastProfile, 200, 50));
  CHECK(strlen(kOvercastProfile) == SLOTS && overcast.kind == SHAPE_WHOLE && !overcast.working);
  // Clear days 0, 1, 14 and 16, overcast between: the figure never moves. Said from day 2 and never
  // ended, so its alert goes out once. On day 15 the one harvest day held (day 14) keeps it said,
  // with its figure: too few for the margin to begin, enough once it is said.
  const bool clear[] = {1, 1, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0};
  ClientPanel panel = emptyPanel();
  unsigned began = 0;
  unsigned ended = 0;
  for (int day = 0; day < 20; ++day) {
    siteDay(panel, day, clear[day], &began, &ended);
    CHECK(((panel.verdicts & VERDICT_MARGIN) != 0) == (day >= 2));
    CHECK(marginOf(panel) == (day >= 2 ? 21U : 0U));
    if (day == 15) {
      const Reading r = readDays(panel.strip, panel.labelW);
      CHECK(r.harvestDays == 1 && r.sunnyDays == 1 && harvestOf(r) == 0 && harvestOf(r, true) == 150);
      CHECK(panel.status() == STATUS_MARGIN);
    }
  }
  CHECK(began == 1 && ended == 0);
  // A clear day every 8 days, for ten weeks: on two days of each eight the two weeks hold a single
  // harvest day. Said from day 8, once.
  panel = emptyPanel();
  began = ended = 0;
  for (int day = 0; day < 72; ++day) {
    siteDay(panel, day, day % 8 == 0, &began, &ended);
    CHECK(((panel.verdicts & VERDICT_MARGIN) != 0) == (day >= 8));
  }
  CHECK(began == 1 && ended == 0 && readDays(panel.strip, panel.labelW).harvestDays == 1);
  // Over a restart the margin held reads back, and the next day holds it.
  char text[CLIENT_JSON_MAX];
  clientText(panel, text, sizeof(text));
  ClientPanel read;
  CHECK(readClientText(text, &read) && read.verdicts == (VERDICT_BIG_NEAR | VERDICT_MARGIN));
  CHECK(addWith(read, useDay(72, kOvercastProfile, 200, 50, 60), fieldSettings()) == 0);
  CHECK(read.verdicts == (VERDICT_BIG_NEAR | VERDICT_MARGIN) && marginOf(read) == 21);

  // Once said, one harvest day is enough to read the harvest from, the only one held: 196 Wh, 2.8
  // days of 70, ends it, and 195 Wh, 2.7 days, holds it.
  for (uint16_t wh = 195; wh <= 196; ++wh) {
    panel = emptyPanel();
    began = ended = 0;
    for (int day = 0; day < 15; ++day) {
      siteDay(panel, day, day < 2, &began, &ended);
    }
    CHECK(began == 1 && ended == 0 && readDays(panel.strip, panel.labelW).harvestDays == 1);
    CHECK(addWith(panel, useDay(15, kHillProfile, 555, wh, 60), fieldSettings()) ==
          (wh == 196 ? CHANGE_MARGIN_ENDED : 0));
    const Reading r = readDays(panel.strip, panel.labelW);
    CHECK(r.harvestDays == 1 && r.sunnyDays == 1 && harvestOf(r) == 0);
  }

  // With no harvest day held at all it stays said: overcast days show nothing of the harvest.
  // Nor does one sunny day on which the battery filled; the second ends it.
  panel = emptyPanel();
  began = ended = 0;
  for (int day = 0; day < 16; ++day) {
    siteDay(panel, day, day < 2, &began, &ended);
  }
  Reading r = readDays(panel.strip, panel.labelW);
  CHECK(began == 1 && ended == 0 && r.harvestDays == 0 && r.sunnyDays == 0 && !harvestKeepsUp(r));
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_MARGIN) && panel.status() == STATUS_MARGIN);
  CHECK(marginOf(panel) == 0 && siteUse(panel) == 70);
  CHECK(addWith(panel, useDay(16, kTableProfile, 555, 90, 60), fieldSettings()) == 0);
  r = readDays(panel.strip, panel.labelW);
  CHECK(r.sunnyDays == 1 && r.harvestDays == 0 && !harvestKeepsUp(r) && (panel.verdicts & VERDICT_MARGIN) != 0);
  CHECK(addWith(panel, useDay(17, kTableProfile, 555, 90, 60), fieldSettings()) == CHANGE_MARGIN_ENDED);
  r = readDays(panel.strip, panel.labelW);
  CHECK(r.sunnyDays == 2 && r.harvestDays == 0 && harvestKeepsUp(r));
  CHECK(panel.verdicts == VERDICT_BIG_NEAR && panel.owed == 0 && panel.status() == STATUS_OK);

  // It gives way to weak: where a label is entered, two weeks of heavy overcast read as a weak
  // panel. The two are never said together, nor may a file line say them. Three clear days, then
  // hills of 20 W, on which the battery took all the panel gave through the middle of the day.
  // Until day 16 a clear day of the two weeks holds the margin with its figure; then none is held,
  // the panel looks weak, and the margin ends with it.
  panel = emptyPanel();
  uint16_t changes = 0;
  for (int day = 0; day < 17; ++day) {
    changes = addWith(panel, useDay(day, kHillProfile, day < 3 ? 555 : 200, day < 3 ? 150 : 60, 60), fieldSettings());
    CHECK((panel.verdicts & (VERDICT_WEAK | VERDICT_MARGIN)) != (VERDICT_WEAK | VERDICT_MARGIN));
    CHECK(((panel.verdicts & VERDICT_MARGIN) != 0) == (day >= 2 && day < 16));
    clientText(panel, text, sizeof(text));
    CHECK(readClientText(text, &read) && read.verdicts == panel.verdicts);
  }
  CHECK(changes == (CHANGE_WEAK_BEGAN | CHANGE_MARGIN_ENDED) && panel.verdicts == (VERDICT_WEAK | VERDICT_BIG_NEAR));
  // Weak with the day that began it, and the margin's taken back with it.
  CHECK(panel.alertAt(alertKind(OWED_WEAK)) == dayEnd(16) && panel.alertAt(alertKind(OWED_MARGIN)) == 0);
}

// Once said, the margin's harvest is read with HARVEST_END_DAYS harvest days that make up a quarter
// of the sunny days (HARVEST_END_SHARE). In the first four runs below, days around the share's line
// of half, a harvest day that leaves the two weeks, and a report that hides one (daysRead())
// neither end it nor have the next day begin it again, which would owe its email a second time.
// The last two pin what no share stops: sunny days that are no harvest days leave the two weeks
// too. On day 15 five sunny days with one harvest day end it, and two days later four with two
// begin it again, with a second email; where reports were missed, at the next report. 80 Wh
// against 30 + 10 a day is 2.0 days: far from the line and its hold.
static void testMarginHeldOnceSaid() {
  const Settings agm = settingsOf(0, 0, BATTERY_TYPE_AGM, 12);
  // H: the battery took all the panel gave; F: it filled in the afternoon; d: overcast, no sunny
  // day; m: a report 10 hours after the one before (the hour of the report was moved earlier),
  // which covers too little to be judged and is read in that one's place; L: H, in a report three
  // days after the one before (two were missed), which covers all three days.
  struct Run {
    const char *days;
    int endedOn;  // the day (the letter's place) that ends the margin, or -1
    int againOn;  // ... and the day that begins it again, with a second email, or -1
  };
  const Run kRuns[] = {
      {"HFHFFHFHFF", -1, -1},          // the share around half
      {"HFHFdddddddddddH", -1, -1},    // the first harvest day leaves the two weeks
      {"HFHFFddddddddddH", -1, -1},    // ... while they hold four sunny days, of which it leaves one
      {"FHFHmHF", -1, -1},             // the report's hour moved earlier: day 3 is not read
      {"HHFFdddddHddddFFdH", 15, 17},  // the day-1 harvest day leaves on day 15, two fills after it
      {"HHFFdddddHddddFFL", 15, 16},   // ... the same, with the reports of days 16 and 17 missed
  };
  for (const Run &run : kRuns) {
    ClientPanel panel = emptyPanel();
    unsigned began = 0;
    unsigned ended = 0;
    int endedOn = -1;
    int againOn = -1;
    uint32_t end = dayEnd(0) - kDaySec;
    for (int day = 0; run.days[day] != '\0'; ++day) {
      const char c = run.days[day];
      end += c == 'm' ? 10 * kHourSec : c == 'L' ? 3 * kDaySec : kDaySec;
      DayMark m = c == 'F'   ? useDay(0, kAfternoonFillProfile, 555, 60, 30)
                  : c == 'd' ? useDay(0, kHillProfile, 200, 30, 30)
                             : useDay(0, kHillProfile, 555, 80, c == 'm' ? 12 : 30);
      m.end = end;
      if (c == 'm') {
        m.seenMin = 600;
      } else if (c == 'L') {
        m.seenMin = 3 * 1440;
        m.sunMin = 3 * 600;
        m.useWh = 3 * 30;
      }
      const uint16_t changes = addWith(panel, m, agm);
      if ((changes & CHANGE_MARGIN_BEGAN) != 0 && ++began > 1) {
        againOn = day;
      }
      if ((changes & CHANGE_MARGIN_ENDED) != 0) {
        ++ended;
        endedOn = day;
      }
      panel.told(panel.owed);  // its email went out
      if ((panel.verdicts & VERDICT_MARGIN) != 0) {
        // Said, with its figure: a harvest day is held throughout.
        CHECK(readDays(panel.strip, 0).harvestDays >= 1 && marginOf(panel) == 20);
      }
    }
    const unsigned again = run.againOn >= 0 ? 1U : 0U;
    CHECK(began == 1 + again && ended == again && endedOn == run.endedOn && againOn == run.againOn);
    CHECK(panel.verdicts == VERDICT_MARGIN && panel.owed == 0 && marginOf(panel) == 20);
    if (began != 1 + again || ended != again || endedOn != run.endedOn || againOn != run.againOn) {
      printf("  %s: began %u, ended %u (on day %d, again on day %d)\n", run.days, began, ended, endedOn, againOn);
    }
  }
}

// Days that show the panel keeping up end the margin, once. The load was cut after three days on
// which the battery took all the panel gave: from then on it fills on every sunny day. The three
// harvest days hold the margin while they make up a quarter of the sunny days, and it ends on the
// tenth day that the battery filled (3 of 13); as they leave the two weeks nothing begins it
// again.
static void testMarginEndsWhenThePanelKeepsUp() {
  const Settings agm = settingsOf(0, 0, BATTERY_TYPE_AGM, 12);
  ClientPanel panel = emptyPanel();
  unsigned began = 0;
  unsigned ended = 0;
  for (int day = 0; day < 20; ++day) {
    const uint16_t changes = day < 3 ? addWith(panel, useDay(day, kHillProfile, 555, 80, 30), agm)
                                     : addWith(panel, useDay(day, kAfternoonFillProfile, 555, 60, 30), agm);
    began += (changes & CHANGE_MARGIN_BEGAN) != 0 ? 1U : 0U;
    ended += (changes & CHANGE_MARGIN_ENDED) != 0 ? 1U : 0U;
    panel.told(panel.owed);
    CHECK(((panel.verdicts & VERDICT_MARGIN) != 0) == (day >= 2 && day < 12));
    const Reading r = readDays(panel.strip, 0);
    if (day == 11) {
      CHECK(r.sunnyDays == 12 && r.harvestDays == 3 && harvestOf(r, true) == 80 && marginOf(panel) == 20);
    }
    if (day == 12) {
      CHECK(changes == CHANGE_MARGIN_ENDED && r.sunnyDays == 13 && r.harvestDays == 3 && harvestKeepsUp(r));
    }
  }
  CHECK(began == 1 && ended == 1 && panel.verdicts == 0 && panel.owed == 0);
}

// Broken cloud on a hungry battery: the sun came and went all day, and the power came back after
// the best, so the day is no harvest day (its power did not follow the sun), though its best half
// hour is a clear one's (52.0 W against 55.5), so it is sunny. It shows nothing of the battery
// filling, and neither ends the margin nor, once the clear days are back, has it begin again with
// a second email. (Before, every sunny day that was no harvest day counted as one on which the
// battery filled: the two ended the margin once the harvest days had left the two weeks, and the
// clear days after them began it again.)
static const char *const kBrokenCloudA = "................0125296389537941210.............";
static const char *const kBrokenCloudB = "................0136294179358296310.............";

static void testMarginNotEndedByBrokenCloud() {
  for (const char *prof : {kBrokenCloudA, kBrokenCloudB}) {
    const DayShape broken = shapeOf(profileDay(0, prof, 520, 100));
    CHECK(strlen(prof) == SLOTS && broken.kind == SHAPE_WHOLE && !broken.allDay);
  }
  // Clear days 0 and 1 (the margin is said from day 2), overcast, broken cloud on days 8 and 11,
  // and clear again from day 16. On day 15 the clear days have left the strip: the two days of
  // broken cloud are the only sunny days.
  ClientPanel panel = emptyPanel();
  unsigned began = 0;
  unsigned ended = 0;
  for (int day = 0; day < 20; ++day) {
    if (day == 8 || day == 11) {
      const DayMark m = useDay(day, day == 8 ? kBrokenCloudA : kBrokenCloudB, 520, 100, 60);
      const uint16_t changes = addWith(panel, m, fieldSettings());
      began += (changes & CHANGE_MARGIN_BEGAN) != 0 ? 1U : 0U;
      ended += (changes & CHANGE_MARGIN_ENDED) != 0 ? 1U : 0U;
      panel.told(panel.owed);
    } else {
      siteDay(panel, day, day < 2 || day >= 16, &began, &ended);
    }
    CHECK(((panel.verdicts & VERDICT_MARGIN) != 0) == (day >= 2));
    if (day == 15) {
      const Reading r = readDays(panel.strip, panel.labelW);
      CHECK(r.sunnyDays == 2 && r.harvestDays == 0 && !harvestKeepsUp(r));
    }
  }
  CHECK(began == 1 && ended == 0);
  if (began != 1 || ended != 0) {
    printf("  broken cloud: the margin began %u times and ended %u times\n", began, ended);
  }
}

// At every count of sunny days that the two weeks can hold, a count of harvest days between those
// that end a margin said (harvestKeepsUp(), with as many of the other sunny days as can be on which
// the battery filled) and those that begin one (harvestOf()), which holds it: so that among as many
// sunny days one harvest day more or less never ends it one day and begins it again the next, with
// a second email. The count of sunny days moves too, as days leave the two weeks and come, which
// this table does not hold: testMarginHeldOnceSaid() pins what that still does.
static void testMarginGapAtEveryCount() {
  for (uint8_t sunny = 2; sunny <= STRIP_DAYS; ++sunny) {
    int endMost = -1;     // the most harvest days that end it
    int beginLeast = -1;  // the fewest that begin it
    for (uint8_t harvest = 0; harvest <= sunny; ++harvest) {
      Reading r;
      memset(&r, 0, sizeof(r));
      r.sunnyDays = sunny;
      r.harvestDays = harvest;
      r.harvestWh = harvest > 0 ? 80 : 0;
      for (uint8_t filled = 0; filled <= sunny - harvest; ++filled) {
        r.filledDays = filled;
        if (harvestOf(r, true) == 0 && harvestKeepsUp(r)) {
          endMost = harvest;
        }
      }
      if (harvestOf(r) > 0 && beginLeast < 0) {
        beginLeast = harvest;
      }
    }
    CHECK(beginLeast - endMost >= 2);
    if (beginLeast - endMost < 2) {
      printf("  %u sunny days: %d harvest days end the margin, %d begin it\n", sunny, endMost, beginLeast);
    }
  }
}

// The days on which the battery filled, for the margin's end (fellFromBest()): the power fell from
// its best and did not come back. A table and a fill in the afternoon do; broken cloud, and a dip
// that the sun brings back, do not. A hill falls so too, but it is a harvest day, and never counted
// as one that filled. The power does not always tell (the header's top comment, "What none of this
// sees"): cloud before the best and a steady fall after it, and a clear morning with heavy cloud
// after it, read as filling, and broken cloud on a full battery does not.
static const char *const kFullBrokenCloud = "..............002353393665433322210.............";

static void testFellFromBest() {
  CHECK(fellFromBest(profileDay(0, kTableProfile, 555, 90)));
  CHECK(fellFromBest(profileDay(0, kAfternoonFillProfile, 555, 60)));
  CHECK(fellFromBest(profileDay(0, kHillProfile, 555, 150)));
  CHECK(!fellFromBest(profileDay(0, kBrokenCloudA, 520, 100)));
  CHECK(!fellFromBest(profileDay(0, kBrokenCloudB, 520, 100)));
  CHECK(!fellFromBest(profileDay(0, "................0123456789853456710.............", 555, 120)));
  // A level back up by one is a step of the fall, not the sun's return.
  CHECK(fellFromBest(profileDay(0, "................0123456789878765432.............", 555, 120)));
  // What cloud alone does, and reads as a battery that filled.
  CHECK(fellFromBest(profileDay(0, "................0121212189876543210.............", 555, 90)));
  CHECK(fellFromBest(profileDay(0, "................0123456789211111110.............", 555, 90)));
  // Broken cloud on a full battery, in the simulation days on which the charger held the battery
  // for 197 and 236 minutes: after the best a cloud took the power down, and the sun brought it
  // back to what the battery then took. They read as no fill.
  CHECK(!fellFromBest(profileDay(0, kFullBrokenCloud, 448, 171)));
  CHECK(!fellFromBest(profileDay(0, "..............013456398464433312000.............", 520, 180)));
  // Of the sunny days, those that are no harvest days and fell so: the table and the fill, and not
  // the full battery's day of broken cloud.
  ClientPanel panel = emptyPanel();
  addWith(panel, useDay(0, kHillProfile, 555, 150, 60), fieldSettings());
  addWith(panel, useDay(1, kTableProfile, 555, 90, 60), fieldSettings());
  addWith(panel, useDay(2, kBrokenCloudA, 520, 100, 60), fieldSettings());
  addWith(panel, useDay(3, kAfternoonFillProfile, 555, 120, 60), fieldSettings());
  addWith(panel, useDay(4, kFullBrokenCloud, 520, 171, 60), fieldSettings());
  const Reading r = readDays(panel.strip, panel.labelW);
  CHECK(r.sunnyDays == 5 && r.harvestDays == 1 && r.filledDays == 2);
}

// What each place that shows the margin says while it is held: without a figure, where no harvest
// day is held, and with the figure of the one harvest day held. Never a figure of 0.0 days.
static void testHeldMarginTexts() {
  char text[VERDICTS_TEXT_MAX];
  char line[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  char status[1024];
  // The field: clear days 0 and 1, then overcast days, so that from day 15 no harvest day is held.
  // The margin's email was not sent: it is still owed, and goes out while the margin is held so.
  ClientPanel panel = emptyPanel();
  for (int day = 0; day < 16; ++day) {
    addWith(panel, day < 2 ? useDay(day, kHillProfile, 555, 150, 60) : useDay(day, kOvercastProfile, 200, 50, 60),
            fieldSettings());
  }
  Reading r = readDays(panel.strip, panel.labelW);
  CHECK(r.harvestDays == 0 && r.sunnyDays == 0 && harvestOf(r, true) == 0);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_MARGIN) && panel.owed == OWED_MARGIN);
  CHECK(panel.status() == STATUS_MARGIN && marginOf(panel) == 0 && siteUse(panel) == 70);
  // The site page's words, after the note, ...
  verdictText(panel, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A at a clear "
                   "noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or more; the solar panel barely "
                   "keeps up with the site's use");
  // ... the daily email's line, which leaves the note out, ...
  CHECK(describeAttention(panel, line, sizeof(line)));
  CHECK_TEXT(line, "the solar panel barely keeps up with the site's use");
  // ... the email that is owed, ...
  describeVerdictAlert(panel, VERDICT_MARGIN, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the solar panel barely keeps up with the site's use");
  // ... and what the site page makes its badge of: the words, the use and the days of backup
  // (tests/host/panel_badge has it), and no best half hour: none of the overcast days is a working
  // day.
  statusText(panel, status, sizeof(status));
  CHECK_TEXT(status, "{\"st\":\"margin\",\"at\":1797667200,\"day\":1797667200,\"sun\":600,\"v\":19.2,\"w\":54.9,"
                     "\"usual\":600,\"vd\":48,\"txt\":\"the battery (75 Ah) is on the big side for the solar panel "
                     "(rated 70 W): about 3.7 A at a clear noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) "
                     "or more; the solar panel barely keeps up with the site's use\",\"lbl\":70,\"bah\":75,"
                     "\"use\":70,\"bk\":6.4}");
  const char *const kShown[] = {text, line, alert, status};
  for (size_t i = 0; i < sizeof(kShown) / sizeof(kShown[0]); ++i) {
    CHECK(strstr(kShown[i], "0.0 days") == nullptr && strstr(kShown[i], "covered") == nullptr);
  }

  // One harvest day, the only sunny day of the two weeks: clear days 0, 1 and 14, overcast between,
  // at day 15. The words give that day's figure, and the email says that one day is what the
  // panel can do.
  panel = emptyPanel();
  for (int day = 0; day < 16; ++day) {
    const bool clear = day < 2 || day == 14;
    addWith(panel, clear ? useDay(day, kHillProfile, 555, 150, 60) : useDay(day, kOvercastProfile, 200, 50, 60),
            fieldSettings());
  }
  r = readDays(panel.strip, panel.labelW);
  CHECK(r.harvestDays == 1 && r.sunnyDays == 1 && panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_MARGIN));
  CHECK(marginOf(panel) == 21);
  const char *const kOneDay = "the panel's best sunny day of the last two weeks on which the battery took all it gave "
                              "covered only 2.1 days of the site's use: 150 Wh, against 70 Wh a day";
  verdictText(panel, VERDICT_MARGIN, text, sizeof(text));
  CHECK_TEXT(text, kOneDay);
  CHECK(describeAttention(panel, line, sizeof(line)));
  CHECK_TEXT(line, kOneDay);
  describeVerdictAlert(panel, VERDICT_MARGIN, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "North: the panel's best sunny day of the last two weeks on which the battery took all it gave covered "
             "only 2.1 days of the site's use: 150 Wh, against 70 Wh a day. On the only sunny day of the two weeks the "
             "battery took all the panel gave from morning to evening, so that day is what the panel can do. The use "
             "is what the charger's LOAD output gave, typical of the last week, with 10 Wh a day for the charger "
             "itself. A lead-acid battery gives back about 80% of the charge it takes, so a sunny day should put in "
             "about 2.5 days' worth, to cover that day and a cloudy one after it. Fit a bigger panel or cut the load, "
             "and look for shade or dirt on the panel.");
  CHECK(plainAscii(alert));
  // ... and one harvest day of three sunny days: clear days 0 and 1, days 2 and 3 on which the
  // battery filled, then overcast, at day 14.
  panel = emptyPanel();
  for (int day = 0; day < 15; ++day) {
    addWith(panel,
            day < 2   ? useDay(day, kHillProfile, 555, 150, 60)
            : day < 4 ? useDay(day, kTableProfile, 555, 90, 60)
                      : useDay(day, kOvercastProfile, 200, 50, 60),
            fieldSettings());
  }
  r = readDays(panel.strip, panel.labelW);
  CHECK(r.harvestDays == 1 && r.sunnyDays == 3 && (panel.verdicts & VERDICT_MARGIN) != 0);
  describeVerdictAlert(panel, VERDICT_MARGIN, "North", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "against 70 Wh a day. On 1 of the 3 sunny days of the two weeks the battery took all the panel "
                      "gave from morning to evening, so that day is what the panel can do. The use is") != nullptr);
  // At the widest figures, of custom thresholds at 24 V for the longest site name: shorter than the
  // longest alert (testBatteryTextSizes()), whose 14 harvest days of 14 take more words. Said by
  // hand: one harvest day of three sunny days does not begin it. (The backup is said: 60000 Wh of
  // usable charge last 0.9 days of 65535 Wh.)
  const Settings custom = settingsOf(10000, 5000, BATTERY_TYPE_CUSTOM, 24);
  ClientPanel wide = emptyPanel();
  for (int day = 0; day < 3; ++day) {
    DayMark m = profileDay(day, day < 2 ? kTableProfile : kThreeDips, 65535, 65535);
    m.useWh = 65535;
    addWith(wide, m, custom);
  }
  r = readDays(wide.strip, wide.labelW);
  CHECK(r.harvestDays == 1 && r.sunnyDays == 3 && wide.verdicts == VERDICT_BACKUP);
  wide.verdicts = VERDICT_MARGIN;
  describeVerdictAlert(wide, VERDICT_MARGIN, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "covered only 1.0 days of the site's use: 65535 Wh, against 65535 Wh a day. On 1 of the 3 sunny "
                      "days") != nullptr);
  CHECK(strstr(alert, "Judged as lead-acid") != nullptr && strstr(alert, "dirt on the panel.") != nullptr);
  CHECK(strlen(alert) == 734 && strlen(alert) < 744 && plainAscii(alert));
}

// ---------------------------------------------------------------------------------------------
// Rule 3: the battery's backup
// ---------------------------------------------------------------------------------------------

static void testBackup() {
  // 75 Ah of AGM at 12 V holds 900 Wh, of which half may be taken: 450 Wh. Against 141 + 10 Wh a
  // day that is 2.9 days: said from the third day measured. Neither a label nor a profile is
  // needed.
  const Settings agm = settingsOf(0, 75, BATTERY_TYPE_AGM, 12);
  CHECK(usableWh(agm) == 450 && usablePercentOf(agm) == 50);
  ClientPanel panel = emptyPanel();
  CHECK(addWith(panel, usePlain(0, 141), agm) == 0);
  CHECK(addWith(panel, usePlain(1, 141), agm) == 0);
  CHECK(addWith(panel, usePlain(2, 141), agm) == CHANGE_BACKUP_BEGAN);
  CHECK(panel.verdicts == VERDICT_BACKUP && panel.owed == OWED_BACKUP && panel.status() == STATUS_BACKUP);
  CHECK(panel.alertAt(alertKind(OWED_BACKUP)) == dayEnd(2));
  CHECK_TEXT(statusName(STATUS_BACKUP), "backup");
  CHECK(siteUse(panel) == 151 && backupOf(panel) == 29);
  // It holds below 3.3 days. The use falls to 127 a day (3.28 days: held), then to 126 (3.30): the
  // typical day of the last week is 126 at the eleventh day, and it ends there.
  uint16_t changes[8];
  for (int day = 3; day <= 6; ++day) {
    CHECK(addWith(panel, usePlain(day, 127), agm) == 0);
  }
  CHECK(siteUse(panel) == 137 && backupOf(panel) == 32 && panel.verdicts == VERDICT_BACKUP);
  for (int day = 7; day <= 9; ++day) {
    changes[day - 7] = addWith(panel, usePlain(day, 126), agm);
  }
  CHECK(changes[0] == 0 && changes[1] == 0 && changes[2] == 0 && panel.verdicts == VERDICT_BACKUP);
  CHECK(addWith(panel, usePlain(10, 126), agm) == CHANGE_BACKUP_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0 && backupOf(panel) == 33);
  // It begins under 3.0: 150 a day is 3.0 days, and is not said.
  panel = emptyPanel();
  for (int day = 0; day < 7; ++day) addWith(panel, usePlain(day, 140), agm);
  CHECK(panel.verdicts == 0 && backupOf(panel) == 30);
  // Lithium: 80% of the charge may be taken, 720 Wh of 75 Ah at 12 V.
  const Settings lithium = settingsOf(0, 75, BATTERY_TYPE_LIFEPO4, 12);
  CHECK(usableWh(lithium) == 720 && usablePercentOf(lithium) == 80);
  CHECK(usableWh(settingsOf(0, 75, BATTERY_TYPE_LI_ION, 12)) == 720);
  CHECK(usableWh(settingsOf(0, 101, BATTERY_TYPE_LIFEPO4, 12)) == 969);  // 969.6
  CHECK(usableWh(settingsOf(0, 1, BATTERY_TYPE_LIFEPO4, 12)) == 9);      // 9.6
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 230), lithium);
  CHECK(panel.verdicts == 0 && backupOf(panel) == 30);
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 231), lithium);
  CHECK(panel.verdicts == VERDICT_BACKUP && backupOf(panel) == 29);
  // Custom thresholds: half, as lead-acid.
  CHECK(usableWh(settingsOf(0, 75, BATTERY_TYPE_CUSTOM, 12)) == 450);
  CHECK(usableWh(settingsOf(0, 75, BATTERY_TYPE_FLOODED, 12)) == 450);
  // At 24 V: 900 Wh usable, and the charger's 20 Wh.
  const Settings v24 = settingsOf(0, 75, BATTERY_TYPE_AGM, 24);
  CHECK(usableWh(v24) == 900);
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 280), v24);
  CHECK(panel.verdicts == 0 && backupOf(panel) == 30);
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 281), v24);
  CHECK(panel.verdicts == VERDICT_BACKUP && backupOf(panel) == 29);
  // The largest: 5000 Ah of lithium at 24 V, 96000 Wh.
  CHECK(usableWh(settingsOf(0, 5000, BATTERY_TYPE_LIFEPO4, 24)) == 96000);
  // No capacity, or no rules for the battery: nothing, whatever the use.
  const Settings kNone[] = {settingsOf(0, 0, BATTERY_TYPE_AGM, 12), settingsOf(0, 75, 0, 12),
                            settingsOf(0, 75, BATTERY_TYPE_LIPO, 12), settingsOf(0, 75, BATTERY_TYPE_AGM, 0),
                            settingsOf(0, 5001, BATTERY_TYPE_AGM, 12)};
  for (size_t i = 0; i < sizeof(kNone) / sizeof(kNone[0]); ++i) {
    CHECK(usableWh(kNone[i]) == 0);
    panel = emptyPanel();
    for (int day = 0; day < 7; ++day) addWith(panel, usePlain(day, 2000), kNone[i]);
    CHECK(panel.verdicts == 0 && panel.owed == 0 && backupOf(panel) == 0);
  }
  // The capacity removed: it ends at the next day, and the alert still owed is taken back.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 141), agm);
  CHECK(panel.owed == OWED_BACKUP);
  CHECK(addWith(panel, usePlain(3, 141), settingsOf(0, 0, BATTERY_TYPE_AGM, 12)) == CHANGE_BACKUP_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0);
  // The use no longer measured: held while a day of the last week has it.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 141), agm);
  for (int day = 3; day <= 8; ++day) {
    CHECK(addWith(panel, usePlain(day, 0), agm) == 0);
  }
  CHECK(addWith(panel, usePlain(9, 0), agm) == CHANGE_BACKUP_ENDED);
  // The margin and the backup are said together, and the backup is the status.
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 555, 300, 141, agm, changes);
  CHECK(changes[2] == (CHANGE_MARGIN_BEGAN | CHANGE_BACKUP_BEGAN));
  CHECK(panel.verdicts == (VERDICT_MARGIN | VERDICT_BACKUP) && panel.owed == (OWED_MARGIN | OWED_BACKUP));
  CHECK(panel.status() == STATUS_BACKUP);
  CHECK(BACKUP_TENTHS == 30 && USABLE_PERCENT == 50 && USABLE_PERCENT_LITHIUM == 80);
}

// ---------------------------------------------------------------------------------------------
// Rules 2 and 3 at the low voltage disconnect, and the backup's days on the site page
// ---------------------------------------------------------------------------------------------

// A day that the charger's low voltage disconnect cut short: polls covered `seenMin` minutes of
// it (14 hours unless given), with `useWh` from the LOAD output in them, and a whole day's sun for
// the time covered.
static DayMark cutDay(int day, uint16_t useWh, uint16_t seenMin = 840) {
  DayMark m = usePlain(day, useWh);
  m.seenMin = seenMin;
  m.sunMin = (uint16_t)(600UL * seenMin / 1440UL);
  return m;
}

// What the site page is given of the site's use and of the battery's days of backup
// (writeStatus()): the use as `use` (0 where none is given) and the days in tenths as `bkTenths`
// (-1 where none are given). True when the days are given. It holds the page to this, on every
// day that the tests below give it: the use given is siteUse(), and the use that the backup
// judges (backupUse()), where it has one, is that use. The days given are those of that use, and
// are under the backup's line only while the backup is said, so that a short backup is never
// shown without its warning. While the backup is said, with a capacity and the use, its days are
// given, except while that use is read from days cut short alone, which hold the backup without
// judging it (testCutDaysNeverEndTheWarnings()).
static bool backupShown(const ClientPanel &panel, long *bkTenths, uint16_t *use) {
  char text[1024];
  statusText(panel, text, sizeof(text));
  JsonDocument doc;
  CHECK(deserializeJson(doc, text) == DeserializationError::Ok);
  *use = doc["use"].is<uint16_t>() ? doc["use"].as<uint16_t>() : (uint16_t)0;
  CHECK(*use == siteUse(panel));
  const uint16_t own = backupUse(panel);
  CHECK(own == 0 || own == *use);
  const bool said = (panel.verdicts & VERDICT_BACKUP) != 0;
  const bool cutAlone = *use > 0 && useOf(panel.strip, panel.settings(), USE_END_DAYS) == 0;
  *bkTenths = -1;
  if (!doc["bk"].is<double>()) {
    CHECK(!(said && *use > 0 && doc["bah"].is<uint16_t>() && !cutAlone));
    return false;
  }
  CHECK(!cutAlone);
  *bkTenths = lround(doc["bk"].as<double>() * 10.0);
  CHECK(*use > 0 && *bkTenths == (long)daysTenths(usableWh(panel.settings()), *use));
  CHECK(*bkTenths >= (long)BACKUP_TENTHS || said);
  return true;
}

// The low voltage disconnect. The site's use is measured only with the TankAlarm on the charger's
// LOAD output, which puts it behind the charger's low voltage disconnect: while the battery is
// flat, the client is off for hours every night, and a restart loses what it had not yet copied
// to flash. Its days are then too short to judge, but still carry the use, per 24 hours covered.
// They are what the backup warns of, and must not end it, nor the margin, only for both to begin
// again with a second email once the battery is back. They begin neither.
static void testUseAtDisconnect() {
  const Settings v12 = settingsOf(0, 0, 0, 12);
  // useOf() while the margin or the backup is said (`holding`): where no judged day of the last
  // week has the figure, the days that polls covered for USE_HOLD_SEEN_MIN count. A week at the
  // disconnect, 84 Wh in each 14 hours: 144 a day, and the charger's 10.
  Strip strip;
  memset(&strip, 0, sizeof(strip));
  for (int day = 0; day < 7; ++day) CHECK(strip.add(cutDay(day, 84)));
  CHECK(useOf(strip, v12, USE_END_DAYS, true) == 154);
  // They never begin anything, nor give a use while nothing is said.
  CHECK(useOf(strip, v12, USE_END_DAYS, false) == 0 && useOf(strip, v12, USE_DAYS, false) == 0);
  CHECK(useOf(strip, v12, USE_END_DAYS) == 0 && useOf(strip, v12, USE_DAYS) == 0);
  // A judged day of the last week with the figure gives it alone, as judged days gave the figure
  // that began what is said: the two read the week alike. 120 a day, and day 0 leaves the week.
  CHECK(strip.add(usePlain(7, 120)));
  CHECK(useOf(strip, v12, USE_END_DAYS, true) == 130);
  // A day covered for USE_HOLD_SEEN_MIN counts (30 Wh in 6 hours is 120 a day); a minute less does
  // not.
  strip.clear();
  CHECK(strip.add(cutDay(0, 30, USE_HOLD_SEEN_MIN)));
  CHECK(useOf(strip, v12, USE_END_DAYS, true) == 130);
  strip.clear();
  CHECK(strip.add(cutDay(0, 30, USE_HOLD_SEEN_MIN - 1)));
  CHECK(useOf(strip, v12, USE_END_DAYS, true) == 0);
  // Nor does a day without the figure, and the floor holds for those that have it: 6 Wh in 14
  // hours is 10 a day, under 11.52.
  strip.clear();
  CHECK(strip.add(cutDay(0, 0)));
  CHECK(useOf(strip, v12, USE_END_DAYS, true) == 0);
  CHECK(strip.add(cutDay(1, 6)));
  CHECK(useOf(strip, v12, USE_END_DAYS, true) == 0);
  CHECK(USE_HOLD_SEEN_MIN == 360);

  // A short backup through three weeks at the disconnect: 70 W on 75 Ah of AGM, 150 Wh a day on
  // the LOAD output (2.8 days of backup), then days cut short with 84 Wh in 14 hours (144 a day:
  // 2.9 days). Said throughout, with its days on the page while the week holds a whole day (the
  // whole days' figure, to day 8), and without them while the days cut short hold it alone (they
  // do not judge it: testCutDaysNeverEndTheWarnings()), and its email goes out once.
  const Settings agm = settingsOf(70, 75, BATTERY_TYPE_AGM, 12);
  ClientPanel panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && panel.owed == OWED_BACKUP);
  panel.told(panel.owed);
  long bk = 0;
  uint16_t use = 0;
  for (int day = 3; day < 24; ++day) {
    CHECK(addWith(panel, cutDay(day, 84), agm) == 0);
    CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && backupShown(panel, &bk, &use) == (day < 9));
    CHECK(use == (day < 9 ? 160 : 154) && bk == (day < 9 ? 28 : -1));
  }
  // The battery back: whole days again, and nothing begins anew.
  for (int day = 24; day < 28; ++day) {
    CHECK(addWith(panel, usePlain(day, 150), agm) == 0);
    backupShown(panel, &bk, &use);
  }
  CHECK(panel.owed == 0 && panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && use == 160 && bk == 28);

  // The margin with it. No label, so neither weak nor too small is judged: clear days of 300 Wh on
  // which the battery took all the panel gave, against 141 + 10 Wh a day (2.0 days, and 2.9 days
  // of backup), then nine days cut short with 80 Wh in 14 hours (137 a day), then clear days
  // again. Nothing ends, nothing begins again, and nothing more is owed.
  const Settings noLabel = settingsOf(0, 75, BATTERY_TYPE_AGM, 12);
  panel = emptyPanel();
  uint16_t changes[4];
  addDays(panel, 0, 2, kHillProfile, 555, 300, 141, noLabel, changes);
  CHECK(changes[2] == (CHANGE_MARGIN_BEGAN | CHANGE_BACKUP_BEGAN));
  panel.told(panel.owed);
  for (int day = 3; day < 12; ++day) {
    CHECK(addWith(panel, cutDay(day, 80), noLabel) == 0);
    CHECK(panel.verdicts == (VERDICT_MARGIN | VERDICT_BACKUP) && backupShown(panel, &bk, &use) == (day < 9));
  }
  // From day 9 the days cut short hold both alone: the use is given, and neither one's figure.
  CHECK(use == 147 && bk == -1 && marginOf(panel) == 0 && backupOf(panel) == 0);
  addDays(panel, 12, 15, kHillProfile, 555, 300, 141, noLabel, changes);
  CHECK(changes[0] == 0 && changes[1] == 0 && changes[2] == 0 && changes[3] == 0);
  CHECK(panel.owed == 0 && panel.verdicts == (VERDICT_MARGIN | VERDICT_BACKUP));

  // Days covered for USE_HOLD_SEEN_MIN hold the backup with their use (40 Wh in 6 hours is 160 a
  // day: 2.6 days). Days covered for a minute less show nothing of the use: once the week holds no
  // judged day with the figure, at day 9, they hold it without one, and the page has no days of
  // backup from them (testDaysThatShowNothingOfTheUse()).
  for (int quarter = 0; quarter < 2; ++quarter) {
    const uint16_t seen = quarter == 1 ? USE_HOLD_SEEN_MIN : (uint16_t)(USE_HOLD_SEEN_MIN - 1);
    panel = emptyPanel();
    for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
    for (int day = 3; day < 10; ++day) {
      CHECK(addWith(panel, cutDay(day, 40, seen), agm) == 0);
      CHECK(backupShown(panel, &bk, &use) == (day < 9));
    }
    CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP));
    CHECK(use == (quarter == 1 ? 170 : 0) && bk == -1);
  }

  // Every other night at the disconnect, as a site in changing weather reaches it: clear days of
  // 300 Wh with 141 Wh on the LOAD output, and days cut short whose 14 hours carry 50 Wh (86 a
  // day: they leave out the night, when a light on the LOAD output draws most). The judged days
  // give the figure that keeps what is said, as they gave the one that began it. Were the short
  // days read with them, the figure would pass the line's band every other day, and what is said
  // would end, then begin again with a second email. On 75 Ah the margin and the backup are said;
  // on 150 Ah the margin alone, beside 5.9 days of backup.
  const Settings kBatteries[] = {noLabel, settingsOf(0, 150, BATTERY_TYPE_AGM, 12)};
  for (size_t k = 0; k < sizeof(kBatteries) / sizeof(kBatteries[0]); ++k) {
    const uint8_t said = k == 0 ? (VERDICT_MARGIN | VERDICT_BACKUP) : VERDICT_MARGIN;
    panel = emptyPanel();
    unsigned began = 0;
    unsigned ended = 0;
    for (int day = 0; day < 31; ++day) {
      const DayMark m = day < 3 || day % 2 == 0 ? useDay(day, kHillProfile, 555, 300, 141) : cutDay(day, 50);
      const uint16_t c = addWith(panel, m, kBatteries[k]);
      began += ((c & CHANGE_MARGIN_BEGAN) != 0 ? 1U : 0U) + ((c & CHANGE_BACKUP_BEGAN) != 0 ? 1U : 0U);
      ended += ((c & CHANGE_MARGIN_ENDED) != 0 ? 1U : 0U) + ((c & CHANGE_BACKUP_ENDED) != 0 ? 1U : 0U);
      panel.told(panel.owed);
      CHECK(panel.verdicts == (day < 2 ? 0 : said));
      backupShown(panel, &bk, &use);
      CHECK(use == (day < 2 ? 0 : 151) && bk == (day < 2 ? -1 : k == 0 ? 29 : 59));
    }
    CHECK(began == (k == 0 ? 2U : 1U) && ended == 0);
    if (began != (k == 0 ? 2U : 1U) || ended != 0) {
      printf("  every other night, %zu: began %u, ended %u\n", k, began, ended);
    }
  }
}

// The backup's days on the site page ("bk", backupOf()) are those of the use that the backup
// judges (backupUse()): of USE_DAYS measured days unless the backup is said. While the margin
// alone is said, the page's use is the margin's, which USE_END_DAYS measured days keep
// (siteUse()). With fewer than USE_DAYS of them the backup cannot judge that use, and the page
// gives it without days of backup, which could be under the backup's line with no warning of them.
static void testBackupDaysWithTheMarginAlone() {
  // A 70 W panel on 40 Ah of AGM at 12 V: 240 Wh usable. 60 Wh a day on the LOAD output, 70 with
  // the charger's own: 3.4 days of backup. Clear days of 150 Wh on which the battery took all: 2.1
  // days of the use, the margin from the third day measured. Grey days between them keep too
  // small from being said. From day 5 some reports carry no use (a poll of the day lacked the LOAD
  // current), and day 9 has 120 Wh on the LOAD output. On days 10 to 12 the last week has one or
  // two days with the use: 100, 130 and 100 Wh a day, whose 2.4, 1.8 and 2.4 days of backup are
  // under the line, and are not shown.
  const Settings s = settingsOf(70, 40, BATTERY_TYPE_AGM, 12);
  struct Plan {
    bool clear;
    uint16_t use;  // 0: the report has none
  };
  const Plan kPlan[] = {{true, 60},  {false, 60}, {true, 60}, {false, 60}, {true, 60},  {false, 0}, {false, 0},
                        {true, 0},   {false, 0},  {true, 120}, {false, 0}, {false, 0}, {true, 60}, {false, 60}};
  // The use that the page gives (the margin's), and the backup's days in tenths, -1 where none.
  const uint16_t kUse[] = {0, 0, 70, 70, 70, 70, 70, 70, 70, 70, 100, 130, 100, 70};
  const long kBk[] = {-1, -1, 34, 34, 34, 34, 34, 34, 34, 34, -1, -1, -1, 34};
  ClientPanel panel = emptyPanel();
  for (int day = 0; day < (int)(sizeof(kPlan) / sizeof(kPlan[0])); ++day) {
    const DayMark m = kPlan[day].clear ? useDay(day, kHillProfile, 555, 150, kPlan[day].use)
                                       : useDay(day, kHillProfile, 200, 60, kPlan[day].use);
    addWith(panel, m, s);
    CHECK(panel.verdicts == (day >= 2 ? VERDICT_MARGIN : 0));
    long bk = 0;
    uint16_t use = 0;
    backupShown(panel, &bk, &use);
    CHECK(use == kUse[day] && bk == kBk[day]);
    if (use != kUse[day] || bk != kBk[day]) printf("  day %d: use %u, bk %ld\n", day, (unsigned)use, bk);
    if (day == 11) {
      // What the badge is made of (tests/host/panel_badge has it): the use without days.
      char text[1024];
      statusText(panel, text, sizeof(text));
      CHECK_TEXT(text, "{\"st\":\"margin\",\"at\":1797321600,\"day\":1797321600,\"sun\":600,\"v\":19.2,"
                       "\"w\":54.9,\"usual\":600,\"vd\":32,\"txt\":\"the panel's best sunny day of the last two "
                       "weeks on which the battery took all it gave covered only 1.1 days of the site's use: 150 Wh, "
                       "against 130 Wh a day\",\"pk\":55.5,\"lbl\":70,\"bah\":40,\"use\":130}");
    }
  }

  // The same of the page on every day of a walk through what a site's days can be: clear, grey and
  // overcast days, days on which the battery filled, days cut short at the disconnect or by a
  // restart (covered for 5 to 20 hours), and days whose report has no use, with a use that wanders
  // around the lines, on a few batteries.
  const Settings kWalk[] = {settingsOf(70, 40, BATTERY_TYPE_AGM, 12), settingsOf(0, 75, BATTERY_TYPE_AGM, 12),
                            settingsOf(70, 30, BATTERY_TYPE_LIFEPO4, 12), settingsOf(140, 50, BATTERY_TYPE_AGM, 24)};
  uint32_t seed = 20261209UL;
  unsigned shown = 0;
  unsigned under = 0;
  unsigned withheld = 0;
  unsigned held = 0;
  for (int walk = 0; walk < 240; ++walk) {
    seed = seed * 1664525UL + 1013904223UL;
    const Settings &settings = kWalk[(seed >> 8) % (sizeof(kWalk) / sizeof(kWalk[0]))];
    const uint16_t volts = settings.nominalV;
    seed = seed * 1664525UL + 1013904223UL;
    const uint32_t typical = (30UL + (seed >> 8) % 120UL) * volts / 12U;
    // A run of nights at the disconnect, of 5 to 14 days, from a day of the first two weeks.
    seed = seed * 1664525UL + 1013904223UL;
    const int runFrom = (int)((seed >> 8) % 14);
    seed = seed * 1664525UL + 1013904223UL;
    const int runTo = runFrom + 5 + (int)((seed >> 8) % 10);
    panel = emptyPanel();
    for (int day = 0; day < 30; ++day) {
      seed = seed * 1664525UL + 1013904223UL;
      const uint32_t kind = day >= runFrom && day < runTo ? 7U : (seed >> 8) % 12;
      seed = seed * 1664525UL + 1013904223UL;
      const uint16_t used = (uint16_t)(typical * (60UL + (seed >> 8) % 81UL) / 100UL);
      DayMark m;
      if (kind < 3) {
        m = useDay(day, kHillProfile, (uint16_t)(555U * volts / 12U), (uint16_t)(150U * volts / 12U), used);
      } else if (kind < 5) {
        m = useDay(day, kHillProfile, 200, 60, used);
      } else if (kind < 6) {
        m = useDay(day, kOvercastProfile, 200, 50, used);
      } else if (kind < 7) {
        m = useDay(day, kTableProfile, 555, 90, used);
      } else if (kind < 10) {
        seed = seed * 1664525UL + 1013904223UL;
        const uint16_t seen = (uint16_t)(300 + (seed >> 8) % 900);
        m = cutDay(day, (uint16_t)((uint32_t)used * seen / 1440UL), seen);
      } else {
        m = useDay(day, kHillProfile, (uint16_t)(555U * volts / 12U), (uint16_t)(150U * volts / 12U), 0);
      }
      addWith(panel, m, settings);
      long bk = 0;
      uint16_t use = 0;
      if (backupShown(panel, &bk, &use)) {
        ++shown;
        under += bk < (long)BACKUP_TENTHS ? 1U : 0U;
      } else if (use > 0 && panel.batteryAh > 0) {
        ++withheld;
      }
      // A warning said whose use is had only from days cut short.
      held += (panel.verdicts & (VERDICT_MARGIN | VERDICT_BACKUP)) != 0 && use > 0 &&
                      useOf(panel.strip, panel.settings(), USE_END_DAYS) == 0
                  ? 1U
                  : 0U;
    }
  }
  // The walk met each case.
  CHECK(shown > 1000 && under > 100 && withheld > 50 && held > 100);
  printf("  (the walk of the backup's days: %u days with them shown, %u of them under the line; %u with the use "
         "alone; %u with a warning held by days cut short)\n",
         shown, under, withheld, held);
}

// Days cut short at the disconnect hold the margin and the backup, and never end them. Read from
// them alone, the use can differ from what the judged days gave (a light on the LOAD output draws
// most at night, which they leave out), and a figure of it over the line's band would end the
// warning while the battery is flat, for the judged days to begin it again with a second email
// once it is back. While they hold it, its own figure (the margin's days of the use, the
// backup's "bk") is not given, as it could say the opposite of the warning; the use is given, and
// its email gives what it gives without that figure. Whatever else the warning needs and no longer
// has ends it as before: a use not measured (a figure under the floor), days that show the panel
// keeping up, the capacity taken out. (A change of the settings that could make it less true has
// it judged on their use: testCutDaysThroughSettingsChanges().)
static void testCutDaysNeverEndTheWarnings() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  long bk = 0;
  uint16_t use = 0;
  // The backup: 70 W on 75 Ah of AGM, 150 Wh a day on the LOAD output (160 with the charger's
  // own: 2.8 days), then three weeks at the disconnect whose 14 hours carry 50 Wh (86 a day, 96
  // with the charger's: 4.6 days, over the line and its band).
  const Settings agm = settingsOf(70, 75, BATTERY_TYPE_AGM, 12);
  ClientPanel panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && panel.owed == OWED_BACKUP);
  panel.told(panel.owed);
  unsigned changed = 0;
  for (int day = 3; day < 24; ++day) {
    changed += addWith(panel, cutDay(day, 50), agm) != 0 ? 1U : 0U;
    CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP));
    // The whole days give the figure while the week holds one of them, to day 8.
    const bool whole = day < 9;
    CHECK(backupShown(panel, &bk, &use) == whole);
    CHECK(use == (whole ? 160 : 96) && bk == (whole ? 28 : -1));
    CHECK(backupOf(panel) == (whole ? 28U : 0U));
    CHECK(describeAttention(panel, text, sizeof(text)));
    CHECK_TEXT(text, whole ? "the battery (75 Ah) lasts only 2.8 days of the site's use (160 Wh a day) on half its "
                             "charge"
                           : "the battery holds few days of the site's use");
  }
  CHECK(changed == 0);
  if (changed != 0) printf("  the backup at the disconnect: %u days changed it\n", changed);
  // Its email, still owed then (it could not go out), gives no figure of those days either, and
  // the rest of what it says: the battery's charge and what to do.
  ClientPanel owed = panel;
  owed.owed = OWED_BACKUP;
  describeVerdictAlert(owed, VERDICT_BACKUP, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the battery holds few days of the site's use. A 12 V battery of 75 Ah holds about 900 Wh, "
                    "and a lead-acid battery should give no more than half of it (450 Wh) to last. The use is what "
                    "the charger's LOAD output gave, typical of the last week, with 10 Wh a day for the charger "
                    "itself. With under 3 days, a run of dark days, snow on the panel or a failed panel can flatten "
                    "the battery before anyone gets there. Fit a bigger battery, with panel enough to fill it, or cut "
                    "the load, and check the battery's capacity in the client's settings.");
  // The battery back: whole days again, the figure with the first of them, and nothing begins anew.
  for (int day = 24; day < 28; ++day) {
    CHECK(addWith(panel, usePlain(day, 150), agm) == 0);
    CHECK(backupShown(panel, &bk, &use) && use == 160 && bk == 28);
  }
  CHECK(panel.owed == 0 && panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP));

  // The margin alone, on 150 Ah (5.9 days of backup), without a label: clear days of 300 Wh on
  // which the battery took all the panel gave, against 141 + 10 Wh a day (1.9 days of the use),
  // then the same days at the disconnect (300 Wh against 96 a day would be 3.1 days).
  const Settings big = settingsOf(0, 150, BATTERY_TYPE_AGM, 12);
  panel = emptyPanel();
  uint16_t changes[3];
  addDays(panel, 0, 2, kHillProfile, 555, 300, 141, big, changes);
  CHECK(changes[2] == CHANGE_MARGIN_BEGAN && panel.verdicts == VERDICT_MARGIN);
  panel.told(panel.owed);
  changed = 0;
  for (int day = 3; day < 17; ++day) {
    changed += addWith(panel, cutDay(day, 50), big) != 0 ? 1U : 0U;
    CHECK(panel.verdicts == VERDICT_MARGIN);
    const bool whole = day < 9;
    // The backup's days with the use that the backup judges, of three judged days (to day 6).
    backupShown(panel, &bk, &use);
    CHECK(use == (whole ? 151 : 96) && bk == (day < 7 ? 59 : -1));
    CHECK(marginOf(panel) == (whole ? 19U : 0U));
    CHECK(describeAttention(panel, text, sizeof(text)));
    CHECK_TEXT(text, whole ? "the panel's best sunny day of the last two weeks on which the battery took all it gave "
                             "covered only 1.9 days of the site's use: 300 Wh, against 151 Wh a day"
                           : "the solar panel barely keeps up with the site's use");
    // Its email, still owed while the days cut short hold it alone and the harvest days are of the
    // two weeks, gives no figure of the use either, and the rest of what it says.
    if (day == 12) {
      owed = panel;
      owed.owed = OWED_MARGIN;
      describeVerdictAlert(owed, VERDICT_MARGIN, "North", 0, alert, sizeof(alert));
      CHECK_TEXT(alert, "North: the solar panel barely keeps up with the site's use. On 3 of the 3 sunny days of the "
                        "two weeks the battery took all the panel gave from morning to evening, so the best of them "
                        "is what the panel can do. The use is what the charger's LOAD output gave, typical of the last "
                        "week, with 10 Wh a day for the charger itself. A lead-acid battery gives back about 80% of "
                        "the charge it takes, so a sunny day should put in about 2.5 days' worth, to cover that day "
                        "and a cloudy one after it. Fit a bigger panel or cut the load, and look for shade or dirt on "
                        "the panel.");
    }
  }
  CHECK(changed == 0);
  if (changed != 0) printf("  the margin at the disconnect: %u days changed it\n", changed);
  // Once the harvest days have left the two weeks as well, it is held through days that show
  // nothing of the harvest: no figure of that either, and the site and the words alone.
  owed = panel;
  owed.owed = OWED_MARGIN;
  describeVerdictAlert(owed, VERDICT_MARGIN, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "North: the solar panel barely keeps up with the site's use");
  // Days that show the panel keeping up still end it, the use read from the days cut short: two
  // sunny days on which the battery filled, without the use (a poll lacked the LOAD current), once
  // the harvest days have left the two weeks.
  CHECK(addWith(panel, useDay(17, kTableProfile, 555, 90, 0), big) == 0);
  CHECK(addWith(panel, useDay(18, kTableProfile, 555, 90, 0), big) == CHANGE_MARGIN_ENDED && panel.verdicts == 0);

  // A use not measured still ends them: days cut short whose figure is under the floor (6 Wh in
  // 14 hours is 10 a day, under 11.52), from day 9, when no whole day is left in the week.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
  panel.told(panel.owed);
  for (int day = 3; day < 10; ++day) {
    CHECK(addWith(panel, cutDay(day, 6), agm) == (day < 9 ? 0 : CHANGE_BACKUP_ENDED));
  }
  // ... and so does the capacity taken out, while days cut short hold it (the note of a battery on
  // the big side goes with it, which has no change of its own).
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
  panel.told(panel.owed);
  for (int day = 3; day < 10; ++day) CHECK(addWith(panel, cutDay(day, 50), agm) == 0);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP));
  CHECK(addWith(panel, cutDay(10, 50), settingsOf(70, 0, BATTERY_TYPE_AGM, 12)) == CHANGE_BACKUP_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0);
}

// Days cut short at the disconnect hold the margin and the backup without judging them
// (testCutDaysNeverEndTheWarnings()), so they hold them through a change of the settings only where
// it can only make them more true: for the backup, a battery of no more usable charge; for the
// margin, a line no lower (a lithium battery's is lower) at the same rated power; for both, a
// voltage no lower (a higher one adds to the charger's own draw, and so to the use). Any other
// change of a figure that one reads has it judged on the use of those days, as it was before they
// held it, on that day. (Before, they held it through any change: a battery of 400 Ah entered while
// they held the backup kept it said, and the site page, the daily email and its email, still owed,
// then said at once that the battery was too big for its panel and held few days of the site's
// use.)
static void testCutDaysThroughSettingsChanges() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  // The backup: 70 W on 75 Ah of AGM, said on three whole days of 150 Wh on the LOAD output (160 a
  // day with the charger's own: 2.8 days), then held from day 9 by days cut short whose 14 hours
  // carry `cutWh` (50 Wh: 96 a day, 4.6 days, over the line and its band; 84 Wh: 154 a day, 2.9
  // days). Its email sent, or still owed.
  const Settings agm = settingsOf(70, 75, BATTERY_TYPE_AGM, 12);
  const auto heldBackup = [&agm](uint16_t cutWh, bool sent) {
    ClientPanel panel = emptyPanel();
    for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
    CHECK(panel.owed == OWED_BACKUP);
    if (sent) panel.told(panel.owed);
    for (int day = 3; day < 10; ++day) CHECK(addWith(panel, cutDay(day, cutWh), agm) == 0);
    CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && backupOf(panel) == 0);
    return panel;
  };
  long bk = 0;
  uint16_t use = 0;
  // A smaller battery (60 Ah: 360 Wh usable, which the days cut short would give 3.7 days) can only
  // make it more true: held, and its email, still owed, gives the new capacity.
  ClientPanel panel = heldBackup(50, false);
  CHECK(addWith(panel, cutDay(10, 50), settingsOf(70, 60, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && panel.owed == OWED_BACKUP);
  CHECK(!backupShown(panel, &bk, &use) && use == 96);
  describeVerdictAlert(panel, VERDICT_BACKUP, "North", 0, alert, sizeof(alert));
  const char *const smaller = "North: the battery holds few days of the site's use. A 12 V battery of 60 Ah holds "
                              "about 720 Wh, and a lead-acid battery should give no more than half of it (360 Wh) "
                              "to last.";
  CHECK(strstr(alert, smaller) == alert);
  CHECK(addWith(panel, cutDay(11, 50), settingsOf(70, 60, BATTERY_TYPE_AGM, 12)) == 0 &&
        panel.owed == OWED_BACKUP);
  // ... as does another lead-acid kind of the same capacity (gel), and a rated power that the
  // backup does not read (140 W: the note of a battery on the big side goes, which has no change).
  panel = heldBackup(50, true);
  CHECK(addWith(panel, cutDay(10, 50), settingsOf(70, 75, BATTERY_TYPE_GEL, 12)) == 0);
  CHECK(addWith(panel, cutDay(11, 50), settingsOf(140, 75, BATTERY_TYPE_GEL, 12)) == 0);
  CHECK(panel.verdicts == VERDICT_BACKUP);
  // A bigger battery has it judged on the use of the days cut short: 400 Ah (2400 Wh usable) ends
  // it, its email still owed goes nowhere, and the battery too big for its panel begins.
  panel = heldBackup(84, false);
  CHECK(addWith(panel, cutDay(10, 84), settingsOf(70, 400, BATTERY_TYPE_AGM, 12)) ==
        (CHANGE_BIG_BEGAN | CHANGE_BACKUP_ENDED));
  CHECK(panel.verdicts == VERDICT_BIG && panel.owed == OWED_BIG);
  describeVerdictAlert(panel, VERDICT_BACKUP, "North", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "");
  CHECK(describeAttention(panel, text, sizeof(text)) && strstr(text, "few days") == nullptr);
  // ... 76 Ah (456 Wh) is judged too, and holds it on that day: 2.9 days of 154 Wh, under the
  // line's band; the days after hold it again, the figure not given.
  panel = heldBackup(84, true);
  CHECK(addWith(panel, cutDay(10, 84), settingsOf(70, 76, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP));
  CHECK(addWith(panel, cutDay(11, 50), settingsOf(70, 76, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && backupOf(panel) == 0);
  // ... and so is a lithium battery (720 Wh usable of 75 Ah) or a 24 V one (900 Wh): ended.
  panel = heldBackup(50, false);
  CHECK(addWith(panel, cutDay(10, 50), settingsOf(70, 75, BATTERY_TYPE_LIFEPO4, 12)) == CHANGE_BACKUP_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0);
  panel = heldBackup(50, true);
  CHECK((addWith(panel, cutDay(10, 50), settingsOf(70, 75, BATTERY_TYPE_AGM, 24)) & CHANGE_BACKUP_ENDED) != 0);
  CHECK((panel.verdicts & VERDICT_BACKUP) == 0);
  // A 24 V battery of less usable charge (37 Ah: 444 Wh) can only make it more true, as the
  // charger's own draw is then 20 Wh a day: held. (Judged, the days cut short would give 106 Wh a
  // day, 4.1 days.)
  panel = heldBackup(50, true);
  CHECK((addWith(panel, cutDay(10, 50), settingsOf(70, 37, BATTERY_TYPE_AGM, 24)) & CHANGE_BACKUP_ENDED) == 0);
  CHECK((panel.verdicts & VERDICT_BACKUP) != 0 && backupOf(panel) == 0);
  // But from 24 V to 12 V, with the same usable charge (74 Ah in the place of 37), the use loses
  // 10 Wh a day of the charger's own: judged on the days cut short, 96 Wh a day, 4.6 days, and
  // ended. (Said at 24 V on whole days of 170 Wh, 2.6 days, and held on days cut short of 106.)
  const Settings agm24 = settingsOf(70, 37, BATTERY_TYPE_AGM, 24);
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm24);
  CHECK((panel.verdicts & VERDICT_BACKUP) != 0);
  for (int day = 3; day < 10; ++day) {
    CHECK((addWith(panel, cutDay(day, 50), agm24) & CHANGE_BACKUP_ENDED) == 0);
  }
  CHECK((panel.verdicts & VERDICT_BACKUP) != 0 && backupOf(panel) == 0);
  CHECK((addWith(panel, cutDay(10, 50), settingsOf(70, 74, BATTERY_TYPE_AGM, 12)) & CHANGE_BACKUP_ENDED) != 0);
  CHECK((panel.verdicts & VERDICT_BACKUP) == 0);
  // From a lithium battery to a lead-acid one of the same capacity, less usable charge: held.
  const Settings li = settingsOf(70, 75, BATTERY_TYPE_LIFEPO4, 12);
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 250), li);  // 260 Wh a day: 2.7 days
  CHECK(panel.verdicts == VERDICT_BACKUP);
  for (int day = 3; day < 10; ++day) CHECK(addWith(panel, cutDay(day, 100), li) == 0);  // 181 a day: 3.9
  CHECK(addWith(panel, cutDay(10, 100), settingsOf(70, 75, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK((panel.verdicts & VERDICT_BACKUP) != 0);

  // The margin alone: no label, 150 Ah of AGM (5.9 days of backup), clear days of 300 Wh on which
  // the battery took all against 151 Wh a day (1.9 days), then held from day 9 by days cut short of
  // 96 Wh a day (300 Wh would be 3.1 days of it).
  const Settings big = settingsOf(0, 150, BATTERY_TYPE_AGM, 12);
  const auto heldMargin = [](const Settings &s) {
    ClientPanel held = emptyPanel();
    addDays(held, 0, 2, kHillProfile, 555, 300, 141, s);
    CHECK(held.verdicts == VERDICT_MARGIN);
    held.told(held.owed);
    for (int day = 3; day < 10; ++day) CHECK(addWith(held, cutDay(day, 50), s) == 0);
    CHECK(held.verdicts == VERDICT_MARGIN && marginOf(held) == 0);
    return held;
  };
  // Another capacity, which the margin does not read: held.
  panel = heldMargin(big);
  CHECK(addWith(panel, cutDay(10, 50), settingsOf(0, 200, BATTERY_TYPE_AGM, 12)) == 0);
  CHECK(panel.verdicts == VERDICT_MARGIN);
  // A lithium battery, whose line is lower (2.1 days): judged on the use of the days cut short,
  // over the line and its band, and ended.
  panel = heldMargin(big);
  CHECK(addWith(panel, cutDay(10, 50), settingsOf(0, 150, BATTERY_TYPE_LIFEPO4, 12)) == CHANGE_MARGIN_ENDED);
  CHECK(panel.verdicts == 0);
  // A rated power entered (70 W): it counts the sunny days, so it is judged, and ended. (The
  // battery is then too big for the panel, which begins.)
  panel = heldMargin(big);
  CHECK((addWith(panel, cutDay(10, 50), settingsOf(70, 150, BATTERY_TYPE_AGM, 12)) & CHANGE_MARGIN_ENDED) != 0);
  CHECK((panel.verdicts & VERDICT_MARGIN) == 0);
  // From lithium to lead-acid, a higher line: held. (300 Wh against 151 is 1.9 days, under
  // lithium's 2.1.)
  panel = heldMargin(settingsOf(0, 150, BATTERY_TYPE_LIFEPO4, 12));
  CHECK(addWith(panel, cutDay(10, 50), big) == 0 && panel.verdicts == VERDICT_MARGIN);
  // A higher voltage, whose charger's own draw adds to the use: held. (Judged, the days cut short
  // would give 106 Wh a day, of which 300 Wh is 2.8 days: not under the line and its band, which
  // would end it.)
  panel = heldMargin(big);
  CHECK(addWith(panel, cutDay(10, 50), settingsOf(0, 150, BATTERY_TYPE_AGM, 24)) == 0);
  CHECK(panel.verdicts == VERDICT_MARGIN && marginOf(panel) == 0);
  // A lower one takes from it: the margin said at 24 V (300 Wh against 161 a day, 1.8 days) is
  // judged at 12 V on the days cut short, 3.1 days, and ended.
  panel = heldMargin(settingsOf(0, 150, BATTERY_TYPE_AGM, 24));
  CHECK(addWith(panel, cutDay(10, 50), big) == CHANGE_MARGIN_ENDED && panel.verdicts == 0);
}

// Whole days back after days cut short judge the margin and the backup at once, as the days
// cut short never do: whole days whose use is over the line and its band end them on the first of
// them, with nothing owed and nothing said again.
static void testWholeDaysEndWhatCutDaysHeld() {
  // The backup of testCutDaysNeverEndTheWarnings(), held by days cut short of 50 Wh alone from day
  // 9 (when no whole day is left in the week) to day 11 or 20, then whole days of 86 Wh on the LOAD
  // output (96 a day with the charger's own: 4.6 days).
  const Settings agm = settingsOf(70, 75, BATTERY_TYPE_AGM, 12);
  for (int back = 12; back <= 21; back += 9) {
    ClientPanel panel = emptyPanel();
    for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
    panel.told(panel.owed);
    for (int day = 3; day < back; ++day) CHECK(addWith(panel, cutDay(day, 50), agm) == 0);
    CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && backupOf(panel) == 0);
    CHECK(addWith(panel, usePlain(back, 86), agm) == CHANGE_BACKUP_ENDED);
    CHECK(panel.verdicts == VERDICT_BIG_NEAR && panel.owed == 0);
    for (int day = back + 1; day < back + 4; ++day) CHECK(addWith(panel, usePlain(day, 86), agm) == 0);
    CHECK(panel.verdicts == VERDICT_BIG_NEAR && panel.owed == 0);
    // The page then gives the use and the days of backup, over the line, once three days are
    // measured.
    long bk = 0;
    uint16_t use = 0;
    CHECK(backupShown(panel, &bk, &use) && use == 96 && bk == 46);
  }
  // The margin of testCutDaysNeverEndTheWarnings(), held by days cut short of 50 Wh alone, then
  // whole harvest days with 86 Wh on the LOAD output: 300 Wh against 96 a day is 3.1 days, over the
  // line and its band.
  const Settings big = settingsOf(0, 150, BATTERY_TYPE_AGM, 12);
  for (int back = 12; back <= 15; back += 3) {
    ClientPanel panel = emptyPanel();
    addDays(panel, 0, 2, kHillProfile, 555, 300, 141, big);
    panel.told(panel.owed);
    for (int day = 3; day < back; ++day) CHECK(addWith(panel, cutDay(day, 50), big) == 0);
    CHECK(panel.verdicts == VERDICT_MARGIN && marginOf(panel) == 0);
    CHECK(addWith(panel, useDay(back, kHillProfile, 555, 300, 86), big) == CHANGE_MARGIN_ENDED);
    CHECK(panel.verdicts == 0 && panel.owed == 0);
    for (int day = back + 1; day < back + 4; ++day) {
      CHECK(addWith(panel, useDay(day, kHillProfile, 555, 300, 86), big) == 0);
    }
    CHECK(panel.verdicts == 0 && panel.owed == 0);
  }
}

// A week of days at the disconnect that polls covered for under USE_HOLD_SEEN_MIN shows nothing of
// the use: a few hours of a day could give any figure, as a light on the LOAD output that draws
// most at night shows. The client sends such days where its daily report comes a few hours after
// the disconnect lets it back on in the morning, and the disconnect cuts it off again before its
// next flash copy (testDisconnectEndToEnd()), and as the first day back after a silence longer
// than the week. While the margin or the backup is said, such a week begins nothing, and does not
// end it for want of a use: the warning is held, without a figure of the use on the page, in the
// words or in its email. (Before, the week ended both while the battery was at its flattest, and
// the first whole days after it began them again, each with a second email.) What else ends them
// still does: a day of the week covered for USE_HOLD_SEEN_MIN or more that says the use is not
// measured (no figure, or one under the floor), days that show the panel keeping up, the capacity
// taken out, and a change of the settings that could make it less true, as nothing then judges it.
static void testDaysThatShowNothingOfTheUse() {
  char text[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  char status[1024];
  long bk = 0;
  uint16_t use = 0;
  // The backup: 70 W on 75 Ah of AGM, said on three whole days of 150 Wh on the LOAD output (160 a
  // day with the charger's own: 2.8 days), then thirteen days at the disconnect covered for 4 hours
  // with 24 Wh in them (144 a day), then whole days again.
  const Settings agm = fieldSettings();
  ClientPanel panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && panel.owed == OWED_BACKUP);
  panel.told(panel.owed);
  unsigned changed = 0;
  for (int day = 3; day < 20; ++day) {
    changed += addWith(panel, day < 16 ? cutDay(day, 24, 240) : usePlain(day, 150), agm) != 0 ? 1U : 0U;
    CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && panel.owed == 0);
    // The whole days give the figure while the week holds one of them: to day 8, and from day 16.
    const bool whole = day < 9 || day >= 16;
    CHECK(backupShown(panel, &bk, &use) == whole);
    CHECK(use == (whole ? 160 : 0) && bk == (whole ? 28 : -1) && backupOf(panel) == (whole ? 28U : 0U));
    CHECK(describeAttention(panel, text, sizeof(text)));
    CHECK_TEXT(text, whole ? "the battery (75 Ah) lasts only 2.8 days of the site's use (160 Wh a day) on half its "
                             "charge"
                           : "the battery holds few days of the site's use");
    if (day == 12) {
      // What the site page makes its badge of: the words, and neither the use nor days of backup
      // (tests/host/panel_badge has it).
      statusText(panel, status, sizeof(status));
      CHECK_TEXT(status, "{\"st\":\"backup\",\"at\":1797408000,\"day\":1797408000,\"v\":19.2,\"w\":54.9,\"vd\":80,"
                         "\"txt\":\"the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 "
                         "A at a clear noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or more; the "
                         "battery holds few days of the site's use\",\"lbl\":70,\"bah\":75}");
      // Its email, still owed then, gives the site and the words alone: with no use read in the
      // week, it does not say how the use was read either.
      ClientPanel owed = panel;
      owed.owed = OWED_BACKUP;
      describeVerdictAlert(owed, VERDICT_BACKUP, "North", 0, alert, sizeof(alert));
      CHECK_TEXT(alert, "North: the battery holds few days of the site's use");
    }
  }
  CHECK(changed == 0);
  if (changed != 0) printf("  the backup on days of 4 hours: %u days changed it\n", changed);
  // A silence longer than the week: ten days without a report, then a first day back that polls
  // covered for 21 minutes (the client reported soon after it came back on), then whole days.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
  panel.told(panel.owed);
  CHECK(addWith(panel, cutDay(13, 2, 21), agm) == 0);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && siteUse(panel) == 0 && backupOf(panel) == 0);
  for (int day = 14; day < 17; ++day) CHECK(addWith(panel, usePlain(day, 150), agm) == 0);
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && panel.owed == 0 && backupOf(panel) == 28);

  // The margin alone, on 150 Ah (5.9 days of backup), without a label: clear days of 300 Wh on
  // which the battery took all the panel gave, against 141 + 10 Wh a day (1.9 days of the use),
  // then nine days at the disconnect covered for 4 hours, then clear days again. Nothing changes;
  // from day 9 the page has no use, and the words no figure.
  const Settings big = settingsOf(0, 150, BATTERY_TYPE_AGM, 12);
  panel = emptyPanel();
  uint16_t changes[3];
  addDays(panel, 0, 2, kHillProfile, 555, 300, 141, big, changes);
  CHECK(changes[2] == CHANGE_MARGIN_BEGAN && panel.verdicts == VERDICT_MARGIN);
  panel.told(panel.owed);
  changed = 0;
  for (int day = 3; day < 12; ++day) {
    changed += addWith(panel, cutDay(day, 24, 240), big) != 0 ? 1U : 0U;
    const bool whole = day < 9;
    CHECK(panel.verdicts == VERDICT_MARGIN && siteUse(panel) == (whole ? 151U : 0U));
    CHECK(marginOf(panel) == (whole ? 19U : 0U));
    CHECK(describeAttention(panel, text, sizeof(text)));
    CHECK_TEXT(text, whole ? "the panel's best sunny day of the last two weeks on which the battery took all it gave "
                             "covered only 1.9 days of the site's use: 300 Wh, against 151 Wh a day"
                           : "the solar panel barely keeps up with the site's use");
  }
  // The page then: the words without the use, which the badge gives as they are, without saying
  // that the use is not measured (tests/host/panel_badge has it).
  statusText(panel, status, sizeof(status));
  CHECK_TEXT(status, "{\"st\":\"margin\",\"at\":1797321600,\"day\":1797321600,\"v\":19.2,\"w\":54.9,\"vd\":32,"
                     "\"txt\":\"the solar panel barely keeps up with the site's use\",\"pk\":55.5,\"bah\":150}");
  addDays(panel, 12, 14, kHillProfile, 555, 300, 141, big, changes);
  CHECK(changes[0] == 0 && changes[1] == 0 && changes[2] == 0);
  CHECK(changed == 0 && panel.verdicts == VERDICT_MARGIN && panel.owed == 0 && marginOf(panel) == 19);
  if (changed != 0) printf("  the margin on days of 4 hours: %u days changed it\n", changed);
  // Days that show the panel keeping up still end it, while the week shows nothing of the use:
  // two clear days on which the battery filled (the table) after the harvest days, then days at
  // the disconnect. Once the harvest days have left the two weeks, at day 16, the two end it.
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 555, 300, 141, big);
  addDays(panel, 3, 4, kTableProfile, 555, 90, 141, big);
  CHECK(panel.verdicts == VERDICT_MARGIN);
  panel.told(panel.owed);
  for (int day = 5; day < 17; ++day) {
    CHECK(addWith(panel, cutDay(day, 24, 240), big) == (day < 16 ? 0 : CHANGE_MARGIN_ENDED));
  }
  const Reading r = readDays(panel.strip, 0);
  CHECK(r.sunnyDays == 2 && r.harvestDays == 0 && harvestKeepsUp(r) && panel.verdicts == 0 && panel.owed == 0);

  // What else ends the backup still does. A day covered for USE_HOLD_SEEN_MIN or more says that the
  // use is not measured where it has no figure (the LOAD current was not read: a day of 6 hours, or
  // a whole one), or one under the floor (1 Wh in 6 hours is 4 a day, under 11.52). A day covered
  // for a minute less without the figure shows nothing, and holds it.
  for (int kind = 0; kind < 3; ++kind) {
    panel = emptyPanel();
    for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
    panel.told(panel.owed);
    for (int day = 3; day < 10; ++day) CHECK(addWith(panel, cutDay(day, 24, 240), agm) == 0);
    CHECK(addWith(panel, cutDay(10, 0, USE_HOLD_SEEN_MIN - 1), agm) == 0);
    const DayMark last = kind == 0   ? cutDay(11, 0, USE_HOLD_SEEN_MIN)
                         : kind == 1 ? cutDay(11, 1, USE_HOLD_SEEN_MIN)
                                     : usePlain(11, 0);
    CHECK(addWith(panel, last, agm) == CHANGE_BACKUP_ENDED);
    CHECK(panel.verdicts == VERDICT_BIG_NEAR && panel.owed == 0);
  }
  // ... and so do the capacity taken out, and a change of the settings that could make it less
  // true (400 Ah), as nothing then judges it. A smaller battery (60 Ah) can only make it more true,
  // and holds it.
  const Settings kChanged[] = {settingsOf(70, 0, BATTERY_TYPE_AGM, 12), settingsOf(70, 400, BATTERY_TYPE_AGM, 12),
                               settingsOf(70, 60, BATTERY_TYPE_AGM, 12)};
  for (size_t k = 0; k < sizeof(kChanged) / sizeof(kChanged[0]); ++k) {
    panel = emptyPanel();
    for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
    panel.told(panel.owed);
    for (int day = 3; day < 10; ++day) CHECK(addWith(panel, cutDay(day, 24, 240), agm) == 0);
    const uint16_t c = addWith(panel, cutDay(10, 24, 240), kChanged[k]);
    CHECK(((c & CHANGE_BACKUP_ENDED) != 0) == (k < 2));
    CHECK(((panel.verdicts & VERDICT_BACKUP) != 0) == (k == 2) && (panel.owed & OWED_BACKUP) == 0);
  }

  // The same in judgeBattery() itself, on whole days 0 to 2 and then days of 4 hours to day 11: the
  // week shows nothing of the use, and holds both without one. What else ends them still does: the
  // margin gives way to too small and to weak, and ends on days that show the panel keeping up; a
  // change of the settings that could make one less true leaves it out of `cutHolds`, which ends
  // it; the backup ends without a capacity, and both without a battery that has rules. Nothing
  // begins on such a week.
  panel = emptyPanel();
  for (int day = 0; day < 3; ++day) addWith(panel, usePlain(day, 150), agm);
  for (int day = 3; day < 12; ++day) addWith(panel, cutDay(day, 24, 240), agm);
  bool blind = false;
  CHECK(useOf(panel.strip, agm, USE_END_DAYS, true, nullptr, &blind) == 0 && blind);
  Reading none;
  memset(&none, 0, sizeof(none));
  Reading keepsUp = none;
  keepsUp.sunnyDays = 2;
  keepsUp.filledDays = 2;
  CHECK(!harvestKeepsUp(none) && harvestKeepsUp(keepsUp));
  const uint8_t both = VERDICT_MARGIN | VERDICT_BACKUP;
  CHECK((judgeBattery(both, panel.strip, agm, 0, none) & both) == both);
  CHECK((judgeBattery(both, panel.strip, agm, VERDICT_WEAK, none) & both) == VERDICT_BACKUP);
  CHECK((judgeBattery(both, panel.strip, agm, VERDICT_SMALL, none) & both) == VERDICT_BACKUP);
  CHECK((judgeBattery(both, panel.strip, agm, 0, keepsUp) & both) == VERDICT_BACKUP);
  CHECK((judgeBattery(both, panel.strip, agm, 0, none, VERDICT_BACKUP) & both) == VERDICT_BACKUP);
  CHECK((judgeBattery(both, panel.strip, agm, 0, none, VERDICT_MARGIN) & both) == VERDICT_MARGIN);
  CHECK((judgeBattery(both, panel.strip, settingsOf(70, 0, BATTERY_TYPE_AGM, 12), 0, none) & both) == VERDICT_MARGIN);
  CHECK((judgeBattery(both, panel.strip, settingsOf(70, 75, BATTERY_TYPE_NONE, 12), 0, none) & both) == 0);
  CHECK((judgeBattery(0, panel.strip, agm, 0, none) & both) == 0);
}

// The worked cases of the margin and the backup.
static void testBatteryWorkedCases() {
  // 20 W on 35 Ah of AGM, with 30 Wh a day on the LOAD output: the use is 40 Wh a day, the backup
  // 210 Wh (5.2 days), and the harvest 46 Wh (1.1 days). The margin, from the third day measured,
  // and too big (C/33) from the first.
  const Settings tiny = settingsOf(20, 35, BATTERY_TYPE_AGM, 12);
  ClientPanel panel = emptyPanel();
  uint16_t changes[8];
  addDays(panel, 0, 2, kHillProfile, 150, 46, 30, tiny, changes);
  CHECK(changes[0] == CHANGE_BIG_BEGAN && changes[1] == 0 && changes[2] == CHANGE_MARGIN_BEGAN);
  CHECK(panel.verdicts == (VERDICT_BIG | VERDICT_MARGIN) && panel.status() == STATUS_MARGIN);
  CHECK(siteUse(panel) == 40 && usableWh(tiny) == 210 && marginOf(panel) == 11 && backupOf(panel) == 52);
  // ... unless too small is said: five days of the last week on which the battery took all.
  addDays(panel, 3, 4, kHillProfile, 150, 46, 30, tiny, changes);
  CHECK(changes[0] == 0 && changes[1] == (CHANGE_SMALL_BEGAN | CHANGE_MARGIN_ENDED));
  CHECK(panel.verdicts == (VERDICT_SMALL | VERDICT_BIG) && panel.owed == (OWED_BIG | OWED_SMALL));
  // 100 W on 100 Ah of LiFePO4 with the same use: 24.0 days of backup, and a harvest of 232 Wh
  // (5.8 days). Nothing.
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 740, 232, 30, settingsOf(100, 100, BATTERY_TYPE_LIFEPO4, 12));
  CHECK(panel.verdicts == 0 && siteUse(panel) == 40 && marginOf(panel) == 58 && backupOf(panel) == 240);
  // The field on the LOAD output in December: about 170 Wh on its best sunny day on which the
  // battery took all (4.3 days of 39 Wh), and 11.5 days of backup. The note alone.
  panel = emptyPanel();
  addDays(panel, 0, 2, kHillProfile, 555, 170, 29, fieldSettings());
  CHECK(panel.verdicts == VERDICT_BIG_NEAR && marginOf(panel) == 43 && backupOf(panel) == 115);
}

// ---------------------------------------------------------------------------------------------
// Bits and statuses
// ---------------------------------------------------------------------------------------------

static void testBatteryBits() {
  // The values the server's file and its site page keep.
  CHECK(VERDICT_WEAK == 0x01 && VERDICT_SMALL == 0x02 && VERDICT_SHADE == 0x04 && VERDICT_BIG == 0x08 &&
        VERDICT_BIG_NEAR == 0x10 && VERDICT_MARGIN == 0x20 && VERDICT_BACKUP == 0x40);
  CHECK(VERDICT_PANEL == 0x07 && VERDICT_BATTERY == 0x78 && VERDICT_TOLD == 0x6F && VERDICT_ALL == 0x7F);
  // The alert of kind k is bit 1 << k: 0 drop, 1 weak, 2 small, 3 shade, 4 big, 5 margin, 6 backup.
  CHECK(OWED_DROP == 1 << 0 && OWED_WEAK == 1 << 1 && OWED_SMALL == 1 << 2 && OWED_SHADE == 1 << 3 &&
        OWED_BIG == 1 << 4 && OWED_MARGIN == 1 << 5 && OWED_BACKUP == 1 << 6 && OWED_ALL == 0x7F);
  // The changes: the first eight as they were, and the battery's above them.
  CHECK(CHANGE_DROP_BEGAN == 0x01 && CHANGE_DROP_ENDED == 0x02 && CHANGE_WEAK_BEGAN == 0x04 &&
        CHANGE_WEAK_ENDED == 0x08 && CHANGE_SMALL_BEGAN == 0x10 && CHANGE_SMALL_ENDED == 0x20 &&
        CHANGE_SHADE_BEGAN == 0x40 && CHANGE_SHADE_ENDED == 0x80);
  CHECK(CHANGE_BIG_BEGAN == 0x0100 && CHANGE_BIG_ENDED == 0x0200 && CHANGE_MARGIN_BEGAN == 0x0400 &&
        CHANGE_MARGIN_ENDED == 0x0800 && CHANGE_BACKUP_BEGAN == 0x1000 && CHANGE_BACKUP_ENDED == 0x2000);
  CHECK(STATUS_BACKUP == 8 && STATUS_MARGIN == 9 && STATUS_BIG == 10);
  // judge() says only what the profiles say, judgeBattery() only what the battery's figures do.
  ClientPanel panel = panelAfter(*fortnightNamed("shade 10:30 to 11:45, hungry, clear winter"));
  CHECK((judge(0, panel.strip, 70) & (uint8_t)~VERDICT_PANEL) == 0);
  Reading r = readDays(panel.strip, 70);
  const uint8_t battery = judgeBattery(0xFF, panel.strip, settingsOf(70, 5000, BATTERY_TYPE_AGM, 24), 0, r);
  CHECK((battery & (uint8_t)~VERDICT_BATTERY) == 0);
}

// Each of what a status tells of, on a panel with a day of sun.
static void giveStatus(ClientPanel &panel, Status status) {
  switch (status) {
    case STATUS_NO_SUN: panel.darkHours = 27; break;
    case STATUS_DARK_DAY: panel.strip.add(markOf(dayEnd(1), 1440, 3)); break;
    case STATUS_DROPPING: panel.usualSunMin = 829; break;
    case STATUS_WEAK: panel.verdicts |= VERDICT_WEAK; break;
    case STATUS_SMALL: panel.verdicts |= VERDICT_SMALL; break;
    case STATUS_BACKUP: panel.verdicts |= VERDICT_BACKUP; break;
    case STATUS_MARGIN: panel.verdicts |= VERDICT_MARGIN; break;
    case STATUS_BIG: panel.verdicts |= VERDICT_BIG; break;
    case STATUS_SHADE: panel.verdicts |= VERDICT_SHADE; break;
    default: break;  // STATUS_NONE is given last; STATUS_OK is nothing
  }
}

static void testStatusOrderOfEveryPair() {
  // The one that needs a look first, of every two.
  const Status kOrder[] = {STATUS_NO_SUN, STATUS_NONE,   STATUS_DARK_DAY, STATUS_DROPPING, STATUS_WEAK, STATUS_SMALL,
                           STATUS_BACKUP, STATUS_MARGIN, STATUS_BIG,      STATUS_SHADE,    STATUS_OK};
  const size_t n = sizeof(kOrder) / sizeof(kOrder[0]);
  for (size_t i = 0; i < n; ++i) {
    for (size_t j = i; j < n; ++j) {
      ClientPanel panel = emptyPanel();
      panel.strip.add(markOf(dayEnd(0), 1440, 600));
      giveStatus(panel, kOrder[j]);
      giveStatus(panel, kOrder[i]);
      if (kOrder[i] == STATUS_NONE || kOrder[j] == STATUS_NONE) {
        panel.strip.clear();
      }
      CHECK(panel.status() == kOrder[i]);
      if (panel.status() != kOrder[i]) {
        printf("  %s with %s: %s\n", statusName(kOrder[i]), statusName(kOrder[j]), statusName(panel.status()));
      }
    }
  }
  // The note alone is OK, and changes no status.
  ClientPanel panel = emptyPanel();
  panel.strip.add(markOf(dayEnd(0), 1440, 600));
  panel.verdicts = VERDICT_BIG_NEAR;
  CHECK(panel.status() == STATUS_OK);
  panel.verdicts = VERDICT_BIG_NEAR | VERDICT_SHADE;
  CHECK(panel.status() == STATUS_SHADE);
  CHECK_TEXT(statusName(STATUS_BACKUP), "backup");
  CHECK_TEXT(statusName(STATUS_MARGIN), "margin");
  CHECK_TEXT(statusName(STATUS_BIG), "bigBattery");
  CHECK_TEXT(statusName((Status)11), "none");
}

// ---------------------------------------------------------------------------------------------
// The server's file
// ---------------------------------------------------------------------------------------------

static void testBatteryFile() {
  // Version 2 with the battery's figures in its head and each day's use.
  ClientPanel panel = emptyPanel();
  addWith(panel, usePlain(0, 141), settingsOf(70, 75, BATTERY_TYPE_AGM, 12));
  addWith(panel, useDay(1, kHillProfile, 555, 300, 141), fieldSettings());
  addWith(panel, profileDay(2, kTableProfile, 555, 75), fieldSettings());
  addWith(panel, usePlain(3, 141), fieldSettings());
  CHECK(panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && panel.owed == OWED_BACKUP);
  char text[CLIENT_JSON_MAX + 1];
  clientText(panel, text, sizeof(text));
  CHECK_TEXT(text, "[2,0,0,1796630400,64,0,80,70,75,1,12,0,0,0,0,0,0,0,0,1796630400,"
                   "1796371200,1440,600,192,549,0,0,\"\",141,"
                   "1796457600,1440,600,192,549,555,300,\"................0123456789876543210.............\",141,"
                   "1796544000,1440,600,192,549,555,75,\"..............299997555555555555552.............\",0,"
                   "1796630400,1440,600,192,549,0,0,\"\",141]");
  ClientPanel read;
  memset(&read, 0x77, sizeof(read));
  CHECK(readClientText(text, &read));
  CHECK(samePanel(read, panel));
  CHECK(isSettings(read.settings(), 70, 75, BATTERY_TYPE_AGM, 12) && read.strip.at(0).useWh == 141);
  CHECK(read.strip.at(2).useWh == 0 && read.status() == STATUS_BACKUP);
  CHECK(read.alertAt(alertKind(OWED_BACKUP)) == dayEnd(3));  // the day that began it

  // Version 1: no battery and no use.
  CHECK(readClientText("[1,829,0,1796371260,1,1796371200,1796284800,1440,829,192,549,1796371200,1440,266,203,121]",
                       &read));
  CHECK(isSettings(read.settings(), 0, 0, 0, 0) && read.strip.at(0).useWh == 0 && read.strip.at(1).useWh == 0);
  // Version 2 as it was before the battery's figures, which was never released: not read, with
  // no day, ...
  CHECK(!readClientText("[2,0,0,1796371260,0,0,70]", &read));
  CHECK(!readClientText("[2,0,0,1796371260,0,0,70,1796371200,1440,600,192,549,555,300,"
                        "\"................0123456789876543210.............\"]",
                        &read));
  // ... and with five days, whose numbers come to as many as three days of this version.
  {
    JsonDocument doc;
    JsonArray arr = doc.to<JsonArray>();
    arr.add(2);
    for (int i = 0; i < 5; ++i) arr.add(0);
    arr.add(70);
    for (int day = 0; day < 5; ++day) {
      arr.add(dayEnd(day));
      arr.add(1440);
      arr.add(600);
      arr.add(190);
      arr.add(500);
      arr.add(555);
      arr.add(300);
      arr.add(kHillProfile);
    }
    CHECK(arr.size() == CLIENT_HEAD + 3 * CLIENT_PER_DAY);
    CHECK(!readClient(doc.as<JsonArrayConst>(), &read) && empty(read));
  }

  // The head's battery figures.
  const char *const kHeads[] = {
      "2,0,0,1796371260,0,0,0,70,75,1,12,0,0,0,0,0,0,0,0,0",       // the field's figures, with nothing said
      "2,0,0,1796371260,0,0,0,0,5000,8,24,0,0,0,0,0,0,0,0,0",      // the largest
      "2,0,0,1796371260,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0",          // none
      "2,0,0,1796371260,0,0,0,0,75,7,0,0,0,0,0,0,0,0,0,0",         // LiPo, with no voltage
      "2,0,0,1796371260,16,0,8,70,150,1,12,0,0,0,0,0,0,1796371200,0,0",     // too big, and its alert owed
      "2,0,0,1796371260,0,0,16,70,75,1,12,0,0,0,0,0,0,0,0,0",      // the note
      "2,0,0,1796371260,0,0,16,140,75,2,24,0,0,0,0,0,0,0,0,0",     // ... of a flooded battery at 24 V
      // The margin needs neither label nor capacity, of a battery of custom thresholds and of lithium too.
      "2,0,0,1796371260,32,0,32,0,0,1,12,0,0,0,0,0,0,0,1796371200,0",
      "2,0,0,1796371260,32,0,32,0,0,8,24,0,0,0,0,0,0,0,1796371200,0",
      "2,0,0,1796371260,32,0,32,0,0,5,12,0,0,0,0,0,0,0,1796371200,0",
      "2,0,0,1796371260,64,0,64,0,75,6,12,0,0,0,0,0,0,0,0,1796371200",  // the backup needs a capacity
      // Too big, the margin and the backup, owed; weak and shade, too big and the backup; too small, the
      // backup and shade; the margin and the backup of GEL.
      "2,0,0,1796371260,112,0,104,70,150,1,12,0,0,0,0,0,0,1796371200,1796371200,1796371200",
      "2,0,0,1796371260,0,0,69,70,150,1,12,0,0,0,1796371200,0,1796371200,0,0,1796371200",
      "2,0,0,1796371260,0,0,70,70,75,1,12,0,0,0,0,1796371200,1796371200,0,0,1796371200",
      "2,0,0,1796371260,0,0,96,70,75,3,12,0,0,0,0,0,0,0,1796371200,1796371200",
  };
  for (size_t i = 0; i < sizeof(kHeads) / sizeof(kHeads[0]); ++i) {
    const bool taken = readHeadAndDay(kHeads[i], nullptr, &read);
    CHECK(taken);
    if (!taken) {
      printf("  not taken: %s\n", kHeads[i]);
    }
  }
  const char *const kBadHeads[] = {
      // The capacity: a whole number of Ah up to 5000.
      "2,0,0,1796371260,0,0,0,70,5001,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,65535,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,65536,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,-1,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75.5,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,\"75\",1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,null,1,12,0,0,0,0,0,0,0,0,0",
      // The kind: 0 to 8.
      "2,0,0,1796371260,0,0,0,70,75,9,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,255,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,256,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,-1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,1.5,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,null,12,0,0,0,0,0,0,0,0,0",
      // The voltage: 0, 12 or 24.
      "2,0,0,1796371260,0,0,0,70,75,1,6,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,1,36,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,1,256,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,1,-12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,1,12.5,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,1,\"12\",0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,0,70,75,1,null,0,0,0,0,0,0,0,0,0",
      // An alert of the battery owed only while it is said.
      "2,0,0,1796371260,16,0,0,70,150,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,16,0,16,70,75,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,32,0,0,0,0,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,64,0,0,0,75,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,64,0,32,0,75,1,12,0,0,0,0,0,0,0,1796371200,0",
      // Too big and the note are never both said, and neither of a battery without a rate.
      "2,0,0,1796371260,0,0,24,70,150,1,12,0,0,0,0,0,0,1796371200,0,0",
      "2,0,0,1796371260,0,0,8,0,150,1,12,0,0,0,0,0,0,1796371200,0,0",
      "2,0,0,1796371260,0,0,8,70,0,1,12,0,0,0,0,0,0,1796371200,0,0",
      "2,0,0,1796371260,0,0,8,70,150,5,12,0,0,0,0,0,0,1796371200,0,0",
      "2,0,0,1796371260,0,0,8,70,150,8,12,0,0,0,0,0,0,1796371200,0,0",
      "2,0,0,1796371260,0,0,8,70,150,1,0,0,0,0,0,0,0,1796371200,0,0",
      "2,0,0,1796371260,0,0,16,0,75,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,16,70,75,6,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,16,70,75,0,12,0,0,0,0,0,0,0,0,0",
      // The margin never with too small.
      "2,0,0,1796371260,0,0,34,70,0,1,12,0,0,0,0,1796371200,0,0,1796371200,0",
      // The margin and the backup only of a battery with rules, the backup only with a capacity.
      "2,0,0,1796371260,0,0,32,0,0,0,12,0,0,0,0,0,0,0,1796371200,0",
      "2,0,0,1796371260,0,0,32,0,0,7,12,0,0,0,0,0,0,0,1796371200,0",
      "2,0,0,1796371260,0,0,32,0,0,1,0,0,0,0,0,0,0,0,1796371200,0",
      "2,0,0,1796371260,0,0,64,0,75,0,12,0,0,0,0,0,0,0,0,1796371200",
      "2,0,0,1796371260,0,0,64,0,75,7,12,0,0,0,0,0,0,0,0,1796371200",
      "2,0,0,1796371260,0,0,64,0,75,1,0,0,0,0,0,0,0,0,0,1796371200",
      "2,0,0,1796371260,0,0,64,0,0,1,12,0,0,0,0,0,0,0,0,1796371200",
      // Bits this version does not know.
      "2,0,0,1796371260,128,0,0,70,75,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,128,70,75,1,12,0,0,0,0,0,0,0,0,0",
      "2,0,0,1796371260,0,0,127,70,150,1,12,0,0,0,1796371200,1796371200,1796371200,1796371200,1796371200,1796371200",
  };
  for (size_t i = 0; i < sizeof(kBadHeads) / sizeof(kBadHeads[0]); ++i) {
    const bool taken = readHeadAndDay(kBadHeads[i], nullptr, &read);
    CHECK(!taken);
    if (taken) {
      printf("  taken: %s\n", kBadHeads[i]);
    }
    CHECK(empty(read) && read.verdicts == 0 && read.owed == 0 && isSettings(read.settings(), 0, 0, 0, 0));
  }
  // A day's use: a whole number up to 65535.
  const char *const kProfile = "\"................0123456789876543210.............\"";
  const char *const kUses[] = {"0", "1", "39", "65535"};
  char day[160];
  for (size_t i = 0; i < sizeof(kUses) / sizeof(kUses[0]); ++i) {
    snprintf(day, sizeof(day), "1796371200,1440,600,192,549,555,300,%s,%s", kProfile, kUses[i]);
    CHECK(readHeadAndDay(nullptr, day, &read));
    CHECK(read.strip.newest()->useWh == (uint16_t)atoi(kUses[i]));
  }
  snprintf(day, sizeof(day), "1796371200,1440,600,192,549,0,0,\"\",39");
  CHECK(readHeadAndDay(nullptr, day, &read) && read.strip.newest()->useWh == 39 && !profiled(*read.strip.newest()));
  const char *const kBadUses[] = {"-1", "65536", "39.5", "\"39\"", "null", "[39]"};
  for (size_t i = 0; i < sizeof(kBadUses) / sizeof(kBadUses[0]); ++i) {
    snprintf(day, sizeof(day), "1796371200,1440,600,192,549,555,300,%s,%s", kProfile, kBadUses[i]);
    CHECK(!readHeadAndDay(nullptr, day, &read));
    CHECK(empty(read));
  }
  // The longest array: the widest of each figure (testSizes()), within CLIENT_JSON_MAX.
  CHECK(CLIENT_JSON_MAX == 1616 && CLIENT_LINE_MAX == 1664);
}

// ---------------------------------------------------------------------------------------------
// The words
// ---------------------------------------------------------------------------------------------

// The panel after three days of `prof` against `s`, each with `wh` and the use `use`.
static ClientPanel threeDays(const Settings &s, const char *prof, uint16_t wh, uint16_t use) {
  ClientPanel panel = emptyPanel();
  addDays(panel, 0, 2, prof, 555, wh, use, s);
  return panel;
}

static void testBatteryTexts() {
  char text[VERDICTS_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  // The field: the note alone, which the site page shows and nothing else tells.
  ClientPanel field = threeDays(fieldSettings(), kTableProfile, 75, 0);
  CHECK(field.verdicts == VERDICT_BIG_NEAR);
  verdictText(field, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A at a clear "
                   "noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or more");
  CHECK(plainAscii(text));
  CHECK(!describeAttention(field, text, sizeof(text)) && text[0] == '\0');
  describeVerdictAlert(field, VERDICT_BIG_NEAR, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "");
  // ... of a flooded battery, ...
  ClientPanel flooded = threeDays(settingsOf(70, 75, BATTERY_TYPE_FLOODED, 12), kTableProfile, 75, 0);
  verdictText(flooded, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A at a clear "
                   "noon, C/20; a flooded battery fills well with C/10 (7.5 A) or more");
  // ... and of two panels on the battery at 24 V.
  ClientPanel two = threeDays(settingsOf(140, 75, BATTERY_TYPE_AGM, 24), kTableProfile, 75, 0);
  verdictText(two, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) is on the big side for the solar panel (rated 140 W): about 3.7 A at a clear "
                   "noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or more");

  // Too big: 150 Ah on the KC70.
  ClientPanel big = threeDays(settingsOf(70, 150, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 0);
  CHECK(big.verdicts == VERDICT_BIG && big.owed == OWED_BIG);
  verdictText(big, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (150 Ah) is too big for the solar panel (rated 70 W): about 3.7 A at a clear noon, "
                   "C/40, under the C/20 a lead-acid battery needs to fill");
  CHECK(describeAttention(big, text, sizeof(text)));
  CHECK_TEXT(text, "the battery (150 Ah) is too big for the solar panel (rated 70 W): about 3.7 A at a clear noon, "
                   "C/40, under the C/20 a lead-acid battery needs to fill");
  describeVerdictAlert(big, VERDICT_BIG, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the battery (150 Ah) is too big for the solar panel (rated 70 W): about 3.7 A at a clear noon, "
             "C/40, under the C/20 a lead-acid battery needs to fill. A lead-acid battery that gets less than C/20 (a "
             "twentieth of its capacity in amps: 7.5 A here) never quite fills, and sulfates: it loses capacity year "
             "by year, and goes flat sooner in winter. About 142 W of panel would give C/20, and 236 W C/12; a smaller "
             "battery also helps where the site's backup allows. First check the battery's capacity and the panel's "
             "rated power in the client's settings.");
  CHECK(plainAscii(alert));
  // ... a 50 W panel on 75 Ah, ...
  ClientPanel fifty = threeDays(settingsOf(50, 75, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 0);
  verdictText(fifty, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) is too big for the solar panel (rated 50 W): about 2.6 A at a clear noon, "
                   "C/28, under the C/20 a lead-acid battery needs to fill");
  describeVerdictAlert(fifty, VERDICT_BIG, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "(a twentieth of its capacity in amps: 3.8 A here)") != nullptr);
  CHECK(strstr(alert, "About 71 W of panel would give C/20, and 118 W C/12;") != nullptr);
  // ... flooded, ...
  ClientPanel bigFlooded = threeDays(settingsOf(70, 150, BATTERY_TYPE_FLOODED, 12), kTableProfile, 75, 0);
  describeVerdictAlert(bigFlooded, VERDICT_BIG, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "About 142 W of panel would give C/20, and 283 W C/10; a smaller") != nullptr);
  // ... and at 24 V.
  ClientPanel big24 = threeDays(settingsOf(70, 75, BATTERY_TYPE_AGM, 24), kTableProfile, 75, 0);
  verdictText(big24, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) is too big for the solar panel (rated 70 W): about 1.8 A at a clear noon, "
                   "C/40, under the C/20 a lead-acid battery needs to fill");
  describeVerdictAlert(big24, VERDICT_BIG, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "3.8 A here") != nullptr);
  CHECK(strstr(alert, "About 142 W of panel would give C/20, and 236 W C/12;") != nullptr);

  // The margin: 110 Wh on the best sunny day on which the battery took all, against 42 + 10.
  ClientPanel margin = threeDays(settingsOf(0, 0, BATTERY_TYPE_AGM, 12), kHillProfile, 110, 42);
  CHECK(margin.verdicts == VERDICT_MARGIN);
  verdictText(margin, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the panel's best sunny day of the last two weeks on which the battery took all it gave covered "
                   "only 2.1 days of the site's use: 110 Wh, against 52 Wh a day");
  CHECK(describeAttention(margin, text, sizeof(text)));
  CHECK(strncmp(text, "the panel's best sunny day of the last two weeks", 48) == 0);
  describeVerdictAlert(margin, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the panel's best sunny day of the last two weeks on which the battery took all it gave covered "
             "only 2.1 days of the site's use: 110 Wh, against 52 Wh a day. On 3 of the 3 sunny days of the two weeks "
             "the battery took all the panel gave from morning to evening, so the best of them is what the panel can "
             "do. The use is what the charger's LOAD output gave, typical of the last week, with 10 Wh a day for the "
             "charger itself. A lead-acid battery gives back about 80% of the charge it takes, so a sunny day should "
             "put in about 2.5 days' worth, to cover that day and a cloudy one after it. Fit a bigger panel or cut the "
             "load, and look for shade or dirt on the panel.");
  CHECK(plainAscii(alert));
  // ... of lithium, ...
  ClientPanel marginLi = threeDays(settingsOf(0, 0, BATTERY_TYPE_LIFEPO4, 12), kHillProfile, 100, 42);
  CHECK(marginLi.verdicts == VERDICT_MARGIN);
  describeVerdictAlert(marginLi, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "covered only 1.9 days of the site's use: 100 Wh, against 52 Wh a day.") != nullptr);
  CHECK(strstr(alert, " A lithium battery gives back about 95% of the charge it takes, so a sunny day should put in "
                      "about 2.1 days' worth,") != nullptr);
  // ... of custom thresholds, ...
  ClientPanel marginCustom = threeDays(settingsOf(0, 0, BATTERY_TYPE_CUSTOM, 12), kHillProfile, 110, 42);
  describeVerdictAlert(marginCustom, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, " Judged as lead-acid, the battery gives back about 80% of the charge it takes, so a sunny day "
                      "should put in about 2.5 days' worth,") != nullptr);
  // ... and at 24 V, with a share of the sunny days.
  ClientPanel margin24 = emptyPanel();
  addDays(margin24, 0, 1, kTableProfile, 555, 60, 42, settingsOf(0, 0, BATTERY_TYPE_AGM, 24));
  addDays(margin24, 2, 4, kHillProfile, 555, 110, 42, settingsOf(0, 0, BATTERY_TYPE_AGM, 24));
  CHECK(margin24.verdicts == VERDICT_MARGIN);
  describeVerdictAlert(margin24, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "covered only 1.7 days of the site's use: 110 Wh, against 62 Wh a day. On 3 of the 5 sunny "
                      "days") != nullptr);
  CHECK(strstr(alert, "with 20 Wh a day for the charger itself.") != nullptr);

  // The backup: 75 Ah of AGM against 150 + 10 Wh a day.
  ClientPanel backup = threeDays(settingsOf(0, 75, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 150);
  CHECK(backup.verdicts == VERDICT_BACKUP);
  verdictText(backup, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) lasts only 2.8 days of the site's use (160 Wh a day) on half its charge");
  describeVerdictAlert(backup, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the battery (75 Ah) lasts only 2.8 days of the site's use (160 Wh a day) on half its charge. A 12 "
             "V battery of 75 Ah holds about 900 Wh, and a lead-acid battery should give no more than half of it (450 "
             "Wh) to last. The use is what the charger's LOAD output gave, typical of the last week, with 10 Wh a day "
             "for the charger itself. With under 3 days, a run of dark days, snow on the panel or a failed panel can "
             "flatten the battery before anyone gets there. Fit a bigger battery, with panel enough to fill it, or cut "
             "the load, and check the battery's capacity in the client's settings.");
  CHECK(plainAscii(alert));
  // ... of lithium, ...
  ClientPanel backupLi = threeDays(settingsOf(0, 75, BATTERY_TYPE_LIFEPO4, 12), kTableProfile, 75, 250);
  verdictText(backupLi, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) lasts only 2.7 days of the site's use (260 Wh a day) on 80% of its charge");
  describeVerdictAlert(backupLi, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "charge. A 12 V battery of 75 Ah holds about 900 Wh, and a lithium battery can give about 80% of "
                      "it (720 Wh). The use is") != nullptr);
  // ... of custom thresholds, ...
  ClientPanel backupCustom = threeDays(settingsOf(0, 75, BATTERY_TYPE_CUSTOM, 12), kTableProfile, 75, 150);
  describeVerdictAlert(backupCustom, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "charge. A 12 V battery of 75 Ah holds about 900 Wh, and half of it (450 Wh) is taken as usable, "
                      "as for lead-acid. The use is") != nullptr);
  // ... and at 24 V.
  ClientPanel backup24 = threeDays(settingsOf(0, 75, BATTERY_TYPE_AGM, 24), kTableProfile, 75, 300);
  verdictText(backup24, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery (75 Ah) lasts only 2.8 days of the site's use (320 Wh a day) on half its charge");
  describeVerdictAlert(backup24, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK(strstr(alert, "A 24 V battery of 75 Ah holds about 1800 Wh, and a lead-acid battery should give no more than "
                      "half of it (900 Wh) to last.") != nullptr);
  CHECK(strstr(alert, "with 20 Wh a day for the charger itself. With under 3 days,") != nullptr);

  // Several at once: the panel's first, then the battery's, each naming what it tells of. The
  // daily email leaves the note out.
  ClientPanel all = threeDays(fieldSettings(), kTableProfile, 75, 150);
  addWith(all, useDay(3, kNotchProfile, 555, 75, 150), fieldSettings());
  all.verdicts = (uint8_t)(all.verdicts | VERDICT_SHADE);  // the notch of one day is said here by hand
  CHECK(all.verdicts == (VERDICT_SHADE | VERDICT_BIG_NEAR | VERDICT_BACKUP));
  verdictText(all, VERDICT_ALL, text, sizeof(text));
  CHECK(strncmp(text, "the solar panel looks shaded", 28) == 0);
  CHECK(strstr(text, "; the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A at a "
                     "clear noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or more; the battery (75 Ah) "
                     "lasts only 2.8 days of the site's use (160 Wh a day) on half its charge") != nullptr);
  char line[ATTENTION_TEXT_MAX];
  CHECK(describeAttention(all, line, sizeof(line)));
  CHECK(strstr(line, "big side") == nullptr && strstr(line, "; the battery (75 Ah) lasts only 2.8 days") != nullptr);
  CHECK(all.status() == STATUS_BACKUP);
  // Weak with the note: the weak line alone in the daily email.
  ClientPanel weak = threeDays(fieldSettings(), kHillProfile, 20, 0);
  weak.verdicts = (uint8_t)(weak.verdicts | VERDICT_WEAK);
  CHECK(weak.verdicts == (VERDICT_WEAK | VERDICT_BIG_NEAR));
  CHECK(describeAttention(weak, line, sizeof(line)));
  CHECK(strncmp(line, "the solar panel looks weak:", 27) == 0 && strstr(line, "big side") == nullptr);
  // The dropping out, with what is told of the battery after it.
  ClientPanel drop = backup;
  drop.verdicts = (uint8_t)(drop.verdicts | VERDICT_BIG_NEAR);
  drop.usualSunMin = 829;
  CHECK(drop.status() == STATUS_DROPPING);
  CHECK(describeAttention(drop, line, sizeof(line)));
  CHECK_TEXT(line, "the solar panel drops out: sun on it for 10.0 h in the last day, 13.8 h is usual; the battery (75 "
                   "Ah) lasts only 2.8 days of the site's use (160 Wh a day) on half its charge");
  // Each alert tells of its own verdict only, and only of one that is said and told.
  ClientPanel both = threeDays(settingsOf(70, 150, BATTERY_TYPE_AGM, 12), kHillProfile, 300, 400);
  CHECK(both.verdicts == (VERDICT_BIG | VERDICT_MARGIN | VERDICT_BACKUP));
  describeVerdictAlert(both, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK(strncmp(alert, "Silas: the battery (150 Ah) lasts only", 38) == 0 && strstr(alert, "too big") == nullptr);
  describeVerdictAlert(both, VERDICT_BIG, "Silas", 0, alert, sizeof(alert));
  CHECK(strncmp(alert, "Silas: the battery (150 Ah) is too big", 38) == 0 && strstr(alert, "lasts only") == nullptr);
  const uint8_t kNone[] = {0, VERDICT_BIG | VERDICT_MARGIN, VERDICT_TOLD, VERDICT_ALL, VERDICT_BIG_NEAR, VERDICT_WEAK,
                           0x80, 0xFF};
  for (size_t i = 0; i < sizeof(kNone); ++i) {
    memset(alert, 0x7F, sizeof(alert));
    describeVerdictAlert(both, kNone[i], "Silas", 0, alert, sizeof(alert));
    CHECK_TEXT(alert, "");
  }
  ClientPanel near = both;
  near.verdicts = VERDICT_BIG_NEAR;  // said by hand: no alert all the same
  describeVerdictAlert(near, VERDICT_BIG_NEAR, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "");

  // Said of figures that can no longer be had (a file written by hand): the words without them,
  // and the alerts give the site and those words.
  ClientPanel byHand = emptyPanel();
  byHand.strip.add(markOf(dayEnd(0), 1440, 600));
  byHand.verdicts = VERDICT_BIG;
  verdictText(byHand, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery looks too big for the solar panel");
  describeVerdictAlert(byHand, VERDICT_BIG, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the battery looks too big for the solar panel");
  byHand.verdicts = VERDICT_BIG_NEAR;
  verdictText(byHand, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery looks on the big side for the solar panel");
  byHand.verdicts = VERDICT_MARGIN;
  verdictText(byHand, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel barely keeps up with the site's use");
  describeVerdictAlert(byHand, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the solar panel barely keeps up with the site's use");
  byHand.verdicts = VERDICT_BACKUP;
  verdictText(byHand, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery holds few days of the site's use");
  describeVerdictAlert(byHand, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the battery holds few days of the site's use");
  // ... the margin with a use but no harvest, and the backup with a capacity but no use.
  ClientPanel noHarvest = threeDays(settingsOf(0, 0, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 30);
  noHarvest.verdicts = VERDICT_MARGIN;
  verdictText(noHarvest, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel barely keeps up with the site's use");
  ClientPanel noUse = threeDays(settingsOf(0, 75, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 0);
  noUse.verdicts = VERDICT_BACKUP;
  verdictText(noUse, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery holds few days of the site's use");
  describeVerdictAlert(noHarvest, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the solar panel barely keeps up with the site's use");
  describeVerdictAlert(noUse, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the battery holds few days of the site's use");
  // ... the margin with one harvest day of five sunny days, under a quarter: too few to read a
  // harvest from, even once the margin is said (testHeldMarginTexts() has one of three), ...
  ClientPanel oneHarvest = emptyPanel();
  addDays(oneHarvest, 0, 3, kTableProfile, 555, 75, 30, settingsOf(0, 0, BATTERY_TYPE_AGM, 12));
  addWith(oneHarvest, useDay(4, kHillProfile, 555, 99, 30), settingsOf(0, 0, BATTERY_TYPE_AGM, 12));
  CHECK(readDays(oneHarvest.strip, 0).harvestWh == 99 && readDays(oneHarvest.strip, 0).sunnyDays == 5);
  CHECK(harvestOf(readDays(oneHarvest.strip, 0), true) == 0);
  oneHarvest.verdicts = VERDICT_MARGIN;
  verdictText(oneHarvest, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel barely keeps up with the site's use");
  describeVerdictAlert(oneHarvest, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the solar panel barely keeps up with the site's use");
  // ... the margin with a harvest but no use, and the backup with a use but no capacity.
  ClientPanel harvestOnly = threeDays(settingsOf(0, 0, BATTERY_TYPE_AGM, 12), kHillProfile, 110, 0);
  CHECK(harvestOf(readDays(harvestOnly.strip, 0)) == 110 && siteUse(harvestOnly) == 0);
  harvestOnly.verdicts = VERDICT_MARGIN;
  verdictText(harvestOnly, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel barely keeps up with the site's use");
  describeVerdictAlert(harvestOnly, VERDICT_MARGIN, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the solar panel barely keeps up with the site's use");
  ClientPanel useOnly = threeDays(settingsOf(0, 0, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 150);
  CHECK(siteUse(useOnly) == 160 && usableWh(useOnly.settings()) == 0);
  useOnly.verdicts = VERDICT_BACKUP;
  verdictText(useOnly, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the battery holds few days of the site's use");
  describeVerdictAlert(useOnly, VERDICT_BACKUP, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert, "Silas: the battery holds few days of the site's use");

  // A buffer too small: the site and what is said, cut, and never past its end.
  char tight[80];
  memset(tight, 0x7F, sizeof(tight));
  describeVerdictAlert(backup, VERDICT_BACKUP, "Silas", 0, tight, 70);
  CHECK_TEXT(tight, "Silas: the battery (75 Ah) lasts only 2.8 days of the site's use (160");
  CHECK(tight[70] == 0x7F);
  memset(tight, 0x7F, sizeof(tight));
  tight[0] = '\0';  // describeVerdicts() adds to the text that is there
  describeVerdicts(big, VERDICT_ALL, 0, tight, 20);
  CHECK_TEXT(tight, "the battery (150 Ah");
  CHECK(tight[20] == 0x7F);
  memset(tight, 0x7F, sizeof(tight));
  CHECK(describeAttention(big, tight, 30));
  CHECK_TEXT(tight, "the battery (150 Ah) is too b");
  CHECK(tight[30] == 0x7F);
}

// The panel of a full strip PROFILE_APART_SEC apart (crowdedPanel()), with the use, and the
// verdicts given by hand: the widest of each figure. The settings are those of `s`.
static ClientPanel widestBatteryPanel(const Settings &s, uint8_t verdicts) {
  ClientPanel panel = emptyPanel();
  for (uint32_t i = 0; i < STRIP_DAYS; ++i) {
    DayMark m = markOf(dayEnd(0) + i * PROFILE_APART_SEC, 1440, 1440);
    CHECK(setProfile(&m, kThreeDips, 65535, 65535));
    m.useWh = 65535;
    uint16_t changes = 0;
    CHECK(panel.addDay(m, 0, &changes, s));
  }
  panel.verdicts = verdicts;
  return panel;
}

static void testBatteryTextSizes() {
  // A clause: of all the labels, at the largest capacity, at either voltage, of either rate of
  // lead-acid, the note at 10000 W and 24 V is the longest.
  char clause[2 * CLAUSE_TEXT_MAX];
  size_t widest[2] = {0, 0};
  const uint8_t kKinds[] = {BATTERY_TYPE_AGM, BATTERY_TYPE_FLOODED};
  const uint8_t kVolts[] = {12, 24};
  const uint16_t kAh[] = {5000, 999};
  for (size_t k = 0; k < sizeof(kKinds); ++k) {
    for (size_t v = 0; v < sizeof(kVolts); ++v) {
      for (size_t a = 0; a < sizeof(kAh) / sizeof(kAh[0]); ++a) {
        for (uint32_t w = 1; w <= 65535; ++w) {
          const Settings s = settingsOf((uint16_t)w, kAh[a], kKinds[k], kVolts[v]);
          const uint8_t said = sizeSaid(s);
          if (said == 0) {
            continue;
          }
          describeSize(s, said, clause, sizeof(clause));
          const size_t length = strlen(clause);
          size_t &most = widest[said == VERDICT_BIG ? 0 : 1];
          if (length > most) {
            most = length;
          }
        }
      }
    }
  }
  CHECK(widest[0] == 154 && widest[1] == 173);
  const Settings widestNote = settingsOf(10000, 5000, BATTERY_TYPE_AGM, 24);
  describeSize(widestNote, VERDICT_BIG_NEAR, clause, sizeof(clause));
  CHECK_TEXT(clause, "the battery (5000 Ah) is on the big side for the solar panel (rated 10000 W): about 265.5 A at a "
                     "clear noon, C/19; a lead-acid battery fills well with C/12 (416.7 A) or more");
  CHECK(strlen(clause) == 173 && strlen(clause) < CLAUSE_TEXT_MAX);
  // The header's rule: the widest with its terminating zero, rounded up to 16.
  CHECK(CLAUSE_TEXT_MAX == (173 + 1 + 15) / 16 * 16);
  // The margin's and the backup's: the widest figures fit.
  ClientPanel p =
      widestBatteryPanel(settingsOf(10000, 5000, BATTERY_TYPE_LIFEPO4, 24), VERDICT_MARGIN | VERDICT_BACKUP);
  char text[VERDICTS_TEXT_MAX];
  verdictText(p, VERDICT_MARGIN, text, sizeof(text));
  CHECK_TEXT(text, "the panel's best sunny day of the last two weeks on which the battery took all it gave covered "
                   "only 1.0 days of the site's use: 65535 Wh, against 65535 Wh a day");
  CHECK(strlen(text) < CLAUSE_TEXT_MAX);
  verdictText(p, VERDICT_BACKUP, text, sizeof(text));
  CHECK_TEXT(text, "the battery (5000 Ah) lasts only 1.4 days of the site's use (65535 Wh a day) on 80% of its charge");
  CHECK(strlen(text) < CLAUSE_TEXT_MAX);

  // All that can be said of a panel at once: shade at three times of day on the server's clock,
  // the note at its widest, the margin and the backup. Weak never goes with the margin, which gives
  // way to it as it does to too small, and too big never with the note.
  const ClientPanel widestText = widestBatteryPanel(
      widestNote, (uint8_t)(VERDICT_SHADE | VERDICT_BIG_NEAR | VERDICT_MARGIN | VERDICT_BACKUP));
  const Reading r = readDays(widestText.strip, widestText.labelW);
  CHECK(r.sunnyDays == 14 && r.harvestDays == 14 && shadeSlots(widestText.strip, WITNESS_DAYS) != 0);
  verdictText(widestText, VERDICT_ALL, text, sizeof(text));
  CHECK_TEXT(text, "the solar panel looks shaded from 05:00 to 05:30 and 06:30 to 07:00 and other times (server time); "
                   "the battery (5000 Ah) is on the big side for the solar panel (rated 10000 W): about 265.5 A at a "
                   "clear noon, C/19; a lead-acid battery fills well with C/12 (416.7 A) or more; the panel's best "
                   "sunny day of the last two weeks on which the battery took all it gave covered only 1.0 days of the "
                   "site's use: 65535 Wh, against 65535 Wh a day; the battery (5000 Ah) lasts only 0.9 days of the "
                   "site's use (65535 Wh a day) on half its charge");
  CHECK(strlen(text) == 531 && strlen(text) < VERDICTS_TEXT_MAX);
  CHECK(VERDICTS_TEXT_MAX == (531 + 1 + 15) / 16 * 16);
  CHECK(plainAscii(text));
  // The site page's status carries all of it.
  JsonDocument doc;
  CHECK(writeStatus(widestText, doc.to<JsonObject>(), -360));
  CHECK_TEXT(doc["txt"].as<const char *>(), text);

  // The daily email's longest line: the dropping out, with the shade, too big at its widest, the
  // margin and the backup.
  ClientPanel widestLine = widestBatteryPanel(settingsOf(1000, 5000, BATTERY_TYPE_AGM, 24),
                                              (uint8_t)(VERDICT_SHADE | VERDICT_BIG | VERDICT_MARGIN | VERDICT_BACKUP));
  widestLine.usualSunMin = 1440;
  CHECK(widestLine.status() == STATUS_DROPPING);
  char line[ATTENTION_TEXT_MAX];
  memset(line, 0x7F, sizeof(line));
  CHECK(describeAttention(widestLine, line, sizeof(line), -360));
  CHECK_TEXT(line, "the solar panel drops out: sun on it for 24.0 h in the last day, 24.0 h is usual; it looks shaded "
                   "from 05:00 to 05:30 and 06:30 to 07:00 and other times (server time); the battery (5000 Ah) is too "
                   "big for the solar panel (rated 1000 W): about 26.5 A at a clear noon, C/188, under the C/20 a "
                   "lead-acid battery needs to fill; the panel's best sunny day of the last two weeks on which the "
                   "battery took all it gave covered only 1.0 days of the site's use: 65535 Wh, against 65535 Wh a "
                   "day; the battery (5000 Ah) lasts only 0.9 days of the site's use (65535 Wh a day) on half its "
                   "charge");
  CHECK(strlen(line) == 581 && strlen(line) < ATTENTION_TEXT_MAX);
  CHECK(ATTENTION_TEXT_MAX == (581 + 1 + 15) / 16 * 16);
  CHECK(plainAscii(line));

  // The alerts at their longest, for the longest site name. The margin's, of custom thresholds:
  char alert[VERDICT_ALERT_TEXT_MAX];
  CHECK(strlen(kLongestSite) == 63);
  const ClientPanel custom =
      widestBatteryPanel(settingsOf(10000, 5000, BATTERY_TYPE_CUSTOM, 24), VERDICT_MARGIN | VERDICT_BACKUP);
  describeVerdictAlert(custom, VERDICT_MARGIN, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "On 14 of the 14 sunny days") != nullptr && strstr(alert, "Judged as lead-acid") != nullptr &&
        strstr(alert, "dirt on the panel.") != nullptr);
  CHECK(strlen(alert) == 744 && strlen(alert) < VERDICT_ALERT_TEXT_MAX);
  CHECK(VERDICT_ALERT_TEXT_MAX == (744 + 1 + 15) / 16 * 16);
  CHECK(plainAscii(alert));
  // ... the backup's, of lead-acid at 24 V (its sentence of the battery is the longest), ...
  const ClientPanel lead =
      widestBatteryPanel(settingsOf(1000, 5000, BATTERY_TYPE_AGM, 24), VERDICT_BIG | VERDICT_MARGIN | VERDICT_BACKUP);
  describeVerdictAlert(lead, VERDICT_BACKUP, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "A 24 V battery of 5000 Ah holds about 120000 Wh, and a lead-acid battery should give no more "
                      "than half of it (60000 Wh) to last.") != nullptr);
  CHECK(strstr(alert, "client's settings.") != nullptr);
  CHECK(strlen(alert) == 658 && plainAscii(alert));
  // ... and too big's.
  describeVerdictAlert(lead, VERDICT_BIG, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "(a twentieth of its capacity in amps: 250.0 A here)") != nullptr);
  CHECK(strstr(alert, "About 9416 W of panel would give C/20, and 15693 W C/12;") != nullptr);
  CHECK(strstr(alert, "client's settings.") != nullptr);
  CHECK(strlen(alert) == 621 && plainAscii(alert));
  ClientPanel leadFlooded = lead;
  leadFlooded.batteryType = BATTERY_TYPE_FLOODED;
  describeVerdictAlert(leadFlooded, VERDICT_BIG, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strstr(alert, "About 9416 W of panel would give C/20, and 18832 W C/10;") != nullptr);
  CHECK(strlen(alert) < VERDICT_ALERT_TEXT_MAX);
  // The lithium margin's and backup's, each shorter.
  const ClientPanel lithium =
      widestBatteryPanel(settingsOf(10000, 5000, BATTERY_TYPE_LIFEPO4, 24), VERDICT_MARGIN | VERDICT_BACKUP);
  describeVerdictAlert(lithium, VERDICT_MARGIN, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strlen(alert) < 744 && strstr(alert, "dirt on the panel.") != nullptr);
  describeVerdictAlert(lithium, VERDICT_BACKUP, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strlen(alert) < 658 && strstr(alert, "client's settings.") != nullptr);
  describeVerdictAlert(custom, VERDICT_BACKUP, kLongestSite, -360, alert, sizeof(alert));
  CHECK(strlen(alert) < 658 && strstr(alert, "client's settings.") != nullptr);
}

// ---------------------------------------------------------------------------------------------
// The panels' rated power in the words
// ---------------------------------------------------------------------------------------------

// How many times `word` is in `text`.
static size_t timesIn(const char *text, const char *word) {
  size_t times = 0;
  for (const char *at = strstr(text, word); at != nullptr; at = strstr(at + 1, word)) {
    ++times;
  }
  return times;
}

// Two panels of 70 W, as the config page saves them: 140 W in all, a figure that no label shows,
// as the label of each panel says 70 W. The words give it as the panel's rated power: weak, too
// small, and the battery too big for the panel or on the big side, in the daily email's line, the
// alerts and the site page's status. "Label" is said only of the figures of one panel, which the
// weak panel's alert asks to check in the client's settings.
static void testRatedPowerOfTwoPanels() {
  const char *const kTwo = "\"solarPanel\":{\"model\":\"KC70\",\"watts\":70,\"count\":2}";
  char json[256];
  snprintf(json, sizeof(json), "{%s}", kTwo);
  const Settings two = settingsText(json);
  CHECK(isSettings(two, 140, 0, 0, 0));
  char line[ATTENTION_TEXT_MAX];
  char alert[VERDICT_ALERT_TEXT_MAX];
  char status[640];

  // Weak: a best half hour of 42.0 W, under half of 140 W, said on the third day.
  ClientPanel weak = emptyPanel();
  for (int day = 0; day < 3; ++day) {
    CHECK(addWith(weak, profileDay(day, kHillProfile, 420, 258), two) == (day == 2 ? CHANGE_WEAK_BEGAN : 0));
  }
  CHECK(weak.verdicts == VERDICT_WEAK && weak.labelW == 140);
  CHECK(describeAttention(weak, line, sizeof(line)));
  CHECK_TEXT(line, "the solar panel looks weak: its best half hour in 3 days gave 42.0 W, under half its rated 140 W");
  describeVerdictAlert(weak, VERDICT_WEAK, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks weak: its best half hour in 3 days gave 42.0 W, under half its rated 140 W. "
             "On 3 of those days the battery took all the panel gave through the middle of the day, so the panel set "
             "that figure and not the battery. Look for dirt or damage on the panel, a failed bypass diode or a poor "
             "connection, and check the label figures in the client's settings.");
  CHECK(timesIn(alert, "label") == 1 && timesIn(alert, "check the label figures in the client's settings.") == 1);
  statusText(weak, status, sizeof(status));
  CHECK_TEXT(status, "{\"st\":\"weak\",\"at\":1796544000,\"day\":1796544000,\"sun\":600,\"v\":19.2,\"w\":54.9,"
                     "\"vd\":1,\"txt\":\"the solar panel looks weak: its best half hour in 3 days gave 42.0 W, under "
                     "half its rated 140 W\",\"pk\":42,\"lbl\":140}");

  // Too small: 111.0 W at its best, which is not weak, and the battery took all it gave on the
  // five days.
  ClientPanel small = emptyPanel();
  for (int day = 0; day < 5; ++day) {
    CHECK(addWith(small, profileDay(day, kHillProfile, 1110, 706), two) == (day == 4 ? CHANGE_SMALL_BEGAN : 0));
  }
  CHECK(small.verdicts == VERDICT_SMALL);
  CHECK(describeAttention(small, line, sizeof(line)));
  CHECK(timesIn(line, "label") == 0);
  describeVerdictAlert(small, VERDICT_SMALL, "Silas", 0, alert, sizeof(alert));
  CHECK_TEXT(alert,
             "Silas: the solar panel looks too small for this site: the battery took all it gave on 5 days of the last "
             "week. It took everything from morning to evening, so it did not fill. The panel itself is not the weak "
             "part: its best half hour gave 111.0 W, against its rated 140 W. The site uses more than the panel puts "
             "back: a bigger panel or a smaller load.");
  statusText(small, status, sizeof(status));
  CHECK(strstr(status, "\"vd\":2,") != nullptr && strstr(status, "\"pk\":111,\"lbl\":140}") != nullptr);
  CHECK(timesIn(status, "label") == 0);

  // A battery too big for the two: 300 Ah of AGM at 12 V, about C/40.
  snprintf(json, sizeof(json), "{%s,\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":300}}",
           kTwo);
  const Settings bigOnTwo = settingsText(json);
  CHECK(isSettings(bigOnTwo, 140, 300, BATTERY_TYPE_AGM, 12));
  ClientPanel big = emptyPanel();
  addDays(big, 0, 2, kTableProfile, 1110, 600, 0, bigOnTwo);
  CHECK(big.verdicts == VERDICT_BIG);
  const char *const kBigWords = "the battery (300 Ah) is too big for the solar panel (rated 140 W): about 7.4 A at a "
                                "clear noon, C/40, under the C/20 a lead-acid battery needs to fill";
  CHECK(describeAttention(big, line, sizeof(line)));
  CHECK_TEXT(line, kBigWords);
  describeVerdictAlert(big, VERDICT_BIG, "Silas", 0, alert, sizeof(alert));
  CHECK(strncmp(alert, "Silas: ", 7) == 0 && strncmp(alert + 7, kBigWords, strlen(kBigWords)) == 0);
  CHECK(strstr(alert, ". About 283 W of panel would give C/20, and 471 W C/12;") != nullptr);
  CHECK(timesIn(alert, "label") == 0);
  statusText(big, status, sizeof(status));
  // (Its days are tables, on which the battery was full by mid-morning: no best half hour.)
  CHECK(strstr(status, kBigWords) != nullptr && strstr(status, "\"lbl\":140,\"bah\":300}") != nullptr &&
        strstr(status, "\"pk\"") == nullptr);

  // ... and on the big side, the site page's note: 150 Ah, about C/20.
  snprintf(json, sizeof(json), "{%s,\"batteryConfig\":{\"batteryType\":1,\"nominalVoltage\":12,\"capacityAh\":150}}",
           kTwo);
  ClientPanel note = emptyPanel();
  addDays(note, 0, 2, kTableProfile, 1110, 600, 0, settingsText(json));
  CHECK(note.verdicts == VERDICT_BIG_NEAR);
  statusText(note, status, sizeof(status));
  CHECK_TEXT(status, "{\"st\":\"ok\",\"at\":1796544000,\"day\":1796544000,\"sun\":600,\"v\":19.2,\"w\":54.9,"
                     "\"vd\":16,\"txt\":\"the battery (150 Ah) is on the big side for the solar panel (rated 140 W): "
                     "about 7.4 A at a clear noon, C/20; a lead-acid battery fills well with C/12 (12.5 A) or more\","
                     "\"lbl\":140,\"bah\":150}");
}

// ---------------------------------------------------------------------------------------------
// The site page's status
// ---------------------------------------------------------------------------------------------

static void testBatteryStatus() {
  char text[1024];
  // The field with the TankAlarm on the LOAD output: 29 Wh a day and the charger's 10, so the
  // battery's 450 Wh last 11.5 days. The note in the words, the capacity, the use and the days. No
  // best half hour: the days are tables, on which the battery was full by mid-morning.
  ClientPanel field = threeDays(fieldSettings(), kTableProfile, 75, 29);
  statusText(field, text, sizeof(text));
  CHECK_TEXT(text, "{\"st\":\"ok\",\"at\":1796544000,\"day\":1796544000,\"sun\":600,\"v\":19.2,\"w\":54.9,\"vd\":16,"
                   "\"txt\":\"the battery (75 Ah) is on the big side for the solar panel (rated 70 W): about 3.7 A "
                   "at a clear noon, C/20; a lead-acid battery fills well with C/12 (6.3 A) or "
                   "more\",\"lbl\":70,\"bah\":75,\"use\":39,\"bk\":11.5}");
  // On the battery's posts: no use, and the capacity alone.
  ClientPanel posts = threeDays(fieldSettings(), kTableProfile, 75, 0);
  statusText(posts, text, sizeof(text));
  CHECK(strstr(text, "\"lbl\":70,\"bah\":75}") != nullptr && strstr(text, "\"use\"") == nullptr);
  // Two days measured are not enough to show the use.
  ClientPanel twoDays = emptyPanel();
  addDays(twoDays, 0, 1, kTableProfile, 555, 75, 29, fieldSettings());
  statusText(twoDays, text, sizeof(text));
  CHECK(strstr(text, "\"bah\":75}") != nullptr);
  // The backup said: the use of the days that keep it said, and its days.
  ClientPanel backup = threeDays(settingsOf(0, 75, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 150);
  for (int day = 3; day <= 8; ++day) addWith(backup, useDay(day, kTableProfile, 555, 75, 0), backup.settings());
  CHECK(backup.verdicts == VERDICT_BACKUP);
  statusText(backup, text, sizeof(text));
  CHECK(strstr(text, "\"st\":\"backup\"") != nullptr && strstr(text, "\"vd\":64,") != nullptr);
  CHECK(strstr(text, "\"bah\":75,\"use\":160,\"bk\":2.8}") != nullptr && strstr(text, "\"pk\"") == nullptr);
  // Lithium: 80% of the charge.
  ClientPanel lithium = threeDays(settingsOf(0, 100, BATTERY_TYPE_LIFEPO4, 12), kTableProfile, 75, 30);
  statusText(lithium, text, sizeof(text));
  CHECK(strstr(text, "\"bah\":100,\"use\":40,\"bk\":24}") != nullptr);
  // A battery with no rules: the use, which the site page shows, and nothing of its capacity.
  ClientPanel unwatched = threeDays(settingsOf(70, 75, 0, 12), kTableProfile, 75, 30);
  statusText(unwatched, text, sizeof(text));
  CHECK(strstr(text, "\"lbl\":70,\"use\":40}") != nullptr);
  ClientPanel lipo = threeDays(settingsOf(70, 75, BATTERY_TYPE_LIPO, 12), kTableProfile, 75, 30);
  statusText(lipo, text, sizeof(text));
  CHECK(strstr(text, "\"lbl\":70,\"use\":40}") != nullptr);
  // No voltage: no use.
  ClientPanel noVolts = threeDays(settingsOf(70, 75, BATTERY_TYPE_AGM, 0), kTableProfile, 75, 30);
  statusText(noVolts, text, sizeof(text));
  CHECK(strstr(text, "\"lbl\":70}") != nullptr);
  // No capacity: the use, without the days.
  ClientPanel noAh = threeDays(settingsOf(70, 0, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 30);
  statusText(noAh, text, sizeof(text));
  CHECK(strstr(text, "\"lbl\":70,\"use\":40}") != nullptr);
  // Too big and the margin in the status, with their words.
  ClientPanel big = threeDays(settingsOf(70, 150, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 0);
  statusText(big, text, sizeof(text));
  CHECK(strstr(text, "{\"st\":\"bigBattery\",") != nullptr);
  CHECK(strstr(text, "\"vd\":8,\"txt\":\"the battery (150 Ah) is too big") != nullptr);
  ClientPanel margin = threeDays(settingsOf(0, 0, BATTERY_TYPE_AGM, 12), kHillProfile, 110, 42);
  statusText(margin, text, sizeof(text));
  CHECK(strstr(text, "{\"st\":\"margin\",") != nullptr && strstr(text, "\"vd\":32,") != nullptr);
  CHECK(strstr(text, "\"pk\":55.5,\"use\":52}") != nullptr);
}

// ---------------------------------------------------------------------------------------------
// Freshness, late days, and the way from the client
// ---------------------------------------------------------------------------------------------

static void testBatteryFreshness() {
  // A battery verdict is as old as the newest day: the daily email leaves a panel out once that
  // is older than FRESH_SEC (fresh()), and the site page shows its badge as old.
  ClientPanel backup = threeDays(settingsOf(0, 75, BATTERY_TYPE_AGM, 12), kTableProfile, 75, 150);
  CHECK(backup.status() == STATUS_BACKUP && statusAt(backup) == dayEnd(2));
  CHECK(fresh(backup, (double)dayEnd(2) + FRESH_SEC));
  CHECK(!fresh(backup, (double)dayEnd(2) + FRESH_SEC + 1.0));
  // Verdicts change only with a day: an alarm note after it makes it no newer.
  CHECK(backup.say(dayEnd(2) + 3600, 0));
  CHECK(statusAt(backup) == dayEnd(2) && !fresh(backup, (double)dayEnd(2) + FRESH_SEC + 1.0));
  // A new day brings it up to date.
  addWith(backup, usePlain(3, 150), backup.settings());
  CHECK(fresh(backup, (double)dayEnd(2) + FRESH_SEC + 1.0) && backup.verdicts == VERDICT_BACKUP);
}

static void testBatteryLateDays() {
  const Settings agm = settingsOf(0, 75, BATTERY_TYPE_AGM, 12);
  // A late day is judged with the rest: the third day measured, arriving last, begins the backup.
  ClientPanel panel = emptyPanel();
  CHECK(addWith(panel, usePlain(1, 141), agm) == 0);
  CHECK(addWith(panel, usePlain(2, 141), agm) == 0);
  CHECK(addWith(panel, usePlain(0, 141), agm) == CHANGE_BACKUP_BEGAN);
  CHECK(panel.verdicts == VERDICT_BACKUP && panel.strip.newest()->end == dayEnd(2));
  // The same day again, with the same settings, changes nothing.
  const ClientPanel before = panel;
  CHECK(addWith(panel, usePlain(1, 141), agm) == 0);
  CHECK(samePanel(panel, before));
  // ... but with its use corrected it is judged again: the backup ends.
  CHECK(addWith(panel, usePlain(1, 20), agm) == 0);
  CHECK(addWith(panel, usePlain(0, 20), agm) == CHANGE_BACKUP_ENDED);
  CHECK(panel.verdicts == 0 && panel.owed == 0);
  // A late day is judged against the settings as they are when it is taken.
  CHECK(addWith(panel, usePlain(0, 141), settingsOf(70, 150, BATTERY_TYPE_AGM, 12)) == CHANGE_BIG_BEGAN);
  // A day older than a full strip is not taken, and changes nothing.
  ClientPanel full = emptyPanel();
  for (int day = 1; day <= 14; ++day) addWith(full, usePlain(day, 141), agm);
  CHECK(full.verdicts == VERDICT_BACKUP);
  uint16_t changes = 0xFFFF;
  CHECK(!full.addDay(usePlain(0, 141), 0, &changes, settingsOf(70, 150, BATTERY_TYPE_AGM, 12)));
  CHECK(changes == 0 && full.verdicts == VERDICT_BACKUP && full.batteryAh == 75);
  // An arrival is taken with the settings given, and an alarm note with none needed.
  ClientPanel taken = emptyPanel();
  Arrival arrival;
  for (int day = 0; day < 3; ++day) {
    CHECK(arrivalOf("dev:1", ARRIVAL_DAY, usePlain(day, 141), 0, &arrival));
    changes = 0xFFFF;
    CHECK(takeArrival(arrival, &taken, &changes, agm));
    CHECK(changes == (day == 2 ? CHANGE_BACKUP_BEGAN : 0));
  }
  CHECK(arrivalOf("dev:1", ARRIVAL_SAID, markOf(dayEnd(2) + 60, 0, 0), 27, &arrival));
  changes = 0xFFFF;
  CHECK(takeArrival(arrival, &taken, &changes) && changes == 0);
  CHECK(taken.verdicts == VERDICT_BACKUP && taken.status() == STATUS_NO_SUN);
}

// The client's day with its use, as the client of this version reports it ("use", Wh to tenths,
// added here to what writeDay() writes), through Notehub to the server.
struct BatterySite {
  ClockRig rig;
  ClientPanel panel;
  Settings settings;
  bool hungry;
  float useWh;
  uint16_t lastChanges;
  // The link is down for 25 minutes of each half hour from 10:00 to 14:00 UTC (no poll succeeds):
  // see testEnergyOfHalfHoursInPart(). The use is a steady draw, of which the report has what the
  // polls covered.
  bool gaps;

  BatterySite(const Settings &s, bool takesAll, float use)
      : rig(kMidnight + 5 * kHourSec), settings(s), hungry(takesAll), useWh(use), lastChanges(0), gaps(false) {
    memset(&panel, 0, sizeof(panel));
    rig.start(kNight);
  }

  // Sun from 07:00 to 17:00 UTC: a hill of up to 4 A, or, with a battery that fills, 0.5 A from
  // 09:30 on.
  Sample at(uint32_t minute) const {
    if (minute < 420 || minute >= 1020) {
      return kNight;
    }
    float amps = 4.0f * (float)sin(3.14159265 * ((double)minute - 420.0) / 600.0);
    if (!hungry && minute >= 570 && amps > 0.5f) {
      amps = 0.5f;
    }
    return sampleOf(13.0f, 17.5f, amps);
  }

  void day() {
    for (uint32_t i = 0; i < 1440; ++i) {
      const uint32_t minute = ((rig.epoch - kMidnight) / 60U) % 1440U;
      if (gaps && minute >= 600 && minute < 840 && minute % 30 >= 6) {
        rig.nowMs += 60000UL;
        rig.epoch += 60U;
        continue;
      }
      rig.after(60, at(minute));
    }
    JsonDocument note;
    JsonObject out = note["solar"]["panel"].to<JsonObject>();
    writeDay(rig.watch.today(), rig.watch.alert(), rig.watch.darkSec(), out);
    writeProfile(rig.watch.slots(), out);
    if (useWh >= 0.0f) {
      out["use"] = tenths(gaps ? useWh * (float)rig.watch.today().seenSec / 86400.0f : useWh);
    }
    rig.watch.finishDay(rig.nowMs);
    char wire[400];
    const size_t length = serializeJson(note, wire, sizeof(wire));
    CHECK(length > 0 && length < sizeof(wire));
    JsonDocument received;
    CHECK(deserializeJson(received, wire) == DeserializationError::Ok);
    DayMark mark;
    uint16_t darkHours = 0;
    CHECK(readDay(received["solar"]["panel"].as<JsonObjectConst>(), rig.epoch, &mark, &darkHours));
    CHECK(panel.addDay(mark, darkHours, &lastChanges, settings));
  }
};

static void testBatteryEndToEnd() {
  // The field with the TankAlarm on the LOAD output (1.2 W, 28.8 Wh a day): a battery that fills
  // by mid-morning, and the note alone, for two weeks.
  BatterySite field(fieldSettings(), false, 28.8f);
  for (int day = 0; day < 14; ++day) {
    field.day();
    CHECK(field.lastChanges == 0);
  }
  CHECK(field.panel.verdicts == VERDICT_BIG_NEAR && field.panel.owed == 0 && field.panel.status() == STATUS_OK);
  CHECK(siteUse(field.panel) == 39 && backupOf(field.panel) == 115);
  char line[ATTENTION_TEXT_MAX];
  CHECK(!describeAttention(field.panel, line, sizeof(line)));
  // The same on the battery's posts: no use, nothing more.
  BatterySite posts(fieldSettings(), false, -1.0f);
  for (int day = 0; day < 7; ++day) posts.day();
  CHECK(posts.panel.verdicts == VERDICT_BIG_NEAR && siteUse(posts.panel) == 0);
  // 150 Wh a day on 75 Ah: the backup from the third day measured.
  BatterySite hungry(settingsOf(70, 75, BATTERY_TYPE_AGM, 12), false, 150.0f);
  hungry.day();
  CHECK(hungry.lastChanges == 0);
  hungry.day();
  CHECK(hungry.lastChanges == 0);
  hungry.day();
  CHECK(hungry.lastChanges == CHANGE_BACKUP_BEGAN);
  CHECK(hungry.panel.verdicts == (VERDICT_BIG_NEAR | VERDICT_BACKUP) && hungry.panel.owed == OWED_BACKUP);
  CHECK(siteUse(hungry.panel) == 160 && backupOf(hungry.panel) == 28);
  // A panel that barely keeps up: the battery took all it gave each day (no label, so that too
  // small is not said), against 130 Wh a day.
  BatterySite margin(settingsOf(0, 75, BATTERY_TYPE_AGM, 12), true, 130.0f);
  margin.day();
  margin.day();
  CHECK(margin.lastChanges == 0 && margin.panel.verdicts == 0);
  margin.day();
  CHECK(margin.lastChanges == CHANGE_MARGIN_BEGAN && margin.panel.verdicts == VERDICT_MARGIN);
  const Reading r = readDays(margin.panel.strip, 0);
  CHECK(r.harvestDays == 3 && r.sunnyDays == 3 && marginOf(margin.panel) < MARGIN_TENTHS);
}

// A panel that keeps up, with polls that miss most of each half hour through the middle of the day.
// The hungry battery of testBatteryEndToEnd()'s margin site against 100 Wh a day, 110 with the
// charger's own: a sunny day puts in 3.0 days' worth, over the line. With the gaps of
// testEnergyOfHalfHoursInPart() polls cover 1240 minutes of each day, and 5 or 6 of each half hour
// from 10:00 to 14:00: the days are whole, judged and harvest days all the same. Counted only where
// polls covered them, their energy would be half the panel's, and the margin would be said on the
// third day. Each half hour counts whole at the power its polls read (profileOf()), and the use is
// per 24 hours covered (usePerDay()), so the site reads as the one without gaps.
static void testMarginWithMiddayGaps() {
  BatterySite whole(settingsOf(0, 75, BATTERY_TYPE_AGM, 12), true, 100.0f);
  BatterySite gappy(settingsOf(0, 75, BATTERY_TYPE_AGM, 12), true, 100.0f);
  gappy.gaps = true;
  for (int day = 0; day < 7; ++day) {
    whole.day();
    gappy.day();
    CHECK(whole.lastChanges == 0 && gappy.lastChanges == 0);
    CHECK(gappy.panel.strip.newest()->seenMin == 1240 && whole.panel.strip.newest()->seenMin == 1440);
  }
  CHECK(whole.panel.verdicts == 0 && gappy.panel.verdicts == 0 && gappy.panel.owed == 0);
  const Reading w = readDays(whole.panel.strip, 0);
  const Reading g = readDays(gappy.panel.strip, 0);
  CHECK(w.sunnyDays == 7 && w.harvestDays == 7 && g.sunnyDays == 7 && g.harvestDays == 7);
  // The same harvest within 1% (the polls of a half hour in part read its start), and the same use.
  const uint32_t wh = harvestOf(w);
  const uint32_t gh = harvestOf(g);
  CHECK(wh >= 320 && wh <= 340 && gh * 100UL >= wh * 99UL && gh * 100UL <= wh * 101UL);
  CHECK(siteUse(whole.panel) == 110 && siteUse(gappy.panel) == 110);
  CHECK(marginOf(whole.panel) >= 29 && marginOf(gappy.panel) >= 29);
}

// A site at the low voltage disconnect, from the client's polls to the server's verdicts, with the
// client's flash copy as the client sketch keeps it: written at each daily report, and 6 hours
// after the write before (PANEL_DAY_SAVE_INTERVAL_MS, by millis(), which starts over with each
// start). The sketch's other writes, at an event and at the end of a long time without sun that
// the copy holds, do not come here: there is no alarm, and every copy is written in the sun. No
// label, so that too small is not said; 75 Ah of AGM at 12 V; the TankAlarm on the LOAD output,
// 0.5 A at 12.6 V (151 Wh a day, 161 with the charger's own); the sun a hill of up to 4 A from
// 07:00 to 17:00 UTC, all of which the battery takes; the daily report at 12:00 UTC.
struct DisconnectSite {
  Watch watch;
  ClientPanel panel;
  Settings settings;
  uint32_t epoch;    // the client's clock
  uint32_t nowMs;    // its millis()
  uint32_t savedMs;  // ... at the last write of the copy
  bool on;           // the disconnect lets the client run
  char copy[STATE_JSON_MAX + 1];
  unsigned reports;
  unsigned shortReports;  // ... of days that polls covered for under USE_HOLD_SEEN_MIN
  unsigned blindReports;  // ... after which the margin or the backup is said with no use read
  uint16_t changes[20];   // what each report changed

  DisconnectSite()
      : settings(settingsOf(0, 75, BATTERY_TYPE_AGM, 12)), epoch(kMidnight - 12U * kHourSec), nowMs(5000UL),
        savedMs(0), on(true), reports(0), shortReports(0), blindReports(0) {
    memset(&panel, 0, sizeof(panel));
    memset(changes, 0, sizeof(changes));
    copy[0] = '\0';
    watch.addPoll(nowMs, at(12U * 60U), epoch, 0.5f);
  }

  static Sample at(uint32_t minute) {
    if (minute < 420 || minute >= 1020) {
      return sampleOf(12.6f, 0.0f, 0.03f);
    }
    return sampleOf(12.6f, 17.5f, 4.0f * (float)sin(3.14159265 * ((double)minute - 420.0) / 600.0));
  }

  void save() {
    JsonDocument doc;
    writeState(watch, doc.to<JsonObject>());
    const size_t length = serializeJson(doc, copy, sizeof(copy));
    CHECK(length > 0 && length < sizeof(copy));
    savedMs = nowMs;
  }

  // The daily report, as the client sketch makes it (appendPanelDayToDaily(), finishPanelDay()),
  // through Notehub to the server, which sends what is owed at once.
  void report() {
    JsonDocument note;
    JsonObject out = note["solar"]["panel"].to<JsonObject>();
    writeDay(watch.today(), watch.alert(), watch.darkSec(), out);
    if (watch.turnTo(epoch)) {
      writeProfile(watch.slots(), out);
    }
    watch.finishDay(nowMs);
    save();
    char wire[400];
    const size_t length = serializeJson(note, wire, sizeof(wire));
    CHECK(length > 0 && length < sizeof(wire));
    JsonDocument received;
    CHECK(deserializeJson(received, wire) == DeserializationError::Ok);
    DayMark mark;
    uint16_t darkHours = 0;
    CHECK(readDay(received["solar"]["panel"].as<JsonObjectConst>(), epoch, &mark, &darkHours));
    uint16_t changed = 0;
    CHECK(panel.addDay(mark, darkHours, &changed, settings));
    panel.told(panel.owed);
    if (reports < sizeof(changes) / sizeof(changes[0])) {
      changes[reports] = changed;
    }
    ++reports;
    if (mark.seenMin < USE_HOLD_SEEN_MIN) {
      ++shortReports;
    }
    if ((panel.verdicts & (VERDICT_MARGIN | VERDICT_BACKUP)) != 0 && siteUse(panel) == 0) {
      ++blindReports;
    }
  }

  // A minute on. While the battery is flat, from the report of day 2 to that of day 12, the
  // disconnect cuts the client off at 17:40 and lets it back on at 07:45: it starts from its flash
  // copy, with millis() from 5 seconds, and its first poll stands for no time.
  void minute() {
    epoch += 60U;
    const uint32_t m = (epoch % kDaySec) / 60U;
    const bool flat = epoch > kMidnight + 2U * kDaySec + 12U * kHourSec && epoch < kMidnight + 12U * kDaySec + 12U * kHourSec;
    if (on && flat && m == 17U * 60U + 40U) {
      on = false;
    }
    if (!on) {
      if (m == 7U * 60U + 45U) {
        on = true;
        watch = Watch();
        bool noMemory = false;
        CHECK(readStateText(copy, &watch, &noMemory));
        nowMs = 5000UL;
        savedMs = 0;
        watch.addPoll(nowMs, at(m), epoch, 0.5f);
      }
      return;
    }
    nowMs += 60000UL;
    watch.addPoll(nowMs, at(m), epoch, 0.5f);
    if (m == 12U * 60U) {
      report();
    }
    if (nowMs - savedMs >= 6UL * kHourSec * 1000UL) {
      save();
    }
  }
};

// The days at the disconnect, end to end: three whole days say the margin and the backup (each with
// its email), then ten days covered from 07:45 to the report at 12:00 (255 minutes), then whole
// days again. From day 9 the week holds no whole day: it shows nothing of the use, and holds both,
// with no use on the page, until the whole days give it again. Nothing ends, and nothing is said
// twice. (Before, both ended on day 9, and began again on day 15, with a second email each.)
static void testDisconnectEndToEnd() {
  DisconnectSite site;
  for (uint32_t i = 0; i < 17U * 1440U; ++i) {
    site.minute();
  }
  CHECK(site.reports == 17 && site.shortReports == 10 && site.blindReports == 4);
  unsigned changedOn = 0;
  for (unsigned day = 0; day < site.reports; ++day) {
    const uint16_t want = day == 2 ? (uint16_t)(CHANGE_MARGIN_BEGAN | CHANGE_BACKUP_BEGAN) : (uint16_t)0;
    if (site.changes[day] != want) {
      printf("  the disconnect, end to end: day %u changed 0x%04x\n", day, (unsigned)site.changes[day]);
      ++changedOn;
    }
  }
  CHECK(changedOn == 0);
  CHECK(site.panel.verdicts == (VERDICT_MARGIN | VERDICT_BACKUP) && site.panel.owed == 0);
  CHECK(siteUse(site.panel) == 161 && marginOf(site.panel) == 19 && backupOf(site.panel) == 27);
}
