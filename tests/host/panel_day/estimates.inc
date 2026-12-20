// Host tests for the estimates of a panel's figures where none are entered, in
// TankAlarm_PanelDay.h: the kinds of day that a record counts (estimateKinds(), held to
// readDays()'s counts), the fold of a client's days into its record by half-years (foldPanel()),
// the settings read into it, what the site page is given (writeEstimateStatus()), the file's head
// and lines and their sizes, the merge of a record that a restore brings (mergeEstimate()), the
// timed save, and that nothing that is told of a panel changes with an estimate beside it
// (testEstimatesTellNothing()).
//
// Included by panel_day_test.cpp after verdict_days.inc. It uses the suite's own helpers: markOf(),
// markOfSimDay(), setProfile(), makeProfile(), dayEnd(), kDay0, kDaySec, kHourSec, labelOnly(),
// heapLeft(), gHeap, breakReads(), kLongestId, kFortnights and SimDay, the profiles kHillProfile,
// kTableProfile and kAfternoonFillProfile, and the walks' pseudo-random sequence
// (x = x * 1664525 + 1013904223).

// ---------------------------------------------------------------------------------------------
// Helpers
// ---------------------------------------------------------------------------------------------

// A record with the figures given: [0] and [1] of the best power, of the harvest days, of the fill
// days and of the Voc, then the settings as last read.
static Estimate estimateOf(uint32_t lastEnd, uint16_t pk0, uint16_t pk1, uint8_t harvest0, uint8_t harvest1,
                           uint8_t fill0, uint8_t fill1, uint16_t voc0, uint16_t voc1, uint8_t count = 0,
                           uint8_t entered = 0, uint8_t volts = 0, uint8_t known = 0) {
  Estimate est;
  memset(&est, 0, sizeof(est));
  est.lastEnd = lastEnd;
  est.pkTenths[0] = pk0;
  est.pkTenths[1] = pk1;
  est.harvestDays[0] = harvest0;
  est.harvestDays[1] = harvest1;
  est.fillDays[0] = fill0;
  est.fillDays[1] = fill1;
  est.vocTenths[0] = voc0;
  est.vocTenths[1] = voc1;
  est.count = count;
  est.entered = entered;
  est.volts = volts;
  est.known = known;
  return est;
}

// A record before its first day, as the server's table holds it once cleared.
static Estimate noEstimate() { return estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0); }

static bool sameEstimate(const Estimate &a, const Estimate &b) { return memcmp(&a, &b, sizeof(a)) == 0; }

// A day of `prof` that ended at `end`, its best half hour at `peakWTenths`, its highest panel
// voltage `maxVTenths`, covered for `seenMin` (judged from 1200 on).
static DayMark estimateDay(uint32_t end, const char *prof, uint16_t peakWTenths, uint16_t maxVTenths = 205,
                           uint16_t seenMin = 1440) {
  DayMark m = markOf(end, seenMin, 600, maxVTenths);
  CHECK(setProfile(&m, prof, peakWTenths, (uint16_t)(peakWTenths / 2U)));
  return m;
}

// The record as the site page is given it (writeEstimateStatus()), serialized into `out`.
static void peText(const Estimate &est, char *out, size_t size) {
  JsonDocument doc;
  writeEstimateStatus(est, doc.to<JsonObject>());
  serializeJson(doc, out, size);
}

// The record's line in the file of estimates for the client "dev:1" (writeEstimateLine()), in
// `out`: "" where it gives none.
static void lineText(const Estimate &est, char *out, size_t size) {
  if (writeEstimateLine("dev:1", est, out, size) == 0) {
    out[0] = '\0';
  }
}

// The line that the file holds of a record of "dev:1" with a panel and a battery of 12 V, no
// figure entered, and no figure yet, whose newest day ended at `lastEnd`.
static void noFiguresLine(uint32_t lastEnd, char *out, size_t size) {
  CHECK(snprintf(out, size, "{\"c\":\"dev:1\",\"e\":[%lu,1,0,12],\"p\":[0,0,0,0,0,0,0,0]}\n",
                 (unsigned long)lastEnd) > 0);
}

// A made-up client id of `length` characters: "dev:" and digits, the last of them those of `n`;
// digits alone where "dev:" and a digit do not fit.
static void clientIdOf(size_t length, unsigned n, char *out) {
  memset(out, '0', length);
  out[length] = '\0';
  const size_t first = length > 4 ? 4 : 0;
  if (first > 0) {
    memcpy(out, "dev:", 4);
  }
  for (size_t k = length; k > first && n > 0; --k) {
    out[k - 1] = (char)('0' + n % 10U);
    n /= 10U;
  }
}

// A size that the compiler cannot see, for a call that is meant not to fit: GCC warns of a
// truncation that it can foresee in snprintf() (-Wformat-truncation), which -Werror makes an error.
static size_t unseen(size_t size) {
  volatile size_t held = size;
  return held;
}

// The bytes that the test heap holds now: the blocks that JSON documents took and have not given
// back.
static size_t heapHeld() {
  size_t held = 0;
  for (std::map<uintptr_t, size_t>::const_iterator block = gHeap.sizes.begin(); block != gHeap.sizes.end(); ++block) {
    held += block->second;
  }
  return held;
}

// The days of a strip of each kind that a record counts (estimateKinds()).
struct KindCounts {
  unsigned harvest;
  unsigned full;
  unsigned filled;
};

static KindCounts kindCounts(const Strip &strip) {
  KindCounts n = {0, 0, 0};
  for (uint8_t i = 0; i < strip.size(); ++i) {
    const uint8_t kinds = estimateKinds(strip, i);
    n.harvest += (kinds & ESTIMATE_HARVEST) != 0 ? 1U : 0U;
    n.full += (kinds & ESTIMATE_FULL) != 0 ? 1U : 0U;
    n.filled += (kinds & ESTIMATE_FILLED) != 0 ? 1U : 0U;
  }
  return n;
}

static bool countsAre(const KindCounts &n, const Reading &r) {
  return n.harvest == r.harvestDays && n.full == r.fullDays && n.filled == r.filledDays;
}

// A day for the walks, at `end`: one of the simulated fortnights' days at another power, or a day
// without a profile, covered for a day or for less, with minutes of sun, a highest panel voltage,
// a best poll and a use of the site's of its own.
template <typename Pick>
static DayMark walkDay(uint32_t end, Pick &pick) {
  static const uint16_t kSeen[] = {1440, 1440, 1440, 1440, 1320, 1200, 1199, 960};
  const uint16_t seen = kSeen[pick(8)];
  const uint16_t sun = (uint16_t)pick((uint32_t)seen + 1U);
  const uint16_t maxV = (uint16_t)(150U + pick(80));
  const uint16_t bestW = (uint16_t)(50U + pick(900));
  DayMark m = markOf(end, seen, sun, maxV, bestW);
  if (pick(10) != 0) {
    const uint32_t fortnights = (uint32_t)(sizeof(kFortnights) / sizeof(kFortnights[0]));
    const uint32_t f = pick(fortnights);
    const SimDay &d = kFortnights[f].days[pick(14)];
    const uint16_t peak = (uint16_t)((uint32_t)d.peakWTenths * (40U + pick(121)) / 100U);
    const uint16_t wattHours = (uint16_t)((uint32_t)d.wattHours * (40U + pick(121)) / 100U);
    setProfile(&m, d.prof, peak, wattHours);
  }
  m.useWh = pick(3) == 0 ? (uint16_t)0 : (uint16_t)(20U + pick(600));
  return m;
}

// ---------------------------------------------------------------------------------------------
// The record, the head and the lines: sizes
// ---------------------------------------------------------------------------------------------

static void testEstimateSizes() {
  CHECK(sizeof(Estimate) == 20);
  CHECK(alignof(Estimate) == 4);
  CHECK(offsetof(Estimate, lastEnd) == 0 && offsetof(Estimate, pkTenths) == 4 && offsetof(Estimate, vocTenths) == 8);
  CHECK(offsetof(Estimate, harvestDays) == 12 && offsetof(Estimate, fillDays) == 14 && offsetof(Estimate, count) == 16);
  CHECK(offsetof(Estimate, entered) == 17 && offsetof(Estimate, volts) == 18 && offsetof(Estimate, known) == 19);
  CHECK(sizeof(EstimateInputs) == 3);
  CHECK(ESTIMATE_HARVEST == 1 && ESTIMATE_FULL == 2 && ESTIMATE_FILLED == 4);
  CHECK(ENTERED_WATTS == 1 && ENTERED_VOC == 2);
  CHECK(ESTIMATE_PANEL_DAYS == 3 && ESTIMATE_FILLS_PER_HARVEST == 2);
  CHECK(ESTIMATE_VERSION == 1 && ESTIMATE_SAVE_SEC == 86400UL);
  CHECK(ESTIMATE_HEAD_MAX == 23 && ESTIMATE_LINE_FIXED == 81 && ESTIMATE_LINE_MAX == 320);

  // The widest head: its time at the last that is one, with its newline. It needs a byte more for
  // the terminating zero.
  char head[ESTIMATE_HEAD_MAX + 8] = "";
  CHECK(writeEstimateHead(3999999999UL, head, sizeof(head)) == ESTIMATE_HEAD_MAX);
  CHECK(strlen(head) == ESTIMATE_HEAD_MAX);
  CHECK(writeEstimateHead(3999999999UL, head, ESTIMATE_HEAD_MAX + 1) == ESTIMATE_HEAD_MAX);
  CHECK(writeEstimateHead(3999999999UL, head, unseen(ESTIMATE_HEAD_MAX)) == 0);
  CHECK(writeEstimateHead(0, head, sizeof(head)) == 14);  // {"v":1,"t":0} and the newline
  CHECK(writeEstimateHead(1796792700UL, nullptr, 0) == 0);

  // The widest line: every figure at the most its field holds, the count at PANELS_MAX, the volts
  // at 24 and both figures entered. ESTIMATE_LINE_FIXED and the id, with the newline.
  const Estimate widest = estimateOf(3999999999UL, 65535, 65535, 255, 255, 255, 255, 65535, 65535, PANELS_MAX,
                                     ENTERED_WATTS | ENTERED_VOC, 24, 1);
  const size_t kLengths[] = {1, 19, 20, CLIENT_ID_MAX};
  for (size_t length : kLengths) {
    char uid[CLIENT_ID_MAX + 1];
    clientIdOf(length, 7, uid);
    CHECK(strlen(uid) == length && plainClientId(uid));
    char line[ESTIMATE_LINE_MAX + 1] = "";
    CHECK(writeEstimateLine(uid, widest, line, sizeof(line)) == ESTIMATE_LINE_FIXED + length);
    CHECK(strlen(line) == ESTIMATE_LINE_FIXED + length);
    // The terminating zero needs room too.
    CHECK(writeEstimateLine(uid, widest, line, ESTIMATE_LINE_FIXED + length + 1) == ESTIMATE_LINE_FIXED + length);
    CHECK(writeEstimateLine(uid, widest, line, unseen(ESTIMATE_LINE_FIXED + length)) == 0);
  }
  CHECK(ESTIMATE_LINE_FIXED + CLIENT_ID_MAX + 1 <= ESTIMATE_LINE_MAX);

  // What "pe" takes of the server's JSON document of the client list as it is built, at its
  // widest: 11 slots for each client (keys, values and elements), measured on 20 clients beside
  // what they take without it.
  const Estimate shown = estimateOf(3999999999UL, 65535, 65535, 255, 255, 255, 255, 65535, 65535, 1, 0, 12, 1);
  size_t bytes[2] = {0, 0};
  for (int with = 0; with < 2; ++with) {
    const size_t before = heapHeld();
    JsonDocument doc;
    JsonArray clients = doc["clients"].to<JsonArray>();
    for (unsigned c = 0; c < 20; ++c) {
      JsonObject client = clients.add<JsonObject>();
      client["n"] = c;
      if (with != 0) {
        writeEstimateStatus(shown, client["pe"].to<JsonObject>());
      }
    }
    CHECK(!doc.overflowed());
    doc.shrinkToFit();
    bytes[with] = heapHeld() - before;
  }
  const size_t slot = ArduinoJson::detail::ResourceManager::slotSize;
  CHECK(bytes[1] > bytes[0] && (bytes[1] - bytes[0]) % slot == 0);
  const size_t slots = (bytes[1] - bytes[0]) / slot;
  CHECK(slots == 20U * 11U);
  printf("  (\"pe\" at its widest: %u slots of the client list's JSON document for each client, %u bytes on this "
         "host)\n",
         (unsigned)(slots / 20U), (unsigned)((bytes[1] - bytes[0]) / 20U));
}

// ---------------------------------------------------------------------------------------------
// Half-years
// ---------------------------------------------------------------------------------------------

static void testHalfOf() {
  CHECK(halfOf(1609459199UL) == 1);  // 2020-12-31 23:59:59
  CHECK(halfOf(1609459200UL) == 2);  // 2021-01-01 00:00:00
  CHECK(halfOf(1625097599UL) == 2);  // 2021-06-30 23:59:59
  CHECK(halfOf(1625097600UL) == 3);  // 2021-07-01 00:00:00
  CHECK(halfOf(1709208000UL) == 8);  // 2024-02-29 12:00:00
  CHECK(halfOf(1796792400UL) == 13);  // 2026-12-09 05:00:00
  CHECK(halfOf(3999999999UL) == 153);  // 2096-10-02 07:06:39
  CHECK(halfOf(1600000001UL) == 1);   // 2020-09-13, the first time that is one
  // Not a time (isTime()).
  CHECK(halfOf(0) == 0);
  CHECK(halfOf(1600000000UL) == 0);
  CHECK(halfOf(4000000000UL) == 0);
  CHECK(halfOf(0xFFFFFFFFUL) == 0);
  // Every 1 January and 1 July that is a time, to the second, and every day between at noon, by
  // a calendar walked a day at a time.
  uint32_t january = 1609459200UL;  // 2021-01-01 00:00:00
  unsigned wrong = 0;
  for (int year = 2021; year <= 2096; ++year) {
    const bool leap = (year % 4 == 0 && year % 100 != 0) || year % 400 == 0;
    const uint32_t firstHalfDays = leap ? 182U : 181U;  // 1 January to 1 July
    const uint32_t yearDays = leap ? 366U : 365U;
    const uint8_t first = (uint8_t)((year - 2020) * 2);
    if (halfOf(january) != first || halfOf(january - 1U) != first - 1) ++wrong;
    const uint32_t july = january + firstHalfDays * kDaySec;
    if (halfOf(july) != first + 1 || halfOf(july - 1U) != first) ++wrong;
    for (uint32_t day = 0; day < yearDays; ++day) {
      const uint32_t noon = january + day * kDaySec + 12U * kHourSec;
      if (isTime((double)noon) && halfOf(noon) != (day < firstHalfDays ? first : first + 1)) ++wrong;
    }
    january += yearDays * kDaySec;
  }
  CHECK(wrong == 0);
}

// ---------------------------------------------------------------------------------------------
// The kinds of day: readDays()'s classes without the rated power
// ---------------------------------------------------------------------------------------------

// Over the simulated fortnights after each of their days, over random strips and over strips at
// the edges of each test, the days of each kind are readDays()'s counts with no rated power
// (Reading::harvestDays, fullDays and filledDays). So they are on the strips whose counts a rated
// power of 70 W changes as well: an estimate does not rest on the figure that it may stand in for.
static void testEstimateKindsMatchReadDays() {
  unsigned strips = 0;
  unsigned rated = 0;  // strips that readDays() counts otherwise with a rated power of 70 W
  unsigned long harvest = 0;
  unsigned long full = 0;
  unsigned long filled = 0;
  const auto compare = [&](const Strip &strip, const char *what, unsigned index) {
    ++strips;
    const KindCounts n = kindCounts(strip);
    const Reading r = readDays(strip, 0);
    const bool same = countsAre(n, r);
    CHECK(same);
    if (!same) {
      printf("  (%s %u: %u, %u and %u days of each kind; readDays() %u, %u and %u)\n", what, index, n.harvest, n.full,
             n.filled, (unsigned)r.harvestDays, (unsigned)r.fullDays, (unsigned)r.filledDays);
    }
    rated += countsAre(n, readDays(strip, 70)) ? 0U : 1U;
    harvest += n.harvest;
    full += n.full;
    filled += n.filled;
    // What estimateKinds() reads of the strip for itself, given; no day both a harvest day and a
    // fill day; nothing past the strip's end.
    const uint16_t read = daysRead(strip);
    uint32_t envelope[SLOTS];
    powerEnvelope(strip, read, envelope);
    const uint16_t best = bestReadTenths(strip, read);
    CHECK(best == r.bestWTenths);
    unsigned odd = 0;
    for (uint8_t i = 0; i <= strip.size(); ++i) {
      const uint8_t kinds = estimateKinds(strip, i);
      if (kinds != estimateKindsOf(strip, i, read, best, envelope)) ++odd;
      if ((kinds & ESTIMATE_HARVEST) != 0 && (kinds & (ESTIMATE_FULL | ESTIMATE_FILLED)) != 0) ++odd;
      if (i == strip.size() && kinds != 0) ++odd;
    }
    CHECK(odd == 0);
  };

  // The fortnights, after each day.
  const size_t fortnights = sizeof(kFortnights) / sizeof(kFortnights[0]);
  for (size_t f = 0; f < fortnights; ++f) {
    Strip strip{};
    for (int i = 0; i < 14; ++i) {
      CHECK(strip.add(markOfSimDay(kFortnights[f].days[i])));
      compare(strip, "fortnight day", (unsigned)(f * 14 + (size_t)i));
    }
  }

  // Random strips: days of the fortnights at other powers and days without a profile, 16 to 30
  // hours apart (under 20 hours, only the newer of two is read), covered for a day or less.
  uint32_t x = 2026120901UL;
  const auto pick = [&x](uint32_t n) -> uint32_t {
    x = x * 1664525UL + 1013904223UL;
    return (x >> 10) % n;
  };
  for (unsigned s = 0; s < 2000; ++s) {
    Strip strip{};
    const unsigned days = 1U + pick(20);
    uint32_t end = kDay0 + pick(86400);
    for (unsigned d = 0; d < days; ++d) {
      strip.add(walkDay(end, pick));
      end += (16U + pick(15)) * kHourSec;
      end += pick(3600);
    }
    compare(strip, "random strip", s);
  }

  // The edges.
  unsigned edge = 0;
  {
    // No day, and one.
    Strip strip{};
    compare(strip, "edge", edge++);
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 600)));
    compare(strip, "edge", edge++);
    CHECK(estimateKinds(strip, 0) == ESTIMATE_HARVEST);
  }
  {
    // A day at SUNNY_PERCENT of the best is sunny, and one a tenth of a watt under it is not.
    Strip strip{};
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 1000)));
    CHECK(strip.add(estimateDay(dayEnd(1), kHillProfile, 900)));
    CHECK(strip.add(estimateDay(dayEnd(2), kHillProfile, 899)));
    compare(strip, "edge", edge++);
    CHECK(estimateKinds(strip, 1) == ESTIMATE_HARVEST && estimateKinds(strip, 2) == 0);
    CHECK(kindCounts(strip).harvest == 2);
  }
  for (uint32_t more = 0; more < 2; ++more) {
    // A day of a battery full by mid-morning, SMALL_WINDOW_SEC before the newest and a second
    // more, among harvest days of the same power: it shows the battery filling only up to that
    // far back, and is a sunny day on which the battery filled all the same.
    Strip strip{};
    const uint32_t first = dayEnd(0);
    CHECK(strip.add(estimateDay(first, kTableProfile, 600)));
    for (uint32_t k = 1; k <= 6; ++k) {
      CHECK(strip.add(estimateDay(first + k * 26U * kHourSec + (k == 6 ? more : 0U), kHillProfile, 600)));
    }
    CHECK(strip.newest()->end - first == SMALL_WINDOW_SEC + more);
    compare(strip, "edge", edge++);
    CHECK(estimateKinds(strip, 0) == (more == 0 ? (ESTIMATE_FULL | ESTIMATE_FILLED) : ESTIMATE_FILLED));
  }
  for (uint32_t more = 0; more < 2; ++more) {
    // A harvest day, or a sunny day on which the battery filled, USUAL_WINDOW_SEC before the
    // newest and a second more.
    for (int table = 0; table < 2; ++table) {
      Strip strip{};
      const uint32_t first = dayEnd(0);
      CHECK(strip.add(estimateDay(first, table != 0 ? kTableProfile : kHillProfile, 600)));
      for (uint32_t k = 1; k <= 12; ++k) {
        CHECK(strip.add(estimateDay(first + k * 28U * kHourSec + (k == 12 ? more : 0U), kHillProfile, 600)));
      }
      CHECK(strip.newest()->end - first == USUAL_WINDOW_SEC + more);
      compare(strip, "edge", edge++);
      const uint8_t kind = table != 0 ? ESTIMATE_FILLED : ESTIMATE_HARVEST;
      CHECK(estimateKinds(strip, 0) == (more == 0 ? kind : 0));
    }
  }
  {
    // Days not judged: no harvest day and no sunny day, but one can show the battery filling.
    Strip strip{};
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 600)));
    CHECK(strip.add(estimateDay(dayEnd(1), kHillProfile, 600, 205, 1199)));
    CHECK(strip.add(estimateDay(dayEnd(2), kTableProfile, 600, 205, 1199)));
    CHECK(strip.add(estimateDay(dayEnd(3), kHillProfile, 600)));
    compare(strip, "edge", edge++);
    CHECK(estimateKinds(strip, 1) == 0 && estimateKinds(strip, 2) == ESTIMATE_FULL);
    CHECK(estimateKinds(strip, 0) == ESTIMATE_HARVEST && estimateKinds(strip, 3) == ESTIMATE_HARVEST);
  }
  {
    // A day without its start: of no kind.
    char cut[SLOTS + 1];
    makeProfile(cut, '-', 18, "56789876543210");
    Strip strip{};
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 600)));
    CHECK(strip.add(estimateDay(dayEnd(1), cut, 600)));
    compare(strip, "edge", edge++);
    CHECK(shapeOf(strip.at(1)).kind == SHAPE_CUT && estimateKinds(strip, 1) == 0);
  }
  {
    // Harvest days at under half of a rated power of 70 W: readDays() with that power counts none,
    // and the record counts each.
    Strip strip{};
    for (int day = 0; day < 4; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kHillProfile, 300)));
    }
    compare(strip, "edge", edge++);
    CHECK(kindCounts(strip).harvest == 4 && readDays(strip, 70).harvestDays == 0);
  }
  CHECK(strips == fortnights * 14 + 2000 + edge);
  CHECK(harvest >= 1000 && full >= 500 && filled >= 100 && rated >= 100);
  printf("  (the kinds of day over %u strips: %lu harvest days, %lu that show the battery filling, %lu sunny days on "
         "which it filled; %u strips counted otherwise by readDays() with a rated power)\n",
         strips, harvest, full, filled, rated);
}

// ---------------------------------------------------------------------------------------------
// The fold
// ---------------------------------------------------------------------------------------------

// A harvest day gives the power and is counted, a fill day whose polls read the panel's voltage
// (testFillDaysNeedAVoltage()) gives the Voc and is counted, and each only that, in the half-year
// of its end.
static void testHarvestDaysSetPower() {
  Strip strip{};
  Estimate est = noEstimate();
  CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 600, 205)));
  CHECK(estimateKinds(strip, 0) == ESTIMATE_HARVEST);
  CHECK(foldPanel(strip, &est));
  CHECK(sameEstimate(est, estimateOf(dayEnd(0), 600, 0, 1, 0, 0, 0, 0, 0)));
  // A battery full by mid-morning, on a day under 90% of the best: it shows the battery filling
  // (Reading::fullDays) and is no sunny day.
  CHECK(strip.add(estimateDay(dayEnd(1), kTableProfile, 500, 212)));
  CHECK(estimateKinds(strip, 1) == ESTIMATE_FULL);
  CHECK(foldPanel(strip, &est));
  CHECK(sameEstimate(est, estimateOf(dayEnd(1), 600, 0, 1, 0, 1, 0, 212, 0)));
  // A brighter harvest day raises the power.
  CHECK(strip.add(estimateDay(dayEnd(2), kHillProfile, 640, 199)));
  CHECK(foldPanel(strip, &est));
  CHECK(sameEstimate(est, estimateOf(dayEnd(2), 640, 0, 2, 0, 1, 0, 212, 0)));
  // An overcast day, with a higher voltage: it moves lastEnd and nothing else.
  CHECK(strip.add(estimateDay(dayEnd(3), kHillProfile, 200, 230)));
  CHECK(estimateKinds(strip, 3) == 0);
  CHECK(foldPanel(strip, &est));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 640, 0, 2, 0, 1, 0, 212, 0)));
  // A day without a profile, the same.
  CHECK(strip.add(markOf(dayEnd(4), 1440, 600, 240, 700)));
  CHECK(foldPanel(strip, &est));
  CHECK(sameEstimate(est, estimateOf(dayEnd(4), 640, 0, 2, 0, 1, 0, 212, 0)));
  // A sunny day on which the battery filled (fellFromBest()), alone, so that it shows nothing
  // against other days: the Voc and its count, and no power, at the best power of all.
  Strip alone{};
  Estimate filled = noEstimate();
  CHECK(alone.add(estimateDay(dayEnd(0), kTableProfile, 700, 214)));
  CHECK(estimateKinds(alone, 0) == ESTIMATE_FILLED);
  CHECK(foldPanel(alone, &filled));
  CHECK(sameEstimate(filled, estimateOf(dayEnd(0), 0, 0, 0, 0, 1, 0, 214, 0)));
  // The settings as last read are the record's own: the fold keeps them. (Its first day: with a
  // lastEnd and no day before it in the strip, the day would give no Voc, as foldPanel() cannot
  // tell when it began: testVocOfADayLongerThanItsProfile().)
  Estimate kept = estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 2, ENTERED_VOC, 24, 1);
  CHECK(foldPanel(alone, &kept));
  CHECK(sameEstimate(kept, estimateOf(dayEnd(0), 0, 0, 0, 0, 1, 0, 214, 0, 2, ENTERED_VOC, 24, 1)));
}

// What keeps a day from being a harvest day, beside a harvest day at 100.0 W: the charger held
// its power after its best, it has no start, it was overcast, it gave under 90% of the best, or
// polls covered under 20 hours of it. At 90% and at 20 hours it is one.
static void testEstimateDisqualifiers() {
  char held[SLOTS + 1];
  makeProfile(held, '.', 14, "012346789999864444410");
  char cut[SLOTS + 1];
  makeProfile(cut, '-', 18, "56789876543210");
  struct Case {
    const char *what;
    DayMark day;
    bool harvest;
  };
  const Case kCases[] = {
      {"a day the charger held", estimateDay(dayEnd(1), held, 1000), false},
      {"a day without its start", estimateDay(dayEnd(1), cut, 1000), false},
      {"an overcast day", estimateDay(dayEnd(1), kHillProfile, 300), false},
      {"a day at 89.9% of the best", estimateDay(dayEnd(1), kHillProfile, 899), false},
      {"a day at 90% of the best", estimateDay(dayEnd(1), kHillProfile, 900), true},
      {"a day of 1199 minutes", estimateDay(dayEnd(1), kHillProfile, 1000, 205, 1199), false},
      {"a day of 1200 minutes", estimateDay(dayEnd(1), kHillProfile, 1000, 205, 1200), true},
  };
  CHECK(!shapeOf(kCases[0].day).allDay && shapeOf(kCases[0].day).kind == SHAPE_WHOLE);
  for (const Case &c : kCases) {
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 1000)));
    CHECK(foldPanel(strip, &est) && est.harvestDays[0] == 1);
    CHECK(strip.add(c.day));
    const bool kind = (estimateKinds(strip, 1) & ESTIMATE_HARVEST) != 0;
    CHECK(foldPanel(strip, &est));
    const bool counted = est.harvestDays[0] == 2;
    CHECK(kind == c.harvest && counted == c.harvest && est.pkTenths[0] == 1000);
    if (kind != c.harvest || counted != c.harvest) {
      printf("  (%s)\n", c.what);
    }
  }
}

// Each day is folded once: lastEnd is a watermark.
static void testFoldOncePerDay() {
  Strip strip{};
  for (int day = 0; day < 5; ++day) {
    CHECK(strip.add(estimateDay(dayEnd(day), kHillProfile, (uint16_t)(500 + 10 * day), 205)));
  }
  CHECK(strip.add(estimateDay(dayEnd(5), kTableProfile, 520, 210)));
  Estimate est = noEstimate();
  CHECK(foldPanel(strip, &est));
  const Estimate once = est;
  CHECK(sameEstimate(once, estimateOf(dayEnd(5), 540, 0, 5, 0, 1, 0, 210, 0)));
  // The same strip again: nothing changes, and nothing moved.
  CHECK(!foldPanel(strip, &est));
  CHECK(sameEstimate(est, once));
  // The newest day again, brighter and with a higher voltage (its report handled twice, or one
  // corrected): it takes the place of the day of its end, and is not folded again.
  CHECK(strip.add(estimateDay(dayEnd(5), kTableProfile, 900, 230)));
  CHECK(strip.size() == 6 && (estimateKinds(strip, 5) & ESTIMATE_FILLED) != 0);
  CHECK(!foldPanel(strip, &est));
  CHECK(sameEstimate(est, once));
  // So for an older day taken again.
  CHECK(strip.add(estimateDay(dayEnd(4), kHillProfile, 950, 230)));
  CHECK(!foldPanel(strip, &est));
  CHECK(sameEstimate(est, once));
  // A day that arrives late, older than lastEnd: not folded.
  CHECK(strip.add(estimateDay(dayEnd(3) - 2 * kHourSec, kHillProfile, 990, 240)));
  CHECK(strip.size() == 7);
  CHECK(!foldPanel(strip, &est));
  CHECK(sameEstimate(est, once));
  // A copy of the first strip with the record set back two days: those two days are folded once
  // more, and only they.
  Strip copy{};
  for (int day = 0; day < 5; ++day) {
    CHECK(copy.add(estimateDay(dayEnd(day), kHillProfile, (uint16_t)(500 + 10 * day), 205)));
  }
  CHECK(copy.add(estimateDay(dayEnd(5), kTableProfile, 520, 210)));
  Estimate back = once;
  back.lastEnd = dayEnd(3);
  CHECK(foldPanel(copy, &back));
  CHECK(sameEstimate(back, estimateOf(dayEnd(5), 540, 0, 6, 0, 2, 0, 210, 0)));
  // A record ahead of the strip (a clock set back since): nothing is folded.
  Estimate ahead = once;
  ahead.lastEnd = dayEnd(9);
  CHECK(!foldPanel(copy, &ahead));
  CHECK(ahead.lastEnd == dayEnd(9) && ahead.harvestDays[0] == 5);
  // A strip without a day, and a day whose end is not a time: nothing.
  Strip none{};
  Estimate empty = noEstimate();
  CHECK(!foldPanel(none, &empty) && sameEstimate(empty, noEstimate()));
  Strip untimed{};
  CHECK(untimed.add(estimateDay(1000, kHillProfile, 600)));
  CHECK(!foldPanel(untimed, &empty) && sameEstimate(empty, noEstimate()));
}

// Two days less than PROFILE_APART_SEC apart are counted once: readDays() reads only the newer of
// the two. The newer still raises the figures. A close day is measured from lastEnd whatever that
// day is now: after a day without a profile the record has a day less than readDays(), and never
// one more.
static void testUncountedCloseDay() {
  CHECK(PROFILE_APART_SEC == 20 * kHourSec);
  for (uint32_t apart = PROFILE_APART_SEC - 1U; apart <= PROFILE_APART_SEC; ++apart) {
    const unsigned both = apart == PROFILE_APART_SEC ? 2U : 1U;
    // Harvest days.
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 580, 205)));
    CHECK(foldPanel(strip, &est));
    CHECK(strip.add(estimateDay(dayEnd(0) + apart, kHillProfile, 600, 211)));
    CHECK(estimateKinds(strip, 1) == ESTIMATE_HARVEST);
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(0) + apart, 600, 0, (uint8_t)both, 0, 0, 0, 0, 0)));
    CHECK(readDays(strip, 0).harvestDays == both);
    // Fill days.
    Strip fills{};
    Estimate voc = noEstimate();
    CHECK(fills.add(estimateDay(dayEnd(0), kTableProfile, 600, 205)));
    CHECK(foldPanel(fills, &voc));
    CHECK(fills.add(estimateDay(dayEnd(0) + apart, kTableProfile, 600, 214)));
    CHECK((estimateKinds(fills, 1) & ESTIMATE_FILLED) != 0);
    CHECK(foldPanel(fills, &voc));
    CHECK(sameEstimate(voc, estimateOf(dayEnd(0) + apart, 0, 0, 0, 0, (uint8_t)both, 0, 214, 0)));
  }
  const uint32_t close = PROFILE_APART_SEC - kHourSec;
  // A harvest day 19 hours after a day without a profile: readDays() reads it and counts it, as
  // the day before it is not read, and the record does not count it. A day less.
  {
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 600)));
    CHECK(foldPanel(strip, &est));
    CHECK(strip.add(markOf(dayEnd(1), 1440, 600, 240, 700)));  // no profile
    CHECK(estimateKinds(strip, 1) == 0);
    CHECK(foldPanel(strip, &est));
    CHECK(strip.add(estimateDay(dayEnd(1) + close, kHillProfile, 610)));
    CHECK(estimateKinds(strip, 2) == ESTIMATE_HARVEST);
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(1) + close, 610, 0, 1, 0, 0, 0, 0, 0)));
    CHECK(readDays(strip, 0).harvestDays == 2);
  }
  // Two harvest days 19 hours apart with a day without a profile between them: readDays() reads
  // only the newer, and the record counts the older. Counted whenever the day at lastEnd has no
  // profile, the newer would make it two.
  {
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 600)));
    CHECK(foldPanel(strip, &est));
    CHECK(strip.add(markOf(dayEnd(0) + 10U * kHourSec, 600, 300, 240, 700)));  // no profile
    CHECK(foldPanel(strip, &est));
    CHECK(strip.add(estimateDay(dayEnd(0) + close, kHillProfile, 610)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(0) + close, 610, 0, 1, 0, 0, 0, 0, 0)));
    CHECK(readDays(strip, 0).harvestDays == 1);
  }
  // A harvest day counted, then handled again without its profile, and a harvest day 19 hours
  // after it: readDays() now reads the first day and the last, and the record holds the same two.
  // Measured from the newest day with a profile that the strip holds now, the first, the last day
  // would be counted as well: three, of which readDays() never read more than two.
  {
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 600)));
    CHECK(strip.add(estimateDay(dayEnd(1), kHillProfile, 600)));
    CHECK(foldPanel(strip, &est));
    CHECK(est.harvestDays[0] == 2 && readDays(strip, 0).harvestDays == 2);
    CHECK(strip.add(markOf(dayEnd(1), 1440, 600, 240, 700)));  // the same day again, without its profile
    CHECK(strip.size() == 2 && !foldPanel(strip, &est));
    CHECK(strip.add(estimateDay(dayEnd(1) + close, kHillProfile, 610)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(1) + close, 610, 0, 2, 0, 0, 0, 0, 0)));
    CHECK(readDays(strip, 0).harvestDays == 2);
  }
}

// A fill day gives the Voc and is counted only where its polls read the panel's voltage: 3.0 V or
// more (OPEN_INPUT_V), as under that the panel's input has nothing behind it. A day of either kind
// without one still shows the battery filling, as readDays() counts it, but it has no voltage to
// give, and the Voc's words say how many days it rests on. So the battery is said to fill before
// the panel's best hours only by fill days with a voltage. A harvest day needs none: its power is
// its best half hour, above 0 on each day read. Each day goes by its own voltage, also where one
// fold takes several days, and the fold leaves the strip as it was. A fill day under the edge
// leaves the Voc as it was, in the record and in its line of the file, also where it is not
// counted for another reason (a day close after the one before it).
static void testFillDaysNeedAVoltage() {
  char text[128];
  char want[128];
  // The settings as read: a panel and a battery of 12 V, and no figure entered.
  const Estimate fresh = estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1);
  {
    // Three days that show the battery filling and are no sunny days, without a panel voltage,
    // after a brighter day that polls covered for less than 20 hours: no harvest day and no fill
    // day, so neither figure, and no reason to say that the battery fills first. Then one with a
    // voltage.
    Strip strip{};
    Estimate est = fresh;
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 1000, 205, 1199)));
    CHECK(estimateKinds(strip, 0) == 0);
    CHECK(foldPanel(strip, &est));
    for (int day = 1; day <= 3; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kTableProfile, 600, 0)));
      CHECK(estimateKinds(strip, (uint8_t)day) == ESTIMATE_FULL);
      CHECK(foldPanel(strip, &est));
    }
    CHECK(readDays(strip, 0).fullDays == 3);
    CHECK(sameEstimate(est, estimateOf(dayEnd(3), 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    peText(est, text, sizeof(text));
    CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
    CHECK(strip.add(estimateDay(dayEnd(4), kTableProfile, 600, 212)));
    CHECK(estimateKinds(strip, 4) == ESTIMATE_FULL);
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(4), 0, 0, 0, 0, 1, 0, 212, 0, 1, 0, 12, 1)));
  }
  {
    // The same three days with their panel at 2.9 V, under the edge: no Voc, and the record and
    // its line keep the Voc as it was.
    Strip strip{};
    Estimate est = fresh;
    CHECK(strip.add(estimateDay(dayEnd(0), kHillProfile, 1000, 205, 1199)));
    CHECK(foldPanel(strip, &est));
    for (int day = 1; day <= 3; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kTableProfile, 600, 29)));
      CHECK(estimateKinds(strip, (uint8_t)day) == ESTIMATE_FULL);
      CHECK(foldPanel(strip, &est));
    }
    CHECK(sameEstimate(est, estimateOf(dayEnd(3), 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    lineText(est, text, sizeof(text));
    noFiguresLine(dayEnd(3), want, sizeof(want));
    CHECK_TEXT(text, want);
  }
  {
    // Three sunny days on which the battery filled, alike, so that none shows it against the
    // others, without a panel voltage. Then one with a voltage.
    Strip strip{};
    Estimate est = fresh;
    for (int day = 0; day < 3; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kTableProfile, 700, 0)));
      CHECK(estimateKinds(strip, (uint8_t)day) == ESTIMATE_FILLED);
      CHECK(foldPanel(strip, &est));
    }
    CHECK(readDays(strip, 0).filledDays == 3);
    CHECK(sameEstimate(est, estimateOf(dayEnd(2), 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    peText(est, text, sizeof(text));
    CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
    CHECK(strip.add(estimateDay(dayEnd(3), kTableProfile, 700, 211)));
    CHECK(estimateKinds(strip, 3) == ESTIMATE_FILLED);
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(3), 0, 0, 0, 0, 1, 0, 211, 0, 1, 0, 12, 1)));
  }
  {
    // Harvest days without a panel voltage give the power and are counted. A day of both kinds of
    // fill day without one is not counted, and one with a voltage is.
    Strip strip{};
    Estimate est = fresh;
    for (int day = 0; day < 3; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kHillProfile, (uint16_t)(580 + 10 * day), 0)));
      CHECK(estimateKinds(strip, (uint8_t)day) == ESTIMATE_HARVEST);
      CHECK(foldPanel(strip, &est));
    }
    CHECK(strip.add(estimateDay(dayEnd(3), kTableProfile, 600, 0)));
    CHECK(estimateKinds(strip, 3) == (ESTIMATE_FULL | ESTIMATE_FILLED));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(3), 600, 0, 3, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    peText(est, text, sizeof(text));
    CHECK_TEXT(text, "{\"p\":[600,45,3],\"wo\":\"n\"}");
    CHECK(strip.add(estimateDay(dayEnd(4), kTableProfile, 600, 212)));
    CHECK(estimateKinds(strip, 4) == (ESTIMATE_FULL | ESTIMATE_FILLED));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(4), 600, 0, 3, 0, 1, 0, 212, 0, 1, 0, 12, 1)));
  }
  {
    // Two fill days with a voltage and one without, between them: two days, and the higher Voc of
    // the two, which is not yet shown. A third with a voltage, lower than the first, shows it.
    Strip strip{};
    Estimate est = fresh;
    const uint16_t kVolts[] = {214, 0, 209, 212};
    for (int day = 0; day < 4; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kTableProfile, 700, kVolts[day])));
      CHECK(estimateKinds(strip, (uint8_t)day) == ESTIMATE_FILLED);
      CHECK(foldPanel(strip, &est));
      if (day == 2) {
        CHECK(sameEstimate(est, estimateOf(dayEnd(2), 0, 0, 0, 0, 2, 0, 214, 0, 1, 0, 12, 1)));
        peText(est, text, sizeof(text));
        CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
      }
    }
    CHECK(sameEstimate(est, estimateOf(dayEnd(3), 0, 0, 0, 0, 3, 0, 214, 0, 1, 0, 12, 1)));
    peText(est, text, sizeof(text));
    CHECK_TEXT(text, "{\"wp\":\"f\",\"o\":[214,3]}");
  }
  {
    // A fill day 19 hours after one without a voltage: it raises the Voc, and is not counted, as
    // the newer of two close days (testUncountedCloseDay()). readDays() reads the newer alone and
    // counts it: the record has a day less, and never one more.
    Strip strip{};
    Estimate est = fresh;
    CHECK(strip.add(estimateDay(dayEnd(0), kTableProfile, 700, 0)));
    CHECK(foldPanel(strip, &est));
    const uint32_t close = dayEnd(0) + PROFILE_APART_SEC - kHourSec;
    CHECK(strip.add(estimateDay(close, kTableProfile, 700, 214)));
    CHECK(estimateKinds(strip, 1) == ESTIMATE_FILLED);
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(close, 0, 0, 0, 0, 0, 0, 214, 0, 1, 0, 12, 1)));
    CHECK(readDays(strip, 0).filledDays == 1);
  }
  {
    // The same close day with its panel at 2.9 V, under the edge: not counted, as the newer of two
    // close days, and no Voc either. The record keeps the Voc as it was, and so does its line.
    Strip strip{};
    Estimate est = fresh;
    CHECK(strip.add(estimateDay(dayEnd(0), kTableProfile, 700, 0)));
    CHECK(foldPanel(strip, &est));
    const uint32_t close = dayEnd(0) + PROFILE_APART_SEC - kHourSec;
    CHECK(strip.add(estimateDay(close, kTableProfile, 700, 29)));
    CHECK(estimateKinds(strip, 1) == ESTIMATE_FILLED);
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(close, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    lineText(est, text, sizeof(text));
    noFiguresLine(close, want, sizeof(want));
    CHECK_TEXT(text, want);
  }
  {
    // The edge is OPEN_INPUT_V in tenths: a day whose panel read a tenth of a volt at most is not
    // counted, nor one that read 2.9 V, and one that read 3.0 V is. The two days under the edge
    // leave the Voc as it was (none yet), in the record and in its line of the file.
    CHECK(ESTIMATE_LEAST_VOC_TENTHS == 30 && (float)ESTIMATE_LEAST_VOC_TENTHS == OPEN_INPUT_V * 10.0f);
    Strip strip{};
    Estimate est = fresh;
    const uint16_t kVolts[] = {1, 29, 30};
    for (int day = 0; day < 3; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kTableProfile, 700, kVolts[day])));
      CHECK(estimateKinds(strip, (uint8_t)day) == ESTIMATE_FILLED);
      CHECK(foldPanel(strip, &est));
      if (day < 2) {
        CHECK(sameEstimate(est, estimateOf(dayEnd(day), 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
        lineText(est, text, sizeof(text));
        noFiguresLine(dayEnd(day), want, sizeof(want));
        CHECK_TEXT(text, want);
      }
    }
    CHECK(sameEstimate(est, estimateOf(dayEnd(2), 0, 0, 0, 0, 1, 0, 30, 0, 1, 0, 12, 1)));
  }
  {
    // Fill days folded several at once, as at a start's catch-up, after a restore, or after days
    // that waited in the strip for the settings: each goes by its own voltage, as when they are
    // folded one by one, and the fold leaves the strip as it was.
    struct Case {
      uint16_t volts[4];
      uint8_t fill;
      uint16_t voc;
    };
    const Case kCases[] = {
        {{214, 0, 209, 212}, 3, 214}, {{0, 29, 0, 211}, 1, 211}, {{214, 209, 29, 0}, 2, 214}, {{30, 0, 1, 0}, 1, 30}};
    for (const Case &c : kCases) {
      Strip strip{};
      Estimate dayByDay = fresh;
      for (int day = 0; day < 4; ++day) {
        CHECK(strip.add(estimateDay(dayEnd(day), kTableProfile, 700, c.volts[day])));
        CHECK(foldPanel(strip, &dayByDay));
      }
      for (uint8_t day = 0; day < 4; ++day) {
        CHECK(estimateKinds(strip, day) == ESTIMATE_FILLED);
      }
      const Estimate want = estimateOf(dayEnd(3), 0, 0, 0, 0, c.fill, 0, c.voc, 0, 1, 0, 12, 1);
      CHECK(sameEstimate(dayByDay, want));
      Estimate atOnce = fresh;
      const Strip before = strip;
      CHECK(foldPanel(strip, &atOnce));
      CHECK(sameEstimate(atOnce, want));
      CHECK(memcmp(&before, &strip, sizeof(strip)) == 0);
    }
    // Two days folded, and then four more at once.
    Strip strip{};
    Estimate est = fresh;
    const uint16_t kVolts[] = {212, 0, 29, 215, 0, 213};
    for (int day = 0; day < 6; ++day) {
      CHECK(strip.add(estimateDay(dayEnd(day), kTableProfile, 700, kVolts[day])));
      if (day < 2) {
        CHECK(foldPanel(strip, &est));
      }
    }
    const Strip before = strip;
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(5), 0, 0, 0, 0, 3, 0, 215, 0, 1, 0, 12, 1)));
    CHECK(memcmp(&before, &strip, sizeof(strip)) == 0);
  }
  {
    // As the client reports them (readDay(), which takes a "vMax" from 0 on): three sunny days on
    // which the battery filled, whose panel read 0.0 V, 2.9 V and 3.0 V at most. One counts.
    Strip strip{};
    Estimate est = fresh;
    const char *const kVMax[] = {"0.0", "2.9", "3.0"};
    const uint16_t kTenths[] = {0, 29, 30};
    for (int day = 0; day < 3; ++day) {
      char json[160];
      CHECK(snprintf(json, sizeof(json),
                     "{\"seen\":1440,\"sun\":600,\"vMax\":%s,\"wMax\":70.0,\"pk\":70.0,\"wh\":350,"
                     "\"prof\":\"%s\"}",
                     kVMax[day], kTableProfile) > 0);
      DayMark m;
      memset(&m, 0, sizeof(m));
      uint16_t dark = 0;
      CHECK(readDayText(json, dayEnd(day), &m, &dark) && m.maxVTenths == kTenths[day]);
      CHECK(strip.add(m));
      CHECK(estimateKinds(strip, (uint8_t)day) == ESTIMATE_FILLED);
      CHECK(foldPanel(strip, &est));
    }
    CHECK(sameEstimate(est, estimateOf(dayEnd(2), 0, 0, 0, 0, 1, 0, 30, 0, 1, 0, 12, 1)));
    peText(est, text, sizeof(text));
    CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
  }
}

// The two half-years move on with the days: on 1 July and 1 January [0] goes into [1], and a
// half-year skipped clears both.
static void testHalfYears() {
  const uint32_t kJuly2026 = 1782864000UL;     // 2026-07-01 00:00:00
  const uint32_t kJanuary2025 = 1735689600UL;  // 2025-01-01 00:00:00
  const uint32_t kJanuary2026 = 1767225600UL;  // 2026-01-01 00:00:00
  const uint32_t kJanuary2027 = 1798761600UL;  // 2027-01-01 00:00:00
  CHECK(halfOf(kJuly2026 - 1U) == 12 && halfOf(kJuly2026) == 13);
  CHECK(halfOf(kJanuary2027 - 1U) == 13 && halfOf(kJanuary2027) == 14);
  {
    // A day that ended on 30 June at 23:59:59, and one on 1 July at 00:00:00. The second is a
    // second after the first, and is not counted.
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(kJuly2026 - 1U, kHillProfile, 500)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJuly2026 - 1U, 500, 0, 1, 0, 0, 0, 0, 0)));
    CHECK(strip.add(estimateDay(kJuly2026, kHillProfile, 400)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJuly2026, 400, 500, 0, 1, 0, 0, 0, 0)));
  }
  {
    // Days that ended on 30 June at 00:00:00 and at 23:59:59 stay in one half-year; the next, on 1
    // July at 23:59:59, moves it on.
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(kJuly2026 - kDaySec, kHillProfile, 500, 201)));
    CHECK(strip.add(estimateDay(kJuly2026 - 1U, kTableProfile, 500, 207)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJuly2026 - 1U, 500, 0, 1, 0, 1, 0, 207, 0)));
    CHECK(strip.add(estimateDay(kJuly2026 + kDaySec - 1U, kHillProfile, 510)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJuly2026 + kDaySec - 1U, 510, 500, 1, 1, 0, 1, 0, 207)));
  }
  {
    // December, then January.
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(kJanuary2027 - 12U * kHourSec, kTableProfile, 450, 215)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJanuary2027 - 12U * kHourSec, 0, 0, 0, 0, 1, 0, 215, 0)));
    CHECK(strip.add(estimateDay(kJanuary2027 + 12U * kHourSec, kHillProfile, 460, 220)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJanuary2027 + 12U * kHourSec, 460, 0, 1, 0, 0, 1, 0, 215)));
  }
  {
    // January 2025, then January 2026: the half-year between is skipped, and nothing of the first
    // is kept.
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(strip.add(estimateDay(kJanuary2025 + 14U * kDaySec, kHillProfile, 450, 215)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJanuary2025 + 14U * kDaySec, 450, 0, 1, 0, 0, 0, 0, 0)));
    CHECK(strip.add(estimateDay(kJanuary2026 + 14U * kDaySec, kHillProfile, 460, 220)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(kJanuary2026 + 14U * kDaySec, 460, 0, 1, 0, 0, 0, 0, 0)));
  }
  // rollHalves() itself: to the next half-year, to one further on, to the same, to an earlier one,
  // and for a record without a day. lastEnd stays where it is.
  const Estimate half13 = estimateOf(dayEnd(0), 500, 400, 3, 2, 4, 5, 200, 190, 1, 1, 12, 1);
  CHECK(halfOf(dayEnd(0)) == 13);
  Estimate est = half13;
  rollHalves(&est, 13);
  CHECK(sameEstimate(est, half13));
  rollHalves(&est, 12);
  CHECK(sameEstimate(est, half13));
  rollHalves(&est, 0);
  CHECK(sameEstimate(est, half13));
  rollHalves(&est, 14);
  CHECK(sameEstimate(est, estimateOf(dayEnd(0), 0, 500, 0, 3, 0, 4, 0, 200, 1, 1, 12, 1)));
  est = half13;
  rollHalves(&est, 15);
  CHECK(sameEstimate(est, estimateOf(dayEnd(0), 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 12, 1)));
  est = half13;
  rollHalves(&est, 153);
  CHECK(sameEstimate(est, estimateOf(dayEnd(0), 0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 12, 1)));
  Estimate none = noEstimate();
  none.pkTenths[0] = 7;  // nothing a record holds without a day, but it shows that nothing moves
  rollHalves(&none, 14);
  CHECK(none.pkTenths[0] == 7 && none.pkTenths[1] == 0 && none.lastEnd == 0);
}

// ---------------------------------------------------------------------------------------------
// The settings
// ---------------------------------------------------------------------------------------------

// Two counts of panels entered that differ clear both half-years. A count of none entered (0)
// never clears and never takes the place of one, and a first count clears nothing.
static void testCountChangeClears() {
  const Estimate one = estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 1, 0, 12, 0);
  Estimate est = one;
  EstimateInputs in = {2, 0, 12};
  CHECK(noteEstimateInputs(&est, in));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 12, 1)));
  // 2, then none.
  const Estimate two = estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 2, 0, 12, 0);
  est = two;
  in.count = 0;
  CHECK(!noteEstimateInputs(&est, in));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 2, 0, 12, 1)));
  // None, then 2: the first count entered.
  est = estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 0, 0, 12, 0);
  in.count = 2;
  CHECK(noteEstimateInputs(&est, in));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 2, 0, 12, 1)));
  // The same again: only `known`, which says that they were read, and false.
  est = two;
  CHECK(!noteEstimateInputs(&est, in));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 2, 0, 12, 1)));
  // Another figure entered, or another voltage: taken, and nothing cleared.
  in.entered = ENTERED_VOC;
  CHECK(noteEstimateInputs(&est, in));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 2, ENTERED_VOC, 12, 1)));
  in.volts = 24;
  CHECK(noteEstimateInputs(&est, in));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 2, ENTERED_VOC, 24, 1)));
  // A record without a day takes the settings as well.
  est = noEstimate();
  in.count = 3;
  CHECK(noteEstimateInputs(&est, in));
  CHECK(sameEstimate(est, estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 3, ENTERED_VOC, 24, 1)));
}

// Another count of panels (estimateOtherPanels()): the record's count and the one that the
// settings enter now, both entered and not the same. It reads the two counts alone: not the
// figures, the days, the other settings or whether they were read. noteEstimateInputs() clears
// the record exactly where it holds before the settings are taken (the server asks it then, to
// have the clear written: at once at a save, and soon where it reads them at a start or after a
// restore), and once they are taken it holds no more.
static void testEstimateOtherPanels() {
  const Estimate one = estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 1, 0, 12, 1);
  const EstimateInputs two = {2, 0, 12};
  CHECK(estimateOtherPanels(one, two));
  // The other way, and up to PANELS_MAX.
  const Estimate twoHeld = estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 2, 0, 12, 1);
  const EstimateInputs oneNow = {1, 0, 12};
  const EstimateInputs most = {PANELS_MAX, 0, 12};
  CHECK(estimateOtherPanels(twoHeld, oneNow));
  CHECK(estimateOtherPanels(one, most));
  // The same count, none entered now, and a first count entered: none is another count.
  CHECK(!estimateOtherPanels(twoHeld, two));
  const EstimateInputs none = {0, 0, 12};
  CHECK(!estimateOtherPanels(twoHeld, none));
  const Estimate noCount = estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, 0, 0, 12, 1);
  CHECK(!estimateOtherPanels(noCount, two));
  // Every pair of counts, against a record with days, settings other than the ones read and
  // `known` set, and against one without a day that was never read: the rule, the clear where it
  // holds and nowhere else, and no other count once the settings are taken.
  static const uint8_t kCounts[] = {0, 1, 2, 3, 99, PANELS_MAX};
  for (const uint8_t had : kCounts) {
    for (const uint8_t now : kCounts) {
      const bool other = had != 0 && now != 0 && had != now;
      const EstimateInputs read = {now, ENTERED_WATTS, 12};
      const uint8_t taken = now != 0 ? now : had;
      for (int days = 0; days < 2; ++days) {
        const Estimate est = days != 0 ? estimateOf(dayEnd(3), 500, 480, 4, 6, 7, 9, 205, 210, had, ENTERED_VOC, 24, 1)
                                       : estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, had, 0, 0, 0);
        CHECK(estimateOtherPanels(est, read) == other);
        Estimate noted = est;
        CHECK(noteEstimateInputs(&noted, read));
        const Estimate want =
            other || days == 0 ? estimateOf(est.lastEnd, 0, 0, 0, 0, 0, 0, 0, 0, taken, ENTERED_WATTS, 12, 1)
                               : estimateOf(est.lastEnd, 500, 480, 4, 6, 7, 9, 205, 210, taken, ENTERED_WATTS, 12, 1);
        CHECK(sameEstimate(noted, want));
        CHECK(!estimateOtherPanels(noted, read));
      }
    }
  }
}

// After another count of panels the new panels' days are judged against the strip, which still
// holds the old panels' days: a clear day is a harvest day where its best half hour is near the
// best of the strip's days (estimateKinds()). Fewer panels give less than the old ones did, and
// where that is under SUNNY_PERCENT of the old panels' best half hour (two panels to one, as here;
// three to two too), their days are no harvest days until the last of the old panels' days has left
// the strip (STRIP_DAYS after it: with a report each day the strip lets it go a day before the two
// weeks of the days read would, testEstimateDaysOfTheTwoWeeks()), and the power comes back three
// harvest days after that: here after day 29, sixteen days after the old panels' last day. More
// panels than before give more than
// any day of the strip, and their days count at once. A fill day is judged against the strip too:
// where the fewer panels give under FILL_PERCENT of what the old ones gave at their best (two
// panels to one), no day of theirs is a fill day until the old panels' days have left the strip,
// and the Voc comes back as late as the power; from FILL_PERCENT on (three panels to two), a day on
// which their battery fills is one at once.
static void testFewerPanelsWaitForTheStrip() {
  CHECK(STRIP_DAYS == 14);
  Strip strip{};
  Estimate est = noEstimate();
  CHECK(noteEstimateInputs(&est, EstimateInputs{2, 0, 12}));
  // Two panels, 100.0 W at best on 14 clear days.
  for (uint8_t d = 0; d < 14; ++d) {
    CHECK(strip.add(estimateDay(dayEnd(d), kHillProfile, 1000, 205)));
    CHECK(foldPanel(strip, &est));
  }
  CHECK(sameEstimate(est, estimateOf(dayEnd(13), 1000, 0, 14, 0, 0, 0, 0, 0, 2, 0, 12, 1)));
  char text[128];
  // One of them taken off: the record is cleared, and the one panel gives 50.0 W at best.
  CHECK(noteEstimateInputs(&est, EstimateInputs{1, 0, 12}));
  for (uint8_t d = 14; d < 30; ++d) {
    CHECK(strip.add(estimateDay(dayEnd(d), kHillProfile, 500, 205)));
    CHECK(estimateKinds(strip, (uint8_t)(strip.size() - 1)) == (d >= 27 ? ESTIMATE_HARVEST : 0));
    CHECK(foldPanel(strip, &est));
    peText(est, text, sizeof(text));
    CHECK_TEXT(text, d < 29 ? "{\"wp\":\"n\",\"wo\":\"n\"}" : "{\"p\":[500,37,3],\"wo\":\"n\"}");
  }
  // Two panels again: their first three clear days are harvest days, and the power is back.
  CHECK(noteEstimateInputs(&est, EstimateInputs{2, 0, 12}));
  for (uint8_t d = 30; d < 33; ++d) {
    CHECK(strip.add(estimateDay(dayEnd(d), kHillProfile, 1000, 205)));
    CHECK(estimateKinds(strip, (uint8_t)(strip.size() - 1)) == ESTIMATE_HARVEST);
    CHECK(foldPanel(strip, &est));
  }
  peText(est, text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[1000,75,3],\"wo\":\"n\"}");
  // The fill days are judged against the strip too. The one panel's days on which the battery
  // fills in the afternoon give half of what the two gave at their best: under FILL_PERCENT of the
  // most that the strip's days gave then, they show no battery filling (fillShown()), nor are they
  // sunny days that fell from their best (SUNNY_PERCENT), until the two panels' days have left the
  // strip. So the Voc comes back as late as the power, here after day 29 as well.
  Strip fills{};
  Estimate voc = noEstimate();
  CHECK(noteEstimateInputs(&voc, EstimateInputs{2, 0, 12}));
  for (uint8_t d = 0; d < 14; ++d) {
    CHECK(fills.add(estimateDay(dayEnd(d), kHillProfile, 1000, 205)));
    CHECK(foldPanel(fills, &voc));
  }
  CHECK(noteEstimateInputs(&voc, EstimateInputs{1, 0, 12}));
  for (uint8_t d = 14; d < 30; ++d) {
    CHECK(fills.add(estimateDay(dayEnd(d), kAfternoonFillProfile, 500, 209)));
    CHECK(estimateKinds(fills, (uint8_t)(fills.size() - 1)) == (d >= 27 ? ESTIMATE_FILLED : 0));
    CHECK(foldPanel(fills, &voc));
    peText(voc, text, sizeof(text));
    CHECK_TEXT(text, d < 29 ? "{\"wp\":\"n\",\"wo\":\"n\"}" : "{\"wp\":\"f\",\"o\":[209,3]}");
  }
  // Three panels to two: their best half hour gives two thirds of what the three gave, which is
  // FILL_PERCENT or more, so a day of theirs on which the battery fills shows it against the three
  // panels' days at once (it is no sunny day beside them), and the Voc is back after the third.
  Strip three{};
  Estimate fewer = noEstimate();
  CHECK(noteEstimateInputs(&fewer, EstimateInputs{3, 0, 12}));
  for (uint8_t d = 0; d < 14; ++d) {
    CHECK(three.add(estimateDay(dayEnd(d), kHillProfile, 1500, 205)));
    CHECK(foldPanel(three, &fewer));
  }
  CHECK(noteEstimateInputs(&fewer, EstimateInputs{2, 0, 12}));
  for (uint8_t d = 14; d < 17; ++d) {
    CHECK(three.add(estimateDay(dayEnd(d), kAfternoonFillProfile, 1000, 209)));
    CHECK(estimateKinds(three, (uint8_t)(three.size() - 1)) == ESTIMATE_FULL);
    CHECK(foldPanel(three, &fewer));
  }
  peText(fewer, text, sizeof(text));
  CHECK_TEXT(text, "{\"wp\":\"f\",\"o\":[209,3]}");
}

// A fill day's Voc is the highest panel voltage of its whole day, and a day can be longer than the
// 24 hours of its profile: one held over to the next report (its figures did not fit into the one
// before), or one whose report went out late. A save of the settings that enters another count of
// panels moves lastEnd on to a day past the end of the save's half hour, the half hour that the
// save falls in by a clock CLOCK_AHEAD_SEC ahead (the server's notePanelEstimateConfig(), done here
// by hand), and the first day that ends after it can so hold hours before the save, the old
// panels', in its voltage, though not in its profile. It gives its Voc only where the day before it
// in the strip ended no more than a day before lastEnd: at or after the end of the save's half
// hour. A day that gives none is not counted as a fill day. Days after a lastEnd that is the end of
// a day folded are not held back so (the day before them ended at lastEnd or later), nor is a
// record's first day.
static void testVocOfADayLongerThanItsProfile() {
  // Two panels in series, 44.0 V: a clear day, then two sunny ones on which the battery fills, all
  // 100.0 W at best. In their place one panel of the same power, 22.0 V.
  const auto oldPanels = [](Strip *strip, Estimate *est) {
    *est = noEstimate();
    CHECK(noteEstimateInputs(est, EstimateInputs{2, 0, 12}));
    CHECK(strip->add(estimateDay(dayEnd(0), kHillProfile, 1000, 440)));
    CHECK(foldPanel(*strip, est));
    for (int day = 1; day <= 2; ++day) {
      CHECK(strip->add(estimateDay(dayEnd(day), kTableProfile, 1000, 440)));
      CHECK(estimateKinds(*strip, (uint8_t)day) == (ESTIMATE_FULL | ESTIMATE_FILLED));
      CHECK(foldPanel(*strip, est));
    }
    CHECK(est->vocTenths[0] == 440 && est->fillDays[0] == 2 && est->harvestDays[0] == 1);
  };
  const auto saveOnePanel = [](Estimate *est, uint32_t at) {
    CHECK(noteEstimateInputs(est, EstimateInputs{1, 0, 12}));
    const uint32_t fast = at + (uint32_t)CLOCK_AHEAD_SEC;  // the save by a clock that much ahead
    est->lastEnd = (fast + SLOT_SEC - 1U) / SLOT_SEC * SLOT_SEC + (uint32_t)SLOTS * SLOT_SEC;
  };
  {
    // Saved at 08:50, fifty minutes after day 2's report: lastEnd is a day past 09:00. The next
    // report could not carry the panel's day, so the one after it carries two days as one, 48
    // hours of polls: its highest voltage is the old panels', from the morning of the save, and its
    // profile (its last 24 hours) the new panel's. No Voc, and no fill day; the next day gives both.
    Strip strip{};
    Estimate est;
    oldPanels(&strip, &est);
    saveOnePanel(&est, dayEnd(2) + 50U * 60U);
    CHECK(est.lastEnd == dayEnd(3) + 2U * SLOT_SEC && est.vocTenths[0] == 0 && est.fillDays[0] == 0);
    CHECK(strip.add(estimateDay(dayEnd(4), kTableProfile, 1000, 440, 2880)));
    CHECK(estimateKinds(strip, 3) == (ESTIMATE_FULL | ESTIMATE_FILLED));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(4), 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    CHECK(strip.add(estimateDay(dayEnd(5), kTableProfile, 1000, 220)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(5), 0, 0, 0, 0, 1, 0, 220, 0, 1, 0, 12, 1)));
  }
  {
    // The day held over is a clear one: its power is of its profile, the new panel's, and is
    // taken. A clear day gives no Voc in any case.
    Strip strip{};
    Estimate est;
    oldPanels(&strip, &est);
    saveOnePanel(&est, dayEnd(2) + 50U * 60U);
    CHECK(strip.add(estimateDay(dayEnd(4), kHillProfile, 1000, 440, 2880)));
    CHECK(estimateKinds(strip, 3) == ESTIMATE_HARVEST);
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(4), 1000, 0, 1, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
  }
  {
    // Saved at 08:10, ten minutes after day 2's report: lastEnd is a day past 08:30. Day 3's
    // report goes out an hour late, so its day began ten minutes before the save, and its highest
    // voltage can be the old panels'. It is past lastEnd, not counted (less than 20 hours after
    // it), and gives no Voc. Day 4's, on time, began after the save.
    Strip strip{};
    Estimate est;
    oldPanels(&strip, &est);
    saveOnePanel(&est, dayEnd(2) + 10U * 60U);
    CHECK(est.lastEnd == dayEnd(3) + SLOT_SEC);
    CHECK(strip.add(estimateDay(dayEnd(3) + kHourSec, kTableProfile, 1000, 440)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(3) + kHourSec, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    CHECK(strip.add(estimateDay(dayEnd(4), kTableProfile, 1000, 220)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(4), 0, 0, 0, 0, 1, 0, 220, 0, 1, 0, 12, 1)));
  }
  {
    // Saved at 07:40, twenty minutes before day 2's report: lastEnd is a day past 08:00, the end of
    // day 2 itself, so day 3 began at the end of the save's half hour. Its report goes out half a
    // minute late: past lastEnd, not counted, and its Voc is taken.
    Strip strip{};
    Estimate est;
    oldPanels(&strip, &est);
    saveOnePanel(&est, dayEnd(2) - 20U * 60U);
    CHECK(est.lastEnd == dayEnd(3));
    CHECK(strip.add(estimateDay(dayEnd(3) + 30U, kTableProfile, 1000, 220)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(3) + 30U, 0, 0, 0, 0, 0, 0, 220, 0, 1, 0, 12, 1)));
  }
  {
    // With no save between, a day held over gives its Voc: the panels are the same.
    Strip strip{};
    Estimate est;
    oldPanels(&strip, &est);
    CHECK(strip.add(estimateDay(dayEnd(4), kTableProfile, 1000, 450, 2880)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(4), 1000, 0, 1, 0, 3, 0, 450, 0, 2, 0, 12, 1)));
  }
  {
    // The strip holds no day before it (the strip was lost while the record was kept): it is not
    // known to have begun after the save, and gives no Voc. A record's first day gives its own.
    Strip strip{};
    Estimate est = estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 2, 0, 12, 1);
    saveOnePanel(&est, dayEnd(2) + 50U * 60U);
    CHECK(strip.add(estimateDay(dayEnd(4), kTableProfile, 1000, 440)));
    CHECK(foldPanel(strip, &est));
    CHECK(sameEstimate(est, estimateOf(dayEnd(4), 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1)));
    Estimate first = estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 1, 0, 12, 1);
    CHECK(foldPanel(strip, &first));
    CHECK(sameEstimate(first, estimateOf(dayEnd(4), 0, 0, 0, 0, 1, 0, 440, 0, 1, 0, 12, 1)));
  }
}

// The days that a record counts are read as readDays() reads them (daysRead()): only those that
// ended in the two weeks up to the newest (USUAL_WINDOW_SEC). After a client was away for longer,
// its days back are classed against the days since alone, as a new client's first days are. So the
// old panels' days no longer keep fewer panels' days from being harvest days, though the strip still
// holds them: the power comes back after the third day back, where the strip alone would have held
// it until the old panels' days had left (testFewerPanelsWaitForTheStrip()). And an overcast first
// day back, read alone, is a sunny day beside itself and a harvest day: it is counted, and the power
// stays the best of the half-year. Days -60 on, all in the second half of 2026.
static void testEstimateDaysOfTheTwoWeeks() {
  CHECK(USUAL_WINDOW_SEC == 14 * kDaySec);
  CHECK(halfOf(dayEnd(-60)) == halfOf(dayEnd(-20)));
  char text[128];
  char want[64];
  // Two panels, 100.0 W at best on 14 clear days, then one of them taken off, and the client away:
  // its first day back, with the one panel at 50.0 W, is a harvest day once the old panels' last
  // day ended more than two weeks before it, to the second, and the next day back is one either way.
  const uint32_t kAway[] = {14 * kDaySec, 14 * kDaySec + 1, 21 * kDaySec};
  for (size_t a = 0; a < sizeof(kAway) / sizeof(kAway[0]); ++a) {
    Strip strip{};
    Estimate est = noEstimate();
    CHECK(noteEstimateInputs(&est, EstimateInputs{2, 0, 12}));
    for (int d = -60; d <= -47; ++d) {
      CHECK(strip.add(estimateDay(dayEnd(d), kHillProfile, 1000, 205)));
      CHECK(foldPanel(strip, &est));
    }
    CHECK(noteEstimateInputs(&est, EstimateInputs{1, 0, 12}));
    const bool gone = kAway[a] > USUAL_WINDOW_SEC;
    unsigned counted = 0;
    for (uint32_t back = 1; back <= 4; ++back) {
      CHECK(strip.add(estimateDay(dayEnd(-47) + kAway[a] + (back - 1) * kDaySec, kHillProfile, 500, 205)));
      // The strip still holds the old panels' days: 13 of them after the first day back.
      CHECK(strip.size() == STRIP_DAYS);
      CHECK(strip.at(0).end == dayEnd(-60 + (int)back));
      const bool harvest = gone || back > 1;
      CHECK(estimateKinds(strip, (uint8_t)(strip.size() - 1)) == (harvest ? ESTIMATE_HARVEST : 0));
      CHECK(countsAre(kindCounts(strip), readDays(strip, 0)));
      CHECK(foldPanel(strip, &est));
      counted += harvest ? 1U : 0U;
      if (counted >= ESTIMATE_PANEL_DAYS) {
        snprintf(want, sizeof(want), "{\"p\":[500,37,%u],\"wo\":\"n\"}", counted);
      } else {
        snprintf(want, sizeof(want), "{\"wp\":\"n\",\"wo\":\"n\"}");
      }
      peText(est, text, sizeof(text));
      CHECK_TEXT(text, want);
    }
    CHECK(counted == (gone ? 4U : 3U));
  }
  // The same two panels all along. An overcast day, 30.0 W at best, is no sunny day beside the
  // clear days before it, and a sunny day beside itself alone, as a client's first day is.
  Strip near{};
  for (int d = -60; d <= -47; ++d) {
    CHECK(near.add(estimateDay(dayEnd(d), kHillProfile, 1000, 205)));
  }
  CHECK(near.add(estimateDay(dayEnd(-46), kHillProfile, 300, 205)));
  CHECK(estimateKinds(near, (uint8_t)(near.size() - 1)) == 0);
  CHECK(countsAre(kindCounts(near), readDays(near, 0)));
  Strip first{};
  CHECK(first.add(estimateDay(dayEnd(-46), kHillProfile, 300, 205)));
  CHECK(estimateKinds(first, 0) == ESTIMATE_HARVEST);
  // As the first day back after three weeks away it is read alone, and so a harvest day: counted,
  // with the power still the best of the half-year. The next day, clear, makes it no sunny day of
  // the strip as it is now (readDays() counts it no more), and the record keeps the count that it
  // made at the fold.
  Strip same{};
  Estimate kept = noEstimate();
  CHECK(noteEstimateInputs(&kept, EstimateInputs{2, 0, 12}));
  for (int d = -60; d <= -47; ++d) {
    CHECK(same.add(estimateDay(dayEnd(d), kHillProfile, 1000, 205)));
    CHECK(foldPanel(same, &kept));
  }
  CHECK(sameEstimate(kept, estimateOf(dayEnd(-47), 1000, 0, 14, 0, 0, 0, 0, 0, 2, 0, 12, 1)));
  CHECK(same.add(estimateDay(dayEnd(-26), kHillProfile, 300, 205)));
  CHECK(estimateKinds(same, (uint8_t)(same.size() - 1)) == ESTIMATE_HARVEST);
  CHECK(countsAre(kindCounts(same), readDays(same, 0)));
  CHECK(foldPanel(same, &kept));
  CHECK(sameEstimate(kept, estimateOf(dayEnd(-26), 1000, 0, 15, 0, 0, 0, 0, 0, 2, 0, 12, 1)));
  peText(kept, text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[1000,75,15],\"wo\":\"n\"}");
  CHECK(same.add(estimateDay(dayEnd(-25), kHillProfile, 1000, 205)));
  CHECK(estimateKinds(same, (uint8_t)(same.size() - 2)) == 0);
  CHECK(estimateKinds(same, (uint8_t)(same.size() - 1)) == ESTIMATE_HARVEST);
  CHECK(countsAre(kindCounts(same), readDays(same, 0)));
  CHECK(foldPanel(same, &kept));
  CHECK(sameEstimate(kept, estimateOf(dayEnd(-25), 1000, 0, 16, 0, 0, 0, 0, 0, 2, 0, 12, 1)));
}

static EstimateInputs inputsText(const char *json) {
  JsonDocument doc;
  CHECK(deserializeJson(doc, json) == DeserializationError::Ok);
  return estimateInputsOf(doc.as<JsonVariantConst>());
}

static bool isInputs(const EstimateInputs &in, uint8_t count, uint8_t entered, uint8_t volts) {
  return in.count == count && in.entered == entered && in.volts == volts;
}

// What a client's config gives its record: the figures entered are the numbers above 0, whatever
// labelWatts() makes of them; the count is a whole number from 1 to PANELS_MAX; the voltage is
// readSettings()'s.
static void testEstimateInputsOf() {
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"watts\":70}}"), 0, ENTERED_WATTS, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"watts\":70.5}}"), 0, ENTERED_WATTS, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"watts\":0}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"watts\":-5}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"watts\":\"70\"}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{}"), 0, 0, 0));
  CHECK(isInputs(inputsText("null"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"voc\":21.5}}"), 0, ENTERED_VOC, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"voc\":0}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"voc\":\"21.5\"}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"watts\":70,\"voc\":21.5,\"count\":2}}"), 2,
                 ENTERED_WATTS | ENTERED_VOC, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"count\":2}}"), 2, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"count\":100}}"), 100, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"count\":0}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"count\":101}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"count\":\"2\"}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"count\":2.5}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"count\":-2}}"), 0, 0, 0));
  // Watts entered beside a count out of range: no rated power (labelWatts()), and entered all the
  // same, so that no estimate stands beside the figure the client was given.
  JsonDocument doc;
  CHECK(deserializeJson(doc, "{\"solarPanel\":{\"watts\":70,\"count\":101}}") == DeserializationError::Ok);
  CHECK(readSettings(doc.as<JsonVariantConst>()).labelW == 0);
  CHECK(isInputs(estimateInputsOf(doc.as<JsonVariantConst>()), 0, ENTERED_WATTS, 0));
  // The battery's nominal voltage.
  CHECK(isInputs(inputsText("{\"batteryConfig\":{}}"), 0, 0, 12));
  CHECK(isInputs(inputsText("{\"batteryConfig\":{\"nominalVoltage\":24}}"), 0, 0, 24));
  CHECK(isInputs(inputsText("{\"batteryConfig\":{\"nominalVoltage\":12}}"), 0, 0, 12));
  CHECK(isInputs(inputsText("{\"batteryConfig\":{\"nominalVoltage\":48}}"), 0, 0, 0));
  CHECK(isInputs(inputsText("{\"solarPanel\":{\"watts\":70,\"count\":2},\"batteryConfig\":{\"nominalVoltage\":24}}"),
                 2, ENTERED_WATTS, 24));
}

// ---------------------------------------------------------------------------------------------
// What the page is given
// ---------------------------------------------------------------------------------------------

// The power and its current with ESTIMATE_PANEL_DAYS harvest days, counted over both half-years,
// and the Voc with as many fill days.
static void testShownAfterThreeDays() {
  char text[128];
  peText(estimateOf(dayEnd(0), 500, 0, 2, 0, 0, 0, 0, 0, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
  peText(estimateOf(dayEnd(0), 500, 0, 3, 0, 0, 0, 0, 0, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[500,37,3],\"wo\":\"n\"}");
  peText(estimateOf(dayEnd(0), 400, 500, 1, 2, 0, 0, 0, 0, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[500,37,3],\"wo\":\"n\"}");
  peText(estimateOf(dayEnd(0), 520, 500, 1, 2, 0, 0, 0, 0, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[520,39,3],\"wo\":\"n\"}");
  peText(estimateOf(dayEnd(0), 0, 0, 0, 0, 2, 0, 210, 0, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
  peText(estimateOf(dayEnd(0), 0, 0, 0, 0, 3, 0, 210, 0, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"wp\":\"f\",\"o\":[210,3]}");
  peText(estimateOf(dayEnd(0), 0, 0, 0, 0, 1, 2, 200, 210, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"wp\":\"f\",\"o\":[210,3]}");
  peText(estimateOf(dayEnd(0), 0, 0, 0, 0, 1, 1, 200, 210, 0, 0, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
}

// The current into the battery at the best half hour: the power over 13.2 V for each 12 V of the
// battery, in tenths of an amp, rounded down; none without a voltage of 12 or 24.
static void testAmps() {
  CHECK(estimateAmpsTenths(521, 12) == 39);
  CHECK(estimateAmpsTenths(521, 24) == 19);
  CHECK(estimateAmpsTenths(521, 0) == 0);
  CHECK(estimateAmpsTenths(521, 48) == 0);
  CHECK(estimateAmpsTenths(521, 13) == 0);
  CHECK(estimateAmpsTenths(65535, 12) == 4964);
  CHECK(estimateAmpsTenths(65535, 24) == 2482);
  CHECK(estimateAmpsTenths(0, 12) == 0);
  CHECK(estimateAmpsTenths(132, 12) == 10);  // 13.2 W at 13.2 V: 1.0 A
  CHECK(estimateAmpsTenths(131, 12) == 9);
  char text[128];
  peText(estimateOf(dayEnd(0), 521, 0, 3, 0, 0, 0, 0, 0, 0, 0, 0, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[521,0,3],\"wo\":\"n\"}");
  peText(estimateOf(dayEnd(0), 521, 0, 3, 0, 0, 0, 0, 0, 0, 0, 24, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[521,19,3],\"wo\":\"n\"}");
}

// Until the power is shown: "f" where the battery fills before the panel's best hours (fill days
// ESTIMATE_PANEL_DAYS or more and at least ESTIMATE_FILLS_PER_HARVEST times the harvest days),
// "n" otherwise.
static void testWpRule() {
  struct Case {
    uint8_t harvest;
    uint8_t fill;
    const char *wp;
  };
  const Case kCases[] = {{0, 3, "f"}, {1, 2, "n"}, {2, 4, "f"}, {2, 3, "n"}, {0, 0, "n"},
                         {1, 3, "f"}, {0, 2, "n"}, {2, 5, "f"}, {1, 255, "f"}};
  for (const Case &c : kCases) {
    char text[128];
    peText(estimateOf(dayEnd(0), 500, 0, c.harvest, 0, c.fill, 0, 200, 0, 0, ENTERED_VOC, 12, 1), text,
           sizeof(text));
    char want[32];
    CHECK(snprintf(want, sizeof(want), "{\"wp\":\"%s\"}", c.wp) > 0);
    CHECK_TEXT(text, want);
  }
}

// The page is never given a power of 0 or a Voc under 3.0 V. The power is given from a tenth of a
// watt: a harvest day is read (daysRead()), so its best half hour was measured and is above 0.
// Under half a watt at best on the days counted the page says about 0 W, as for a panel that has
// failed, or one whose days counted were all dim (clear only beside one another). The Voc is given
// only from 3.0 V (OPEN_INPUT_V, as a fill day counts): under it a panel input has nothing behind
// it, and the day has no reading of the panel's voltage. No fold makes a record with the days and
// a power of 0 or a Voc under 3.0 V, but one read from a file that was edited by hand or damaged
// can be one. The page is then given the reasons as with too few days: "wp" by its rule, and "wo"
// "n".
static void testZeroNeverShown() {
  CHECK(ESTIMATE_LEAST_VOC_TENTHS == 30);
  struct Case {
    Estimate est;
    const char *json;
  };
  const Case kCases[] = {
      // Fill days and no Voc, in one half-year or over both.
      {estimateOf(dayEnd(0), 0, 0, 0, 0, 3, 0, 0, 0, 0, 0, 12, 1), "{\"wp\":\"f\",\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 0, 0, 0, 0, 1, 2, 0, 0, 0, 0, 12, 1), "{\"wp\":\"f\",\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 500, 0, 3, 0, 255, 255, 0, 0, 0, 0, 12, 1), "{\"p\":[500,37,3],\"wo\":\"n\"}"},
      // Harvest days and no power: "wp" by its rule, "f" with twice as many fill days or more.
      {estimateOf(dayEnd(0), 0, 0, 3, 0, 0, 0, 0, 0, 0, 0, 12, 1), "{\"wp\":\"n\",\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 0, 0, 255, 255, 0, 0, 0, 0, 0, 0, 12, 1), "{\"wp\":\"n\",\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 0, 0, 2, 1, 5, 0, 210, 0, 0, 0, 12, 1), "{\"wp\":\"n\",\"o\":[210,5]}"},
      {estimateOf(dayEnd(0), 0, 0, 2, 1, 6, 0, 210, 0, 0, 0, 12, 1), "{\"wp\":\"f\",\"o\":[210,6]}"},
      // Neither figure, with the days of both.
      {estimateOf(dayEnd(0), 0, 0, 3, 0, 6, 0, 0, 0, 0, 0, 24, 1), "{\"wp\":\"f\",\"wo\":\"n\"}"},
      // A figure in either half-year is one, and the higher of the two is given.
      {estimateOf(dayEnd(0), 0, 500, 3, 0, 3, 0, 0, 210, 0, 0, 12, 1), "{\"p\":[500,37,3],\"o\":[210,3]}"},
      {estimateOf(dayEnd(0), 500, 0, 0, 3, 0, 3, 210, 0, 0, 0, 12, 1), "{\"p\":[500,37,3],\"o\":[210,3]}"},
      // The power from a tenth of a watt, in either half-year, which the page shows as about 0 W
      // up to 4 tenths (with no current, under a tenth of an amp), also where the fill days are
      // twice the harvest days or more. The Voc from 3.0 V: 2.9 V is under OPEN_INPUT_V, and the
      // page shows 3.0 V as about 3 V.
      {estimateOf(dayEnd(0), 1, 0, 3, 0, 3, 0, 1, 0, 0, 0, 12, 1), "{\"p\":[1,0,3],\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 0, 1, 0, 3, 0, 3, 0, 29, 0, 0, 12, 1), "{\"p\":[1,0,3],\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 1, 0, 3, 0, 3, 0, 29, 0, 0, 0, 24, 1), "{\"p\":[1,0,3],\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 4, 0, 3, 0, 3, 0, 29, 0, 0, 0, 24, 1), "{\"p\":[4,0,3],\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 4, 0, 3, 0, 6, 0, 29, 0, 0, 0, 12, 1), "{\"p\":[4,0,3],\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 5, 0, 3, 0, 3, 0, 30, 0, 0, 0, 12, 1), "{\"p\":[5,0,3],\"o\":[30,3]}"},
      {estimateOf(dayEnd(0), 0, 5, 0, 3, 0, 3, 0, 30, 0, 0, 12, 1), "{\"p\":[5,0,3],\"o\":[30,3]}"},
      // An entered figure hides its reason as well (testEnteredHides()).
      {estimateOf(dayEnd(0), 0, 0, 3, 0, 3, 0, 0, 0, 0, ENTERED_WATTS, 12, 1), "{\"wo\":\"n\"}"},
      {estimateOf(dayEnd(0), 0, 0, 3, 0, 3, 0, 0, 0, 0, ENTERED_VOC, 12, 1), "{\"wp\":\"n\"}"},
  };
  for (const Case &c : kCases) {
    char text[128];
    peText(c.est, text, sizeof(text));
    CHECK_TEXT(text, c.json);
  }
  // From the days: three clear days of a panel that gave a tenth of a watt at best are harvest
  // days, and the page is given that power. A day of the same shape whose best half hour is 0 is
  // not read (daysRead()), so it is no harvest day: no fold counts a harvest day with a power of 0.
  Strip strip{};
  Estimate est = noEstimate();
  for (uint8_t d = 0; d < 3; ++d) {
    CHECK(strip.add(estimateDay(dayEnd(d), kHillProfile, 1, 205)));
    CHECK(estimateKinds(strip, d) == ESTIMATE_HARVEST);
  }
  CHECK(foldPanel(strip, &est));
  CHECK(sameEstimate(est, estimateOf(dayEnd(2), 1, 0, 3, 0, 0, 0, 0, 0)));
  char text[128];
  peText(est, text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[1,0,3],\"wo\":\"n\"}");
  CHECK(strip.add(estimateDay(dayEnd(3), kHillProfile, 0, 205)));
  CHECK(estimateKinds(strip, 3) == 0);
  CHECK(foldPanel(strip, &est));
  CHECK(sameEstimate(est, estimateOf(dayEnd(3), 1, 0, 3, 0, 0, 0, 0, 0)));
}

// An entered figure hides its estimate: the watts hide the power and the current, and the Voc
// the Voc. With both entered there is nothing to say.
static void testEnteredHides() {
  char text[128];
  peText(estimateOf(dayEnd(0), 500, 0, 5, 0, 5, 0, 200, 0, 0, ENTERED_WATTS, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"o\":[200,5]}");
  peText(estimateOf(dayEnd(0), 500, 0, 0, 0, 5, 0, 200, 0, 0, ENTERED_WATTS, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"o\":[200,5]}");
  peText(estimateOf(dayEnd(0), 500, 0, 5, 0, 5, 0, 200, 0, 0, ENTERED_VOC, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[500,37,5]}");
  peText(estimateOf(dayEnd(0), 500, 0, 5, 0, 0, 0, 200, 0, 0, ENTERED_VOC, 12, 1), text, sizeof(text));
  CHECK_TEXT(text, "{\"p\":[500,37,5]}");
  peText(estimateOf(dayEnd(0), 500, 0, 5, 0, 5, 0, 200, 0, 0, ENTERED_WATTS | ENTERED_VOC, 12, 1), text,
         sizeof(text));
  CHECK_TEXT(text, "{}");
  // Whether there is anything to say: the settings read, a lastEnd (a day folded, or a save of
  // another count that moved it on), and not both entered.
  CHECK(estimateSays(estimateOf(dayEnd(0), 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 1)));
  CHECK(estimateSays(estimateOf(dayEnd(0), 0, 0, 0, 0, 0, 0, 0, 0, 0, ENTERED_WATTS, 12, 1)));
  CHECK(estimateSays(estimateOf(dayEnd(0), 0, 0, 0, 0, 0, 0, 0, 0, 0, ENTERED_VOC, 12, 1)));
  CHECK(!estimateSays(estimateOf(dayEnd(0), 0, 0, 0, 0, 0, 0, 0, 0, 0, ENTERED_WATTS | ENTERED_VOC, 12, 1)));
  CHECK(!estimateSays(estimateOf(dayEnd(0), 500, 0, 5, 0, 5, 0, 200, 0, 0, 0, 12, 0)));
  CHECK(!estimateSays(estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 1)));
}

// The "pe" of the build plan's examples, to the character, and its sizes in the client list with
// the comma before it.
static void testEstimateStatusKeys() {
  const Estimate first = estimateOf(1796792400UL, 521, 498, 14, 9, 22, 30, 209, 206, 1, 0, 12, 1);
  const Estimate second = estimateOf(1796788800UL, 0, 0, 0, 0, 3, 1, 212, 205, 0, ENTERED_WATTS, 24, 1);
  const Estimate fresh = estimateOf(1796792400UL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 1);
  const Estimate fillsFirst = estimateOf(1796792400UL, 300, 0, 0, 1, 30, 11, 214, 200, 0, 0, 12, 1);
  const Estimate widest = estimateOf(3999999999UL, 65535, 0, 255, 255, 255, 255, 65535, 0, 1, 0, 12, 1);
  struct Case {
    const Estimate *est;
    const char *json;
    size_t listed;  // with ,"pe": before it
  };
  const Case kCases[] = {
      {&first, "{\"p\":[521,39,23],\"o\":[209,52]}", 36},
      {&second, "{\"o\":[212,4]}", 19},
      {&fresh, "{\"wp\":\"n\",\"wo\":\"n\"}", 25},
      {&fillsFirst, "{\"wp\":\"f\",\"o\":[214,41]}", 29},
      {&widest, "{\"p\":[65535,4964,510],\"o\":[65535,510]}", 44},
  };
  for (const Case &c : kCases) {
    char text[128];
    peText(*c.est, text, sizeof(text));
    CHECK_TEXT(text, c.json);
    CHECK(strlen(",\"pe\":") + strlen(text) == c.listed);
    CHECK(estimateSays(*c.est));
  }
}

// ---------------------------------------------------------------------------------------------
// The file
// ---------------------------------------------------------------------------------------------

// A record written as a line and read back is the same record, but for `known`, which is not
// written, and for bits of `entered` other than the two. The line is what ArduinoJson makes of
// the same object.
static void testEstimateLineRoundTrip() {
  const char *const kUid = "dev:860000000000001";
  const Estimate kRecords[] = {
      estimateOf(1600000001UL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0),
      estimateOf(1796792400UL, 521, 498, 14, 9, 22, 30, 209, 206, 1, 0, 12, 1),
      estimateOf(1796788800UL, 0, 0, 0, 0, 3, 1, 212, 205, 0, ENTERED_WATTS, 24, 1),
      estimateOf(1796792400UL, 1, 2, 3, 4, 5, 6, 7, 8, 9, ENTERED_VOC, 12, 0),
      estimateOf(1796792400UL, 300, 0, 0, 1, 30, 11, 214, 200, 0, 0xFF, 12, 1),
      estimateOf(3999999999UL, 65535, 65535, 255, 255, 255, 255, 2000, 2000, PANELS_MAX,
                 ENTERED_WATTS | ENTERED_VOC, 24, 1),
  };
  for (const Estimate &est : kRecords) {
    char line[ESTIMATE_LINE_MAX + 1] = "";
    const size_t length = writeEstimateLine(kUid, est, line, sizeof(line));
    CHECK(length > 1 && length == strlen(line) && line[length - 1] == '\n');
    JsonDocument doc;
    doc["c"] = kUid;
    JsonArray e = doc["e"].to<JsonArray>();
    e.add(est.lastEnd);
    e.add(est.count);
    e.add(est.entered & (ENTERED_WATTS | ENTERED_VOC));
    e.add(est.volts);
    JsonArray p = doc["p"].to<JsonArray>();
    p.add(est.pkTenths[0]);
    p.add(est.pkTenths[1]);
    p.add(est.harvestDays[0]);
    p.add(est.harvestDays[1]);
    p.add(est.fillDays[0]);
    p.add(est.fillDays[1]);
    p.add(est.vocTenths[0]);
    p.add(est.vocTenths[1]);
    char built[ESTIMATE_LINE_MAX + 1] = "";
    const size_t builtLength = serializeJson(doc, built, sizeof(built));
    CHECK(builtLength + 1 == length && length > 0 && strncmp(line, built, builtLength) == 0);
    char uid[CLIENT_ID_MAX + 1] = "as it was";
    Estimate back;
    memset(&back, 0x5A, sizeof(back));
    bool noMemory = true;
    CHECK(readEstimateLine(line, uid, sizeof(uid), &back, &noMemory) && !noMemory);
    Estimate want = est;
    want.known = 0;
    want.entered = (uint8_t)(est.entered & (ENTERED_WATTS | ENTERED_VOC));
    CHECK(sameEstimate(back, want));
    CHECK_TEXT(uid, kUid);
  }
  // The build plan's example, to the character.
  char line[ESTIMATE_LINE_MAX + 1] = "";
  CHECK(writeEstimateLine(kUid, kRecords[1], line, sizeof(line)) == 85);
  CHECK_TEXT(line, "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}\n");
  CHECK(writeEstimateLine(kUid, kRecords[2], line, sizeof(line)) == 78);
  CHECK(writeEstimateLine(kUid, estimateOf(1796792400UL, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 12, 1), line,
                          sizeof(line)) == 74);
  // The widest line that is read, with ids of 19, 20 and 47 characters: each figure at the most its
  // field holds, but the Voc at VOLTS_MAX, two digits shorter than the widest line written.
  const size_t kLengths[] = {19, 20, 47};
  const size_t kBytes[] = {98, 99, 126};
  for (size_t k = 0; k < 3; ++k) {
    char id[CLIENT_ID_MAX + 1];
    clientIdOf(kLengths[k], 1, id);
    CHECK(writeEstimateLine(id, kRecords[5], line, sizeof(line)) == kBytes[k]);
    char uid[CLIENT_ID_MAX + 1];
    Estimate back = noEstimate();
    CHECK(readEstimateLine(line, uid, sizeof(uid), &back));
    CHECK_TEXT(uid, id);
  }
  // Nothing to write: a record without a day, an id that cannot go into a line as it is, no room.
  CHECK(writeEstimateLine(kUid, noEstimate(), line, sizeof(line)) == 0);
  CHECK(writeEstimateLine(kUid, estimateOf(1000, 5, 0, 0, 0, 0, 0, 0, 0), line, sizeof(line)) == 0);
  CHECK(writeEstimateLine("dev:86 0001", kRecords[1], line, sizeof(line)) == 0);
  CHECK(writeEstimateLine("dev:86\"0001", kRecords[1], line, sizeof(line)) == 0);
  CHECK(writeEstimateLine("", kRecords[1], line, sizeof(line)) == 0);
  CHECK(writeEstimateLine(nullptr, kRecords[1], line, sizeof(line)) == 0);
  CHECK(writeEstimateLine(kUid, kRecords[1], nullptr, 0) == 0);
  char longest[CLIENT_ID_MAX + 2];
  clientIdOf(CLIENT_ID_MAX + 1, 1, longest);
  CHECK(writeEstimateLine(longest, kRecords[1], line, sizeof(line)) == 0);
  CHECK(writeEstimateLine(kUid, kRecords[1], line, unseen(85)) == 0);
  // Which ids go into a line as they are.
  CHECK(plainClientId("dev:860000000000001") && plainClientId("dev:a_B-1.2") && plainClientId("7"));
  CHECK(!plainClientId(nullptr) && !plainClientId("") && !plainClientId("dev: 1") && !plainClientId("dev:\"1"));
  CHECK(!plainClientId("dev:\\1") && !plainClientId("dev:1/2") && !plainClientId("dev:\xc3\xa9") &&
        !plainClientId("dev:1\n"));
  CHECK(plainClientId(kLongestId) && !plainClientId(longest));
}

// A line that is not one is refused whole, with the id and the record as they were, and not for
// lack of memory. A good line is refused only for lack of memory when there is none.
static void testEstimateLineRejects() {
  const char *const kGood =
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}\n";
  const char *const kBad[] = {
      "{\"c\":\"dev:860000000000001\",\"e\":[0,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1600000000,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[4000000000,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400.5,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[\"1796792400\",1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,101,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,-1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1.5,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,256,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,-1,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,true,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,13],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,48],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12.0],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[65536,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,65536,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,256,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,256,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,256,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,256,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,65536,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,65536]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,2001,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,2001]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[-1,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,-1,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,1.5,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,20.6]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,null]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,\"209\",206]}",
      "{\"c\":\"\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:80000000000000000000000000000000000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,"
      "209,206]}",
      "{\"c\":\"dev:86000 000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:86000\\\"000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\\u0000x y\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\\u0000\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":860000000000001,\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":null,\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0],\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209]}",
      "{\"c\":\"dev:860000000000001\",\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12]}",
      "{\"c\":\"dev:860000000000001\",\"e\":{\"0\":1796792400},\"p\":[521,498,14,9,22,30,209,206]}",
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":\"521,498,14,9,22,30,209,206\"}",
      "[\"dev:860000000000001\",[1796792400,1,0,12],[521,498,14,9,22,30,209,206]]",
      "\"dev:860000000000001\"",
      "5",
      "null",
      "{",
      "",
      "not a line of this file",
      "{\"v\":1,\"t\":1796792700}",
  };
  for (const char *bad : kBad) {
    char uid[CLIENT_ID_MAX + 1] = "as it was";
    Estimate out;
    memset(&out, 0x5A, sizeof(out));
    Estimate marker;
    memset(&marker, 0x5A, sizeof(marker));
    bool noMemory = true;
    const bool taken = readEstimateLine(bad, uid, sizeof(uid), &out, &noMemory);
    CHECK(!taken && !noMemory);
    CHECK_TEXT(uid, "as it was");
    CHECK(sameEstimate(out, marker));
    if (taken) {
      printf("  (taken: %s)\n", bad);
    }
  }
  {
    bool noMemory = true;
    Estimate out = noEstimate();
    char uid[CLIENT_ID_MAX + 1];
    CHECK(!readEstimateLine(nullptr, uid, sizeof(uid), &out, &noMemory) && !noMemory);
  }
  // The good line, and its id in a buffer just large enough, and one byte short.
  {
    char uid[CLIENT_ID_MAX + 1];
    Estimate out = noEstimate();
    CHECK(readEstimateLine(kGood, uid, sizeof(uid), &out));
    CHECK(sameEstimate(out, estimateOf(1796792400UL, 521, 498, 14, 9, 22, 30, 209, 206, 1, 0, 12, 0)));
    char fits[20] = "";
    CHECK(readEstimateLine(kGood, fits, sizeof(fits), &out));
    CHECK_TEXT(fits, "dev:860000000000001");
    char shorter[19] = "as it was";
    bool noMemory = true;
    CHECK(!readEstimateLine(kGood, shorter, sizeof(shorter), &out, &noMemory) && !noMemory);
    CHECK_TEXT(shorter, "as it was");
  }
  // The highest figures a line may hold: a power of 65535 tenths, and a Voc of VOLTS_MAX (200.0 V),
  // the highest panel voltage that a day of the file of panel days may hold (readClient()).
  {
    char uid[CLIENT_ID_MAX + 1];
    Estimate out = noEstimate();
    CHECK(readEstimateLine("{\"c\":\"dev:1\",\"e\":[1796792400,1,0,12],\"p\":[65535,65535,14,9,22,30,2000,2000]}",
                           uid, sizeof(uid), &out));
    CHECK(sameEstimate(out, estimateOf(1796792400UL, 65535, 65535, 14, 9, 22, 30, 2000, 2000, 1, 0, 12, 0)));
  }
  // Without memory: refused, and noMemory says so, with the id and the record as they were, until
  // there is memory enough.
  Estimate marker;
  memset(&marker, 0x5A, sizeof(marker));
  long enough = -1;
  for (long works = 0; works < 40 && enough < 0; ++works) {
    char uid[CLIENT_ID_MAX + 1] = "as it was";
    Estimate out = marker;
    bool noMemory = false;
    heapLeft(works);
    const bool taken = readEstimateLine(kGood, uid, sizeof(uid), &out, &noMemory);
    heapLeft(-1);
    if (taken) {
      CHECK(!noMemory);
      CHECK_TEXT(uid, "dev:860000000000001");
      enough = works;
    } else {
      CHECK(noMemory);
      CHECK_TEXT(uid, "as it was");
      CHECK(sameEstimate(out, marker));
    }
  }
  CHECK(enough > 0);
}

// A later version may add keys, and elements at the end of "e" and "p": this one reads the same
// record from such a line, and writes back only what it knows.
static void testEstimateLineOpenForLaterKeys() {
  const char *const kPlain =
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}\n";
  const char *const kLater[] = {
      "{\"c\":\"dev:860000000000001\",\"s\":[1,2],\"e\":[1796792400,1,0,12,7,8,9,10,11],\"b\":[[1]],"
      "\"p\":[521,498,14,9,22,30,209,206,1,2],\"zz\":0}\n",
      "{\"zz\":{\"a\":[1,2,3]},\"p\":[521,498,14,9,22,30,209,206,-1,1.5,\"x\",null,[],{}],"
      "\"e\":[1796792400,1,0,12,\"later\",-7,2.5],\"c\":\"dev:860000000000001\"}\n",
  };
  char uid[CLIENT_ID_MAX + 1];
  Estimate plain = noEstimate();
  CHECK(readEstimateLine(kPlain, uid, sizeof(uid), &plain));
  CHECK(sameEstimate(plain, estimateOf(1796792400UL, 521, 498, 14, 9, 22, 30, 209, 206, 1, 0, 12, 0)));
  for (const char *later : kLater) {
    Estimate read = noEstimate();
    char id[CLIENT_ID_MAX + 1] = "";
    bool noMemory = true;
    CHECK(readEstimateLine(later, id, sizeof(id), &read, &noMemory) && !noMemory);
    CHECK(sameEstimate(read, plain));
    CHECK_TEXT(id, "dev:860000000000001");
    char back[ESTIMATE_LINE_MAX + 1] = "";
    CHECK(writeEstimateLine(id, read, back, sizeof(back)) > 0);
    CHECK_TEXT(back, kPlain);
  }
  // Bits of `entered` that a later version may use: read, and not written back.
  const char *const kMoreBits =
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,255,12],\"p\":[521,498,14,9,22,30,209,206]}\n";
  Estimate bits = noEstimate();
  CHECK(readEstimateLine(kMoreBits, uid, sizeof(uid), &bits));
  CHECK(bits.entered == (ENTERED_WATTS | ENTERED_VOC));
  char back[ESTIMATE_LINE_MAX + 1] = "";
  CHECK(writeEstimateLine(uid, bits, back, sizeof(back)) > 0);
  CHECK_TEXT(back,
             "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,3,12],\"p\":[521,498,14,9,22,30,209,206]}\n");
}

struct EstimatesRead {
  unsigned refused;
  bool whole;
  uint32_t savedAt;
  unsigned taken;
  char uid[4][CLIENT_ID_MAX + 1];
  Estimate est[4];
};

// The text as a file of estimates, read with a buffer of `bufSize`, as readWhole() reads one of
// panel days: `during(fp, n)` is called before the first read (n is 0) and after each line taken
// (n is their number so far), with a stream that has no buffer of its own. `wholeBefore` is what
// the answer holds before the read, and savedAt holds 77, neither of which may show in it.
template <typename During>
static EstimatesRead readEstimatesText(const char *text, size_t bufSize, During during, bool wholeBefore = false) {
  EstimatesRead result;
  memset(&result, 0, sizeof(result));
  result.refused = 9999;
  result.whole = wholeBefore;
  result.savedAt = 77;
  FILE *fp = tmpfile();
  CHECK(fp != nullptr);
  if (fp == nullptr) {
    return result;
  }
  setvbuf(fp, nullptr, _IONBF, 0);
  fputs(text, fp);
  rewind(fp);
  during(fp, 0);
  char buf[ESTIMATE_LINE_MAX + 1];
  CHECK(bufSize <= sizeof(buf));
  result.refused = readEstimateLines(
      fp, buf, bufSize,
      [&result, fp, &during](const char *uid, const Estimate &est) {
        if (result.taken < 4) {
          strcpy(result.uid[result.taken], uid);
          result.est[result.taken] = est;
        }
        ++result.taken;
        during(fp, (int)result.taken);
      },
      &result.savedAt, &result.whole);
  fclose(fp);
  return result;
}

// A line for client `dev:860000000000004` with a key "zz" whose text makes the line `length`
// characters long, its newline included.
static void paddedLine(size_t length, char *out) {
  const char *const kStart =
      "{\"c\":\"dev:860000000000004\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206],\"zz\":\"";
  const size_t start = strlen(kStart);
  memcpy(out, kStart, start);
  memset(out + start, 'x', length - start - 3U);
  memcpy(out + length - 3U, "\"}\n", 4);
}

// The file read back: the head gives the time of the save and says that the lines are of this
// version, and each line after it that is one is taken.
static void testEstimateLines() {
  const char *const kHead = "{\"v\":1,\"t\":1796792700}\n";
  const char *const kLine1 =
      "{\"c\":\"dev:860000000000001\",\"e\":[1796792400,1,0,12],\"p\":[521,498,14,9,22,30,209,206]}\n";
  const char *const kLine2 =
      "{\"c\":\"dev:860000000000002\",\"e\":[1796788800,0,1,24],\"p\":[0,0,0,0,3,1,212,205]}\n";
  const char *const kLine3 = "{\"c\":\"dev:860000000000003\",\"e\":[1796700000,2,2,0],\"p\":[300,0,1,0,0,0,0,0]}\n";
  const auto nothing = [](FILE *, int) {};
  char text[4096];
  const size_t room = ESTIMATE_LINE_MAX + 1;

  // A head and three lines.
  CHECK(snprintf(text, sizeof(text), "%s%s%s%s", kHead, kLine1, kLine2, kLine3) > 0);
  EstimatesRead read = readEstimatesText(text, room, nothing);
  CHECK(read.whole && read.refused == 0 && read.taken == 3 && read.savedAt == 1796792700UL);
  CHECK_TEXT(read.uid[0], "dev:860000000000001");
  CHECK_TEXT(read.uid[2], "dev:860000000000003");
  CHECK(sameEstimate(read.est[0], estimateOf(1796792400UL, 521, 498, 14, 9, 22, 30, 209, 206, 1, 0, 12, 0)));
  CHECK(sameEstimate(read.est[1], estimateOf(1796788800UL, 0, 0, 0, 0, 3, 1, 212, 205, 0, ENTERED_WATTS, 24, 0)));
  CHECK(sameEstimate(read.est[2], estimateOf(1796700000UL, 300, 0, 1, 0, 0, 0, 0, 0, 2, ENTERED_VOC, 0, 0)));
  // A head of version 2, or of a version that is not a whole number: no line is taken, and each
  // line counts, the head too.
  const char *const kOtherHeads[] = {"{\"v\":2,\"t\":1796792700}\n", "{\"v\":1.5,\"t\":1796792700}\n",
                                     "{\"v\":\"1\",\"t\":1796792700}\n", "{\"t\":1796792700}\n", "[1,1796792700]\n"};
  for (const char *head : kOtherHeads) {
    CHECK(snprintf(text, sizeof(text), "%s%s%s%s", head, kLine1, kLine2, kLine3) > 0);
    read = readEstimatesText(text, room, nothing);
    CHECK(read.whole && read.refused == 4 && read.taken == 0 && read.savedAt == 0);
  }
  // No head: the first line is taken for one, and is not.
  CHECK(snprintf(text, sizeof(text), "%s%s%s", kLine1, kLine2, kLine3) > 0);
  read = readEstimatesText(text, room, nothing);
  CHECK(read.whole && read.refused == 3 && read.taken == 0 && read.savedAt == 0);
  // A head with keys of a later version, and a time that is none or is not one: the lines are
  // taken.
  const char *const kTimes[] = {"{\"v\":1,\"t\":1796792700,\"zz\":[1]}\n", "{\"v\":1}\n", "{\"v\":1,\"t\":0}\n",
                                "{\"v\":1,\"t\":1000}\n", "{\"v\":1,\"t\":4000000000}\n", "{\"v\":1,\"t\":-5}\n",
                                "{\"v\":1,\"t\":1796792700.5}\n", "{\"v\":1,\"t\":\"1796792700\"}\n"};
  for (size_t k = 0; k < sizeof(kTimes) / sizeof(kTimes[0]); ++k) {
    CHECK(snprintf(text, sizeof(text), "%s%s%s%s", kTimes[k], kLine1, kLine2, kLine3) > 0);
    read = readEstimatesText(text, room, nothing);
    CHECK(read.whole && read.refused == 0 && read.taken == 3 && read.savedAt == (k == 0 ? 1796792700UL : 0UL));
  }
  // An empty file, and one with the head alone.
  read = readEstimatesText("", room, nothing);
  CHECK(read.whole && read.refused == 0 && read.taken == 0 && read.savedAt == 0);
  read = readEstimatesText(kHead, room, nothing);
  CHECK(read.whole && read.refused == 0 && read.taken == 0 && read.savedAt == 1796792700UL);
  // An empty line is not counted; a line that is not one is, and the lines around it are taken.
  CHECK(snprintf(text, sizeof(text), "%s\n%s\nnot a line of this file\n%s\n%s", kHead, kLine1, kLine2, kLine3) > 0);
  read = readEstimatesText(text, room, nothing);
  CHECK(read.whole && read.refused == 1 && read.taken == 3 && read.savedAt == 1796792700UL);
  // A line of ESTIMATE_LINE_MAX characters with its newline is read; one a character longer is
  // passed over whole and counted.
  char at[ESTIMATE_LINE_MAX + 2];
  char over[ESTIMATE_LINE_MAX + 3];
  paddedLine(ESTIMATE_LINE_MAX, at);
  paddedLine(ESTIMATE_LINE_MAX + 1, over);
  CHECK(strlen(at) == ESTIMATE_LINE_MAX && strlen(over) == ESTIMATE_LINE_MAX + 1);
  CHECK(snprintf(text, sizeof(text), "%s%s%s%s%s", kHead, kLine1, at, over, kLine2) > 0);
  read = readEstimatesText(text, room, nothing);
  CHECK(read.whole && read.refused == 1 && read.taken == 3);
  CHECK_TEXT(read.uid[1], "dev:860000000000004");
  CHECK_TEXT(read.uid[2], "dev:860000000000002");
  // An over-long first line is the head, and not one.
  CHECK(snprintf(text, sizeof(text), "%s%s%s", over, kLine1, kLine2) > 0);
  read = readEstimatesText(text, room, nothing);
  CHECK(read.whole && read.refused == 3 && read.taken == 0 && read.savedAt == 0);
  // So a head of this version after it is a line that is not one, and no line after that is taken.
  CHECK(snprintf(text, sizeof(text), "%s%s%s", over, kHead, kLine1) > 0);
  read = readEstimatesText(text, room, nothing);
  CHECK(read.whole && read.refused == 3 && read.taken == 0 && read.savedAt == 0);
  // A last line cut short, as a power cut during a write can leave it: the lines before it are
  // taken.
  CHECK(snprintf(text, sizeof(text), "%s%s%s{\"c\":\"dev:860000000000003\",\"e\":[17967", kHead, kLine1, kLine2) > 0);
  read = readEstimatesText(text, room, nothing);
  CHECK(read.whole && read.refused == 1 && read.taken == 2);

  // The allocations that reading the head and the first line take.
  const unsigned long madeBefore = gHeap.made;
  uint32_t savedAt = 0;
  CHECK(readEstimateHead(kHead, &savedAt) && savedAt == 1796792700UL);
  const long headTakes = (long)(gHeap.made - madeBefore);
  char uid[CLIENT_ID_MAX + 1];
  Estimate est = noEstimate();
  CHECK(readEstimateLine(kLine1, uid, sizeof(uid), &est));
  const long lineTakes = (long)(gHeap.made - madeBefore) - headTakes;
  CHECK(headTakes > 0 && lineTakes > 0);
  // No memory for the second line, and memory again for the third: the lines around it are taken,
  // it is not counted, and the file is not read whole.
  CHECK(snprintf(text, sizeof(text), "%s%s%s%s", kHead, kLine1, kLine2, kLine3) > 0);
  heapLeft(headTakes + lineTakes, 1);
  read = readEstimatesText(text, room, nothing, true);
  heapLeft(-1);
  CHECK(!read.whole && read.refused == 0 && read.taken == 2 && read.savedAt == 1796792700UL);
  CHECK_TEXT(read.uid[1], "dev:860000000000003");
  // No memory for the head: the read stops there, and is not whole.
  for (long works = 0; works < headTakes; ++works) {
    heapLeft(works);
    read = readEstimatesText(text, room, nothing, true);
    heapLeft(-1);
    CHECK(!read.whole && read.refused == 0 && read.taken == 0 && read.savedAt == 0);
  }
  // A read error after the first line: what was read is taken, and the file is not whole.
  read = readEstimatesText(
      text, room,
      [](FILE *fp, int count) {
        if (count == 1) {
          breakReads(fp);
        }
      },
      true);
  CHECK(!read.whole && read.refused == 0 && read.taken == 1 && read.savedAt == 1796792700UL);
  // A buffer that holds nothing reads nothing, which is not a file read whole.
  read = readEstimatesText(text, 1, nothing, true);
  CHECK(!read.whole && read.refused == 0 && read.taken == 0 && read.savedAt == 0);

  // The head by itself.
  bool noMemory = true;
  savedAt = 5;
  CHECK(!readEstimateHead("{\"v\":2,\"t\":1796792700}", &savedAt, &noMemory) && !noMemory && savedAt == 5);
  CHECK(!readEstimateHead(nullptr, &savedAt, &noMemory) && !noMemory && savedAt == 5);
  CHECK(!readEstimateHead("", &savedAt, &noMemory) && !noMemory && savedAt == 5);
  heapLeft(0);
  CHECK(!readEstimateHead(kHead, &savedAt, &noMemory) && noMemory && savedAt == 5);
  heapLeft(-1);
  // Written and read back.
  char head[ESTIMATE_HEAD_MAX + 1] = "";
  CHECK(writeEstimateHead(1796792700UL, head, sizeof(head)) == strlen(kHead));
  CHECK_TEXT(head, kHead);
  CHECK(readEstimateHead(head, &savedAt, &noMemory) && !noMemory && savedAt == 1796792700UL);
  CHECK(writeEstimateHead(0, head, sizeof(head)) == 14);
  CHECK(readEstimateHead(head, &savedAt) && savedAt == 0);
}

// ---------------------------------------------------------------------------------------------
// The merge of a restored record, and the saves
// ---------------------------------------------------------------------------------------------

// A record read from a restored file (`kept`) taken into RAM's record of the same client (`held`),
// in the nine cases of the build's lead decisions, and figures that no counted day gave.
static void testEstimateMerge() {
  const uint32_t h13a = dayEnd(4);       // 2026-12-08, half-year 13
  const uint32_t h13b = dayEnd(5);       // 2026-12-09, half-year 13
  const uint32_t h14 = 1800000000UL;     // 2027-01-15, half-year 14
  const uint32_t h15 = 1820000000UL;     // 2027-09-03, half-year 15
  const uint32_t h16 = 1835000000UL;     // 2028-02-24, half-year 16
  CHECK(halfOf(h13a) == 13 && halfOf(h13b) == 13 && halfOf(h14) == 14 && halfOf(h15) == 15 && halfOf(h16) == 16);
  {
    // 1. Nothing in RAM: the file's record whole, but for `known`.
    Estimate held = estimateOf(0, 0, 0, 0, 0, 0, 0, 0, 0, 2, ENTERED_WATTS, 24, 1);
    const Estimate kept = estimateOf(h13a, 500, 400, 3, 2, 4, 5, 200, 190, 1, 0, 12, 0);
    CHECK(mergeEstimate(&held, kept));
    CHECK(sameEstimate(held, estimateOf(h13a, 500, 400, 3, 2, 4, 5, 200, 190, 1, 0, 12, 1)));
    Estimate unknown = noEstimate();
    CHECK(mergeEstimate(&unknown, kept));
    CHECK(sameEstimate(unknown, kept));
  }
  {
    // 2. The same half-year and count: the larger of each figure and count of days, lastEnd the
    // later, `entered` and the volts RAM's. Once more: nothing changes (no sums).
    Estimate held = estimateOf(h13a, 500, 300, 2, 6, 9, 1, 180, 210, 1, ENTERED_WATTS, 12, 1);
    const Estimate kept = estimateOf(h13b, 400, 450, 5, 3, 4, 7, 200, 190, 1, ENTERED_VOC, 24, 0);
    CHECK(mergeEstimate(&held, kept));
    const Estimate merged = estimateOf(h13b, 500, 450, 5, 6, 9, 7, 200, 210, 1, ENTERED_WATTS, 12, 1);
    CHECK(sameEstimate(held, merged));
    CHECK(!mergeEstimate(&held, kept));
    CHECK(sameEstimate(held, merged));
    // RAM the later: lastEnd stays RAM's.
    Estimate later = estimateOf(h13b, 400, 450, 5, 3, 4, 7, 200, 190, 1, 0, 12, 1);
    CHECK(mergeEstimate(&later, estimateOf(h13a, 500, 300, 2, 6, 9, 1, 180, 210, 1, 0, 12, 0)));
    CHECK(sameEstimate(later, estimateOf(h13b, 500, 450, 5, 6, 9, 7, 200, 210, 1, 0, 12, 1)));
    // A record merged with itself: nothing changes.
    Estimate same = merged;
    CHECK(!mergeEstimate(&same, merged));
    CHECK(sameEstimate(same, merged));
  }
  {
    // 3. RAM a half-year ahead: the file's [0] goes into RAM's [1], and its [1], two half-years
    // back, adds nothing.
    Estimate held = estimateOf(h14, 100, 300, 1, 2, 1, 2, 100, 150, 1, 0, 12, 1);
    CHECK(mergeEstimate(&held, estimateOf(h13b, 400, 999, 5, 99, 6, 99, 200, 999, 1, 0, 12, 0)));
    CHECK(sameEstimate(held, estimateOf(h14, 100, 400, 1, 5, 1, 6, 100, 200, 1, 0, 12, 1)));
  }
  {
    // 4. The file a half-year ahead: RAM's [0] goes into [1] beside the file's [1], [0] is the
    // file's, and so is lastEnd.
    Estimate held = estimateOf(h13b, 400, 999, 5, 99, 6, 99, 200, 999, 1, 0, 12, 1);
    CHECK(mergeEstimate(&held, estimateOf(h14, 100, 300, 1, 2, 1, 2, 100, 150, 1, 0, 12, 0)));
    CHECK(sameEstimate(held, estimateOf(h14, 100, 400, 1, 5, 1, 6, 100, 200, 1, 0, 12, 1)));
  }
  {
    // 5. Two half-years apart or more: the older record adds nothing, and lastEnd is the later.
    const Estimate newer = estimateOf(h15, 100, 300, 1, 2, 1, 2, 100, 150, 1, 0, 12, 1);
    Estimate held = newer;
    CHECK(!mergeEstimate(&held, estimateOf(h13b, 400, 999, 5, 99, 6, 99, 200, 999, 1, 0, 12, 0)));
    CHECK(sameEstimate(held, newer));
    held = estimateOf(h13b, 400, 999, 5, 99, 6, 99, 200, 999, 1, ENTERED_VOC, 24, 1);
    CHECK(mergeEstimate(&held, estimateOf(h15, 100, 300, 1, 2, 1, 2, 100, 150, 1, 0, 12, 0)));
    CHECK(sameEstimate(held, estimateOf(h15, 100, 300, 1, 2, 1, 2, 100, 150, 1, ENTERED_VOC, 24, 1)));
    held = estimateOf(h13b, 400, 999, 5, 99, 6, 99, 200, 999, 1, 0, 12, 1);
    CHECK(mergeEstimate(&held, estimateOf(h16, 100, 300, 1, 2, 1, 2, 100, 150, 1, 0, 12, 0)));
    CHECK(sameEstimate(held, estimateOf(h16, 100, 300, 1, 2, 1, 2, 100, 150, 1, 0, 12, 1)));
  }
  {
    // 6. Counts of panels entered on both that differ: the newer whole, the file's when it is newer
    // (`known` as it was), RAM's at the same lastEnd or a later one.
    Estimate held = estimateOf(h13a, 500, 300, 2, 6, 9, 1, 180, 210, 1, ENTERED_WATTS, 12, 1);
    const Estimate kept = estimateOf(h13b, 400, 450, 5, 3, 4, 7, 200, 190, 2, ENTERED_VOC, 24, 0);
    CHECK(mergeEstimate(&held, kept));
    CHECK(sameEstimate(held, estimateOf(h13b, 400, 450, 5, 3, 4, 7, 200, 190, 2, ENTERED_VOC, 24, 1)));
    const Estimate newer = estimateOf(h13b, 500, 300, 2, 6, 9, 1, 180, 210, 1, 0, 12, 1);
    held = newer;
    CHECK(!mergeEstimate(&held, estimateOf(h13a, 400, 450, 5, 3, 4, 7, 200, 190, 2, 0, 12, 0)));
    CHECK(sameEstimate(held, newer));
    CHECK(!mergeEstimate(&held, estimateOf(h13b, 400, 450, 5, 3, 4, 7, 200, 190, 2, 0, 12, 0)));
    CHECK(sameEstimate(held, newer));
  }
  {
    // 7. A count of none entered on one side: the same panels, and the count the one entered,
    // RAM's where RAM has one.
    Estimate held = estimateOf(h13a, 500, 0, 2, 0, 0, 0, 0, 0, 0, 0, 12, 1);
    CHECK(mergeEstimate(&held, estimateOf(h13b, 400, 0, 5, 0, 0, 0, 0, 0, 3, 0, 12, 0)));
    CHECK(sameEstimate(held, estimateOf(h13b, 500, 0, 5, 0, 0, 0, 0, 0, 3, 0, 12, 1)));
    Estimate own = estimateOf(h13a, 500, 0, 2, 0, 0, 0, 0, 0, 4, 0, 12, 1);
    CHECK(mergeEstimate(&own, estimateOf(h13b, 400, 0, 5, 0, 0, 0, 0, 0, 0, 0, 12, 0)));
    CHECK(sameEstimate(own, estimateOf(h13b, 500, 0, 5, 0, 0, 0, 0, 0, 4, 0, 12, 1)));
  }
  {
    // 8. A record from the file whose lastEnd is not a time: nothing, and false.
    const Estimate before = estimateOf(h13a, 500, 0, 2, 0, 0, 0, 0, 0, 0, 0, 12, 1);
    const uint32_t kNotTimes[] = {0, 1000, 1600000000UL, 4000000000UL};
    for (uint32_t end : kNotTimes) {
      Estimate held = before;
      CHECK(!mergeEstimate(&held, estimateOf(end, 900, 0, 9, 0, 0, 0, 0, 0, 0, 0, 12, 0)));
      CHECK(sameEstimate(held, before));
      Estimate empty = noEstimate();
      CHECK(!mergeEstimate(&empty, estimateOf(end, 900, 0, 9, 0, 0, 0, 0, 0, 0, 0, 12, 0)));
      CHECK(sameEstimate(empty, noEstimate()));
    }
  }
  {
    // 9. A server put in another's place: in RAM 2 harvest days and 1 fill day of this half-year,
    // in the file 5 and 30 over two half-years, with an earlier lastEnd in this half-year. After
    // the merge the power is shown, which it was not.
    Estimate held = estimateOf(h13b, 480, 0, 2, 0, 1, 0, 205, 0, 1, 0, 12, 1);
    char text[128];
    peText(held, text, sizeof(text));
    CHECK_TEXT(text, "{\"wp\":\"n\",\"wo\":\"n\"}");
    CHECK(mergeEstimate(&held, estimateOf(h13a, 500, 520, 3, 2, 10, 20, 200, 210, 1, 0, 12, 0)));
    CHECK(sameEstimate(held, estimateOf(h13b, 500, 520, 3, 2, 10, 20, 205, 210, 1, 0, 12, 1)));
    peText(held, text, sizeof(text));
    CHECK_TEXT(text, "{\"p\":[520,39,5],\"o\":[210,30]}");
  }
  {
    // 10. Figures that a day raised and did not count (a day close after the one before it,
    // foldPanel()): the file's half-years hold a power and a Voc with no day counted. Each
    // half-year takes the higher figure whatever the days, and the larger count of days.
    Estimate held = estimateOf(h13b, 400, 300, 1, 2, 1, 2, 200, 190, 1, 0, 12, 1);
    CHECK(mergeEstimate(&held, estimateOf(h13a, 500, 350, 0, 0, 0, 0, 210, 195, 1, 0, 12, 0)));
    CHECK(sameEstimate(held, estimateOf(h13b, 500, 350, 1, 2, 1, 2, 210, 195, 1, 0, 12, 1)));
  }
}

// The file is saved at most once a day by the time in its head, and at once when it has none or
// one later than now (the clock was set back); never while the clock is not set.
static void testEstimateSaveDue() {
  const uint32_t at = 1796792700UL;
  CHECK(estimateSaveDue(0, (double)at));
  CHECK(!estimateSaveDue(at, (double)at));
  CHECK(!estimateSaveDue(at, (double)at + 86399.0));
  CHECK(estimateSaveDue(at, (double)at + 86400.0));
  CHECK(estimateSaveDue(at, (double)at + 400000.0));
  CHECK(estimateSaveDue(at + 1U, (double)at));
  CHECK(!estimateSaveDue(0, 0.0));
  CHECK(!estimateSaveDue(0, 1000.0));
  CHECK(!estimateSaveDue(at, 1.6e9));
  CHECK(!estimateSaveDue(at, 4.0e9));
  CHECK(!estimateSaveDue(at - 100000U, 1000.0));
}

// The file at its widest by its format: 20 clients (the server's MAX_CLIENT_METADATA) at every
// field's most. With ids of 19 characters, as a Notecard's are, it has 2,023 bytes, and with ids
// as long as the server holds (CLIENT_ID_MAX) 2,583: a restore takes a file of up to 24,576 bytes
// (the server sketch's FTP_MAX_FILE_BYTES), as large as a backup uploads. (The restore's own
// buffer used to take 2,046 bytes, less than the file has with ids of 21 characters.) The server's
// own lines are 2 bytes shorter at their widest, as it holds no Voc over VOLTS_MAX (a line with
// one is not read, readEstimateLine()), so the bound is on the safe side.
static void testEstimateFileBound() {
  const size_t kRestoreTakes = 24576;
  const size_t kRestoreTook = 2046;
  const Estimate widest = estimateOf(3999999999UL, 65535, 65535, 255, 255, 255, 255, 65535, 65535, PANELS_MAX,
                                     ENTERED_WATTS | ENTERED_VOC, 24, 1);
  const size_t kLengths[] = {19, 20, 21};
  const size_t kFile[] = {2023, 2043, 2063};
  for (size_t k = 0; k < 3; ++k) {
    char text[4096] = "";
    size_t length = writeEstimateHead(3999999999UL, text, sizeof(text));
    for (unsigned c = 1; c <= 20; ++c) {
      char uid[CLIENT_ID_MAX + 1];
      clientIdOf(kLengths[k], c, uid);
      length += writeEstimateLine(uid, widest, text + length, sizeof(text) - length);
    }
    CHECK(length == kFile[k] && strlen(text) == length);
    CHECK(length <= kRestoreTakes);
    CHECK((length <= kRestoreTook) == (kLengths[k] <= 20));
    CHECK(ESTIMATE_HEAD_MAX + 20U * (ESTIMATE_LINE_FIXED + kLengths[k]) == kFile[k]);
  }
  CHECK(ESTIMATE_HEAD_MAX + 20U * (ESTIMATE_LINE_FIXED + CLIENT_ID_MAX) == 2583U);
  CHECK(ESTIMATE_HEAD_MAX + 20U * (ESTIMATE_LINE_FIXED + CLIENT_ID_MAX) <= kRestoreTakes);
}

// ---------------------------------------------------------------------------------------------
// What the server tells of a panel does not change with an estimate beside it (E2)
// ---------------------------------------------------------------------------------------------

// What the server tells of a panel and keeps of it, in words and lines: all it can say of it, the
// text of its status, its alerts (one for each verdict, and the dropping out), the site page's
// JSON and the panel's line in the file of panel days.
struct ToldOf {
  char verdicts[VERDICTS_TEXT_MAX];
  char attention[ATTENTION_TEXT_MAX];
  char drop[DROP_ALERT_TEXT_MAX];
  char alerts[7][VERDICT_ALERT_TEXT_MAX];
  char status[2048];
  char line[CLIENT_LINE_MAX + 1];
  bool attentionSaid;
  bool statusWritten;
  size_t lineLength;
};

static void toldOf(const ClientPanel &panel, ToldOf *out) {
  memset(out, 0, sizeof(*out));
  describeVerdicts(panel, VERDICT_ALL, -360, out->verdicts, sizeof(out->verdicts));
  out->attentionSaid = describeAttention(panel, out->attention, sizeof(out->attention), -360);
  describeDropAlert(panel, "Silas", out->drop, sizeof(out->drop));
  for (uint8_t k = 0; k < 7; ++k) {
    describeVerdictAlert(panel, (uint8_t)(1U << k), "Silas", -360, out->alerts[k], sizeof(out->alerts[k]));
  }
  JsonDocument doc;
  out->statusWritten = writeStatus(panel, doc.to<JsonObject>(), -360);
  serializeJson(doc, out->status, sizeof(out->status));
  out->lineLength = writeClientLine("dev:860000000000001", panel, out->line, sizeof(out->line));
}

// What differs between two tellings, by its name; null when nothing does.
static const char *toldDiffers(const ToldOf &a, const ToldOf &b) {
  if (strcmp(a.verdicts, b.verdicts) != 0) return "describeVerdicts()";
  if (a.attentionSaid != b.attentionSaid || strcmp(a.attention, b.attention) != 0) return "describeAttention()";
  if (strcmp(a.drop, b.drop) != 0) return "describeDropAlert()";
  for (int k = 0; k < 7; ++k) {
    if (strcmp(a.alerts[k], b.alerts[k]) != 0) return "describeVerdictAlert()";
  }
  if (a.statusWritten != b.statusWritten || strcmp(a.status, b.status) != 0) return "writeStatus()";
  if (a.lineLength != b.lineLength || strcmp(a.line, b.line) != 0) return "writeClientLine()";
  return nullptr;
}

// The walks read a client's settings for its estimate through walkInputsOf(), which counts its
// calls: testEstimatesTellNothing() holds that the walks without estimates make none. After it
// neither estimateInputsOf() nor inputsText() compiles, to the end of this file, so that no walk
// reads them in another way. Nor, to the end of walkWithoutEstimates(), does any other name of the
// header's estimates but the settings' type (EstimateInputs) and the constants: not the record's
// type (Estimate), nor any function, whether it takes a record or not; nor any helper of this file
// that makes, holds, shows or writes a record or calls such a function. So walkConfig(),
// walkEstimateDays() and the walks without estimates (WalkAlone, walkWithoutEstimates()) call no
// estimate function but walkInputsOf(), and hold no record of an estimate: none can be made,
// handed to them or named there without one of those names. The panel's functions that they call
// come before the estimates in the header, and call none of them.
static unsigned long gWalkInputsRead = 0;
static EstimateInputs walkInputsOf(JsonVariantConst config) {
  ++gWalkInputsRead;
  return estimateInputsOf(config);
}
#define estimateInputsOf walks_read_the_settings_only_through_walkInputsOf
#define inputsText walks_read_the_settings_only_through_walkInputsOf
// To the end of walkWithoutEstimates(): the header's record and functions, then this file's ones.
#define Estimate no_estimate_code_in_the_walks_without_estimates
#define halfOf no_estimate_code_in_the_walks_without_estimates
#define bestReadTenths no_estimate_code_in_the_walks_without_estimates
#define estimateKindsOf no_estimate_code_in_the_walks_without_estimates
#define estimateKinds no_estimate_code_in_the_walks_without_estimates
#define rollHalves no_estimate_code_in_the_walks_without_estimates
#define foldPanel no_estimate_code_in_the_walks_without_estimates
#define estimateOtherPanels no_estimate_code_in_the_walks_without_estimates
#define noteEstimateInputs no_estimate_code_in_the_walks_without_estimates
#define estimateSays no_estimate_code_in_the_walks_without_estimates
#define estimateAmpsTenths no_estimate_code_in_the_walks_without_estimates
#define writeEstimateStatus no_estimate_code_in_the_walks_without_estimates
#define plainClientId no_estimate_code_in_the_walks_without_estimates
#define writeEstimateHead no_estimate_code_in_the_walks_without_estimates
#define readEstimateHead no_estimate_code_in_the_walks_without_estimates
#define writeEstimateLine no_estimate_code_in_the_walks_without_estimates
#define readEstimateLine no_estimate_code_in_the_walks_without_estimates
#define readEstimateLines no_estimate_code_in_the_walks_without_estimates
#define mergeEstimate no_estimate_code_in_the_walks_without_estimates
#define estimateSaveDue no_estimate_code_in_the_walks_without_estimates
#define estimateOf no_estimate_code_in_the_walks_without_estimates
#define noEstimate no_estimate_code_in_the_walks_without_estimates
#define sameEstimate no_estimate_code_in_the_walks_without_estimates
#define peText no_estimate_code_in_the_walks_without_estimates
#define lineText no_estimate_code_in_the_walks_without_estimates
#define kindCounts no_estimate_code_in_the_walks_without_estimates
#define EstimatesRead no_estimate_code_in_the_walks_without_estimates
#define readEstimatesText no_estimate_code_in_the_walks_without_estimates

// Whether `in` is all 0, as the walks without estimates are given it.
static bool noInputs(const EstimateInputs &in) {
  EstimateInputs none;
  memset(&none, 0, sizeof(none));
  return memcmp(&in, &none, sizeof(in)) == 0;
}

// A client's config for the walks: a panel with or without its rated power, its count and its Voc,
// and a battery or none, each at random, as the server keeps it; and what the server reads of it
// for the panel's rules, and for its estimate where the walker keeps one (its flag `kEstimates`).
// A walker without an estimate is given inputs of all 0, read from nothing: walkInputsOf() is not
// called for it. estimateInputsOf() makes no pick, so the walks' days and settings are the same
// either way.
template <bool kEstimates, typename Pick>
static void walkConfig(Pick &pick, Settings *settings, EstimateInputs *inputs) {
  JsonDocument doc;
  doc.to<JsonObject>();
  if (pick(5) != 0) {
    JsonObject panel = doc["solarPanel"].to<JsonObject>();
    static const uint16_t kWatts[] = {0, 20, 70, 70, 140};
    const uint32_t watts = pick(7);
    if (watts < 5) {
      panel["watts"] = kWatts[watts];
    }
    const uint32_t count = pick(6);
    if (count < 4) {
      panel["count"] = count;
    }
    if (pick(3) == 0) {
      panel["voc"] = 21.5;
    }
  }
  if (pick(4) != 0) {
    JsonObject battery = doc["batteryConfig"].to<JsonObject>();
    static const uint8_t kVolts[] = {12, 12, 24, 48};
    battery["nominalVoltage"] = kVolts[pick(4)];
    static const uint16_t kAh[] = {0, 35, 75, 100, 400};
    const uint16_t ah = kAh[pick(5)];
    if (ah > 0) {
      battery["capacityAh"] = ah;
    }
    battery["batteryType"] = 1U + pick(8);
    if (pick(6) == 0) {
      battery["enabled"] = false;
    }
  }
  *settings = readSettings(doc.as<JsonVariantConst>());
  if (kEstimates) {
    *inputs = walkInputsOf(doc.as<JsonVariantConst>());
  } else {
    memset(inputs, 0, sizeof(*inputs));
  }
}

struct EstimateWalkCounts {
  unsigned long days;
  unsigned long folded;     // days on which B's record moved on
  unsigned long power;      // ... after which "pe" gave the power
  unsigned long voc;        // ... the Voc
  unsigned long fillsFirst; // ... the battery filling before the panel's best hours
  unsigned long rolled;     // ... that moved the record to another half-year
  unsigned long cleared;    // ... settings whose count of panels cleared the record
  unsigned long lines;      // ... lines written of it
  unsigned long told;       // days on which the tellings were compared
  unsigned long alone;      // events compared with the walk without estimates
};

// The days of the walks, given in turn to `walker`, which holds one client's panel or panels:
// every simulated fortnight with its rated power, then 10,000 walks of 16 to 40 days by a fixed
// pseudo-random sequence (days at random powers and coverage, reports handled twice, days that
// arrive late, alarms, and the panel's and the battery's settings changed on random days). One
// day in 20 of the walks has the panel at 0, 1.5, 2.9 or 3.0 V at most, so that fill days whose
// polls read no panel voltage (under OPEN_INPUT_V) are folded too (testFillDaysNeedAVoltage()). The
// walker is told of each: start(settings, inputs) for a new client, change(settings, inputs) when
// its settings change, say(at, hours) for an alarm note, and day(mark, darkHours, texts) for a
// day, with `texts` on every 4th day and the last. strip() is its panel's days so far, from which
// the walks take the days that come again. The inputs of an estimate are read only for a walker
// whose `kEstimates` is true (walkConfig()): one without an estimate (WalkAlone) is given inputs
// of all 0, the fortnights' too, and so the walks read no settings for an estimate for it.
template <typename Walker>
static void walkEstimateDays(Walker &walker) {
  // The fortnights, with their rated powers.
  const size_t fortnights = sizeof(kFortnights) / sizeof(kFortnights[0]);
  for (size_t f = 0; f < fortnights; ++f) {
    EstimateInputs inputs;
    memset(&inputs, 0, sizeof(inputs));
    inputs.entered = (Walker::kEstimates && kFortnights[f].labelW > 0) ? ENTERED_WATTS : 0;
    walker.start(labelOnly(kFortnights[f].labelW), inputs);
    for (int i = 0; i < 14; ++i) {
      walker.day(markOfSimDay(kFortnights[f].days[i]), 0, i % 4 == 3 || i == 13);
    }
  }
  // The walks.
  const uint32_t kWalks = 10000;
  for (uint32_t walk = 0; walk < kWalks; ++walk) {
    uint32_t x = walk * 2654435761UL + 77U;
    const auto pick = [&x](uint32_t n) -> uint32_t {
      x = x * 1664525UL + 1013904223UL;
      return (x >> 10) % n;
    };
    Settings settings;
    EstimateInputs inputs;
    walkConfig<Walker::kEstimates>(pick, &settings, &inputs);
    walker.start(settings, inputs);
    const unsigned length = 16U + pick(25);
    uint32_t newest = 1735689600UL + pick(730) * kDaySec;  // in 2025 and 2026
    newest += pick(86400);
    for (unsigned day = 0; day < length; ++day) {
      if (pick(10) == 0) {
        walkConfig<Walker::kEstimates>(pick, &settings, &inputs);
        walker.change(settings, inputs);
      }
      const Strip &strip = walker.strip();
      const uint32_t kind = pick(12);
      uint32_t end = newest;
      if (kind == 0 && strip.size() > 0) {
        end = strip.at((uint8_t)pick(strip.size())).end;  // a day again, with other figures
      } else if (kind == 1 && strip.size() > 0) {
        end = newest - 1U - pick(15U * kDaySec);  // late
      } else {
        newest += (16U + pick(15)) * kHourSec;
        newest += pick(3600);
        end = newest;
      }
      if (pick(16) == 0) {
        // An alarm note between the reports.
        const uint32_t at = newest + pick(20U * kHourSec);
        const uint16_t hours = pick(2) == 0 ? (uint16_t)0 : (uint16_t)(1U + pick(40));
        walker.say(at, hours);
      }
      DayMark m = walkDay(end, pick);
      if (m.maxVTenths < 154) {
        // Of walkDay()'s 150 to 229 tenths, the lowest four, with no other pick made.
        static const uint16_t kLow[] = {0, 15, 29, 30};
        m.maxVTenths = kLow[m.maxVTenths - 150];
      }
      const uint16_t dark = pick(8) == 0 ? (uint16_t)(1U + pick(40)) : (uint16_t)0;
      walker.day(m, dark, day % 4 == 3 || day + 1 == length);
    }
  }
}

// The digest of `size` bytes (64-bit FNV-1a), carried on from `h`.
static uint64_t digestOf(const void *data, size_t size, uint64_t h = 14695981039346656037ULL) {
  const unsigned char *bytes = (const unsigned char *)data;
  for (size_t k = 0; k < size; ++k) {
    h = (h ^ bytes[k]) * 1099511628211ULL;
  }
  return h;
}

// The digest of a day given to a panel: what addDay() answered, and the panel's bytes after it.
static uint64_t dayDigest(bool took, uint16_t changes, const ClientPanel &panel) {
  const uint8_t tookByte = took ? 1 : 0;
  uint64_t h = digestOf(&tookByte, sizeof(tookByte));
  h = digestOf(&changes, sizeof(changes), h);
  return digestOf(&panel, sizeof(panel), h);
}

// The digest of what is told of a panel (toldOf()): each text to its end, and what was answered.
static uint64_t toldDigest(const ToldOf &told) {
  uint64_t h = digestOf(told.verdicts, strlen(told.verdicts) + 1);
  h = digestOf(told.attention, strlen(told.attention) + 1, h);
  h = digestOf(told.drop, strlen(told.drop) + 1, h);
  for (int k = 0; k < 7; ++k) {
    h = digestOf(told.alerts[k], strlen(told.alerts[k]) + 1, h);
  }
  h = digestOf(told.status, strlen(told.status) + 1, h);
  h = digestOf(told.line, strlen(told.line) + 1, h);
  const uint8_t answers = (uint8_t)((told.attentionSaid ? 1U : 0U) | (told.statusWritten ? 2U : 0U));
  const uint64_t lineLength = (uint64_t)told.lineLength;
  h = digestOf(&answers, sizeof(answers), h);
  return digestOf(&lineLength, sizeof(lineLength), h);
}

// The walks with one server's panel of each client and no estimate, a digest of each event in
// turn: of each alarm note's answer, of each day (dayDigest()), and of what is told of the panel
// after it on the days of `texts` (toldDigest()). The first pass of testEstimatesTellNothing(). It
// calls no estimate function and holds no record of an estimate (no name of either compiles here:
// see walkInputsOf()). With `kEstimates` false the walks read no inputs of an estimate for it and
// give it inputs of all 0 (walkConfig()), and it counts any it is given that are not.
struct WalkAlone {
  static const bool kEstimates = false;
  ClientPanel panel;
  Settings settings;
  std::vector<uint64_t> *digests;
  ToldOf *told;
  unsigned long given;  // estimate inputs given to it that were not all 0

  void start(const Settings &s, const EstimateInputs &in) {
    memset(&panel, 0, sizeof(panel));
    settings = s;
    given += noInputs(in) ? 0U : 1U;
  }
  void change(const Settings &s, const EstimateInputs &in) {
    settings = s;
    given += noInputs(in) ? 0U : 1U;
  }
  const Strip &strip() const { return panel.strip; }
  void say(uint32_t at, uint16_t hours) {
    const uint16_t said = panel.say(at, hours);
    digests->push_back(digestOf(&said, sizeof(said)));
  }
  void day(const DayMark &m, uint16_t darkHours, bool texts) {
    uint16_t changes = 0xFFFF;
    const bool took = panel.addDay(m, darkHours, &changes, settings);
    digests->push_back(dayDigest(took, changes, panel));
    if (texts) {
      toldOf(panel, told);
      digests->push_back(toldDigest(*told));
    }
  }
};

// What the walks gave without an estimate (WalkAlone), and whether they ran before any estimate
// code had: main() runs walkWithoutEstimates() first of all.
static std::vector<uint64_t> gWalkAlone;
static bool gWalkAloneFirst = false;
// The reads of the estimate inputs that the walks without estimates made (walkInputsOf()), and the
// inputs that were not all 0 that their walker was given.
static unsigned long gWalkAloneInputsRead = 0;
static unsigned long gWalkAloneInputsGiven = 0;

// The first pass of testEstimatesTellNothing(), which main() runs before anything else, so that
// no estimate code has run in this process yet: whatever an estimate might leave in memory that
// the panels' code reads (a static or a cache) is not there. Nor does it run any itself: it calls
// no estimate function and holds no record of an estimate to fold, show or write (no name of
// either compiles here, see walkInputsOf()), and its walker reads no estimate inputs
// (walkInputsOf() counts each read) and is given none, which testEstimatesTellNothing() checks.
static void walkWithoutEstimates() {
  static ToldOf told;
  gWalkAloneFirst = gChecks == 0;
  gWalkAlone.clear();
  gWalkAlone.reserve(400000);
  WalkAlone walker;
  memset(&walker.panel, 0, sizeof(walker.panel));
  walker.digests = &gWalkAlone;
  walker.told = &told;
  walker.given = 0;
  const unsigned long read = gWalkInputsRead;
  walkEstimateDays(walker);
  gWalkAloneInputsRead = gWalkInputsRead - read;
  gWalkAloneInputsGiven = walker.given;
}
// The names that the walks without estimates cannot use (walkInputsOf()) are free again from here.
#undef Estimate
#undef halfOf
#undef bestReadTenths
#undef estimateKindsOf
#undef estimateKinds
#undef rollHalves
#undef foldPanel
#undef estimateOtherPanels
#undef noteEstimateInputs
#undef estimateSays
#undef estimateAmpsTenths
#undef writeEstimateStatus
#undef plainClientId
#undef writeEstimateHead
#undef readEstimateHead
#undef writeEstimateLine
#undef readEstimateLine
#undef readEstimateLines
#undef mergeEstimate
#undef estimateSaveDue
#undef estimateOf
#undef noEstimate
#undef sameEstimate
#undef peText
#undef lineText
#undef kindCounts
#undef EstimatesRead
#undef readEstimatesText

// Two servers' panels of one client, A without an estimate and B with one beside it.
struct TwoServers {
  ClientPanel a;
  ClientPanel b;
  Estimate est;
  Settings settings;
  EstimateInputs inputs;
};

// The walks with two servers' panels of each client, A without an estimate and B with one beside
// it, as the server keeps it: new settings are read into B's record when they come, as a save of
// them is (notePanelEstimateConfig(), but for its move of lastEnd past the days before the save,
// which no panel sees), so that another count of panels clears it before the next day folds; and
// after each day B's record is folded, the settings are read into it (a first count, as loop()'s
// pass reads it), and its "pe" and its line are written. Their panels and what is told of them
// are compared after each event, and each of B's events with the same event of the walks without
// estimates (gWalkAlone).
struct WalkBeside {
  static const bool kEstimates = true;
  TwoServers s;
  EstimateWalkCounts *n;
  ToldOf *toldA;
  ToldOf *toldB;
  size_t next;              // the event of gWalkAlone that B's next one is compared with
  unsigned long otherwise;  // events of B's that differ from it

  void start(const Settings &settings, const EstimateInputs &inputs) {
    memset(&s, 0, sizeof(s));
    s.settings = settings;
    s.inputs = inputs;
  }
  void change(const Settings &settings, const EstimateInputs &inputs) {
    s.settings = settings;
    s.inputs = inputs;
    note();
  }
  const Strip &strip() const { return s.a.strip; }
  // The settings read into B's record, and a clear by another count of panels counted.
  void note() {
    const unsigned daysBefore = (unsigned)s.est.harvestDays[0] + s.est.harvestDays[1] + s.est.fillDays[0] +
                                s.est.fillDays[1];
    noteEstimateInputs(&s.est, s.inputs);
    const unsigned daysAfter = (unsigned)s.est.harvestDays[0] + s.est.harvestDays[1] + s.est.fillDays[0] +
                               s.est.fillDays[1];
    n->cleared += daysBefore > 0 && daysAfter == 0 ? 1U : 0U;
  }
  // B's event against the same one without estimates.
  void alike(uint64_t digest, const char *what) {
    const bool same = next < gWalkAlone.size() && gWalkAlone[next] == digest;
    ++n->alone;
    CHECK(same);
    if (!same && ++otherwise <= 3) {
      printf("  (event %lu: %s differs from the walks without estimates)\n", (unsigned long)next, what);
    }
    ++next;
  }
  void say(uint32_t at, uint16_t hours) {
    const uint16_t saidA = s.a.say(at, hours);
    const uint16_t saidB = s.b.say(at, hours);
    CHECK(saidA == saidB);
    alike(digestOf(&saidB, sizeof(saidB)), "an alarm note's answer");
  }
  void day(const DayMark &m, uint16_t darkHours, bool texts) {
    ++n->days;
    uint16_t changesA = 0xFFFF;
    uint16_t changesB = 0xFFFF;
    const bool tookA = s.a.addDay(m, darkHours, &changesA, s.settings);
    const bool tookB = s.b.addDay(m, darkHours, &changesB, s.settings);
    // B's estimate, as the server keeps it beside the panel.
    const uint8_t half = halfOf(s.est.lastEnd);
    if (foldPanel(s.b.strip, &s.est)) {
      ++n->folded;
      n->rolled += half != 0 && halfOf(s.est.lastEnd) != half ? 1U : 0U;
    }
    note();
    {
      JsonDocument doc;
      writeEstimateStatus(s.est, doc.to<JsonObject>());
      if (estimateSays(s.est)) {
        n->power += doc["p"].is<JsonArrayConst>() ? 1U : 0U;
        n->voc += doc["o"].is<JsonArrayConst>() ? 1U : 0U;
        n->fillsFirst += doc["wp"] == "f" ? 1U : 0U;
      }
    }
    char line[ESTIMATE_LINE_MAX + 1];
    n->lines += writeEstimateLine("dev:860000000000001", s.est, line, sizeof(line)) > 0 ? 1U : 0U;
    // Nothing of the panels differs.
    CHECK(tookA == tookB && changesA == changesB);
    CHECK(s.a.verdicts == s.b.verdicts);
    CHECK(s.a.owed == s.b.owed);
    CHECK(s.a.raisedAt == s.b.raisedAt);
    CHECK(s.a.shadeKept() == s.b.shadeKept() &&
          memcmp(s.a.shadeShoulders, s.b.shadeShoulders, sizeof(s.a.shadeShoulders)) == 0 &&
          s.a.usualSunMin == s.b.usualSunMin);
    CHECK(memcmp(&s.a, &s.b, sizeof(ClientPanel)) == 0);
    alike(dayDigest(tookB, changesB, s.b), "a day of the panel");
    if (texts) {
      ++n->told;
      toldOf(s.a, toldA);
      toldOf(s.b, toldB);
      const char *differs = toldDiffers(*toldA, *toldB);
      CHECK(differs == nullptr);
      if (differs != nullptr) {
        printf("  (%s differs)\n", differs);
      }
      alike(toldDigest(*toldB), "what is told of the panel");
    }
  }
};

// Over every simulated fortnight and 10,000 walks of 16 to 40 days (walkEstimateDays()), two
// servers' panels of one client are given the same days, and one keeps an estimate beside its
// panel, reads the settings into it when they change, folds each day into it, reads the settings
// into it again, and writes its "pe" and its line.
// Their panels stay the same to the byte, what is said of them begins and ends alike, and every
// 4th day and the last their words, status and line in the file of panel days are the same: no
// estimate writes into a panel or its days. And each event of B's, a day, what is told after it
// or an alarm note's answer, is the same as in the walks that main() ran before any estimate code
// (walkWithoutEstimates()), by its digest: no estimate reaches a panel through memory that both
// servers' panels read either, as a static or a cache would be, which would change A as it
// changed B. That first pass calls no estimate function and holds no record of an estimate (it
// does not compile with the name of either, see walkInputsOf()), it reads no estimate inputs,
// and its walker is given none (WalkAlone).
static void testEstimatesTellNothing() {
  static ToldOf toldA;
  static ToldOf toldB;
  EstimateWalkCounts counts;
  memset(&counts, 0, sizeof(counts));
  // The walks without estimates ran first, before any estimate code, and called none: they read no
  // estimate inputs, and their walker was given none.
  CHECK(gWalkAloneFirst && !gWalkAlone.empty());
  CHECK(gWalkAloneInputsRead == 0);
  CHECK(gWalkAloneInputsGiven == 0);
  const unsigned long read = gWalkInputsRead;
  WalkBeside walker;
  memset(&walker.s, 0, sizeof(walker.s));
  walker.n = &counts;
  walker.toldA = &toldA;
  walker.toldB = &toldB;
  walker.next = 0;
  walker.otherwise = 0;
  walkEstimateDays(walker);
  // These walks read the inputs at the start of each of the 10,000 walks and at each change of
  // their settings.
  CHECK(gWalkInputsRead - read >= 10000);
  // As many events as without estimates, each compared.
  CHECK(walker.next == gWalkAlone.size() && counts.alone == gWalkAlone.size());
  // The estimates were made and shown, and moved with the half-years and the settings.
  CHECK(counts.folded > counts.days / 2 && counts.lines > counts.days / 2);
  CHECK(counts.power > 2000 && counts.voc > 5000 && counts.fillsFirst > 2000);
  CHECK(counts.rolled > 500 && counts.cleared > 1000);
  printf("  (the estimates beside the panels: %lu days, %lu folded, %lu with the power shown, %lu with the Voc, %lu "
         "with a battery that fills first; %lu moved on a half-year, %lu cleared by a count of panels; %lu lines; the "
         "tellings compared on %lu days; %lu events the same as in the walks without estimates, %lu not)\n",
         counts.days, counts.folded, counts.power, counts.voc, counts.fillsFirst, counts.rolled, counts.cleared,
         counts.lines, counts.told, counts.alone - walker.otherwise, walker.otherwise);
}
#undef estimateInputsOf
#undef inputsText
