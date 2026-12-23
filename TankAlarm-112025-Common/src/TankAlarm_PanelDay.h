/**
 * TankAlarm_PanelDay.h
 *
 * Whether the solar panel still gives power: poll by poll, day by day, and over two weeks.
 *
 * The client polls its SunSaver MPPT every minute for the battery voltage, the panel (array)
 * voltage and the charge current. Until now it told the server the panel's figures once a day,
 * as they were when the daily report was built, which is at night. So a panel that had stopped
 * showed only weeks later, as a flat battery.
 *
 * The sun test, for each poll that succeeded (sunOn()): the panel is at least SUN_MARGIN_V above
 * the battery, or at least SUN_CHARGE_A is going into it. The voltage alone is not enough: while
 * an MPPT controller charges from a hot 36-cell panel it holds the panel close to the battery's
 * voltage. Both voltages are read on the same scale, so the unsettled x100 / x96.667 question
 * does not touch the test.
 *
 * A poll that succeeded may lack one of the two: the solar reader does not take a panel voltage
 * or a charge current that is out of range, and leaves the value of an earlier poll in its place.
 * That is no reading of this poll, and the watch is not given it (Sample). Such a poll counts
 * with the reading it has. So a poll without a panel voltage shows sun only when current goes
 * into the battery: a full battery in the sun, which takes little, then reads as no sun.
 *
 * On the client (Watch), fed every poll that succeeded:
 *
 *   - the day's figures, from one daily report to the next: the minutes covered by polls, the
 *     minutes of them with sun on the panel, the highest panel voltage and the best power
 *     (battery voltage x charge current), and the energy that the charger's LOAD output gave
 *     (battery voltage x the LOAD current), which is the site's use where the TankAlarm runs from
 *     that output. They go into the daily report's solar block as "panel".
 *     A day begins at the daily report that ends the day before: the first poll after that
 *     report stands in the new day only for the time since the report. A poll stands for the
 *     time before it (below), so the time from the last poll before a report to the report is
 *     read only by the poll after the report, when the day it belongs to has gone out without
 *     it: that time is in neither day. The time without steady sun counts all of it.
 *   - the time without steady sun. Steady sun is SUN_BACK_SEC of polls with sun in a row, within
 *     one day; until then the time counts as dark, so that one stray reading does not hide a dead
 *     panel. Only time covered by polls counts: the hours the client was off, or its RS-485 link
 *     was down, are not known and not counted. A poll stands for the time since the poll before
 *     it, and for none when that is longer than a few polls that failed leave between two
 *     (STEP_CAP_MS): a link that brings a poll now and then covers no time, and cannot show
 *     steady sun either. Nor does the first poll after the client stopped polling, or started
 *     its solar reader again, stand for any time, however soon it comes (pollsStopped()): what
 *     the panel did meanwhile was not read. Nor does the first good poll after the polls failed
 *     for more than 24.8 days (WRAP_GUARD_MS): the clock of the polls starts over every 49.7
 *     days, and could make it look minutes after the last. After DARK_ALERT_SEC (26 hours: the
 *     longest night in the lower 48 states is under 16) the client sends a solar alarm,
 *     "panel_dark", again every DARK_REPEAT_SEC while it lasts, and "panel_ok" when steady sun is
 *     back.
 *   - the last 24 hours by the half hour (Slots), once the client's clock is set: for each half
 *     hour the time covered by polls, the time of it with sun, and the energy that went into the
 *     battery. They go into the daily report next to the day's figures as the day's profile: a
 *     character for each half hour, the energy, and the best half hour's mean power
 *     (writeProfile()).
 *
 * What the alarm cannot tell apart: a dead panel, an open fuse, breaker or cable, and a panel
 * under snow all show no sun. So its text says what the panel's input read and where to look, and
 * names no cause that nobody has checked: not a failed panel, and snow only where the forecast
 * for the site had some (AlertWeather, which the server fills in). The reading narrows it down:
 * close to 0 V is an open circuit or a covered panel, some volts below the battery suggest a panel
 * that has lost part of its cells, and short bursts of sun suggest a loose connection.
 * Sun at a poll of the time that the text is about is told as a burst, of a minute at the least
 * (sunMinutesOf()): the text says "no sun" only when no poll of that time showed sun. That time
 * begins DARK_SETTLE_SEC into the time without steady sun, or with the alarm before: sun in the
 * first two hours is taken for the day's last light, and is not in the text. (An alarm that the
 * client could not tell, for lack of memory, is joined by the next one that falls due, and the
 * text is then of the time of both. It stays the alarm it is: the first one is never left out as
 * a repeat may be.)
 *
 * On the server (ClientPanel), fed the day each daily report carries:
 *
 *   - the last STRIP_DAYS days of each client (Strip): 44 bytes a day, 14 days.
 *   - a day without sun (DARK_DAY_SUN_MIN), for the daily email and the site page, in case the
 *     client's alarm did not arrive.
 *   - a panel that drops out: on 2 of the last 3 days that were judged, of those that ended in
 *     the 60 hours up to the newest (DROP_WINDOW_SEC), it showed sun for less than DROP_PERCENT
 *     of what is usual for it (the median of the days kept that ended in the two weeks up to the
 *     newest: a day from before a client was away for longer is of another season, and says
 *     nothing of what is usual now). A day in those 60 hours that was not judged is neither
 *     short nor good, and lets no older day in: then both of the others must be short, and the
 *     alert can come a day later than the last 3 days that were judged would give it, or, while
 *     no two days that were judged end within 60 hours of each other, not at all. There is a
 *     usual figure only with DROP_MIN_DAYS such days that were judged and had DARK_DAY_SUN_MIN
 *     of sun or more, and a median of DROP_MIN_USUAL_MIN or more: until then nothing is
 *     compared. So the rule tells of a change, not of a panel that was never better: one that
 *     drops out from the first days the server hears of it (or from the first days after its
 *     client was away for more than two weeks) has its short days become the usual ones, and
 *     nothing is said of it. Three good days before the short ones are enough when the short
 *     days still have DARK_DAY_SUN_MIN of sun: they then make up the five. Short days with less
 *     do not count toward the five, so after fewer than five good days nothing is said of such a
 *     panel either: only the daily email's line and the badge tell of it. The client's alarm
 *     tells of a panel without steady sun whatever came before.
 *     A day with too little sun for any of it to have been steady is not one of the two: such
 *     days are the client's alarm's to report (noSteadySun(), which also says when the alarm
 *     does not reach one). Once the dropping out is said it stays said, against the same usual
 *     figure, until 2 of the last 3 days (as above) are good again: otherwise two weeks of short
 *     days would become the usual ones. That holds through a silence of the client too, however
 *     long: a panel that was dropping out when its client went quiet is not taken to be well
 *     when the client is back. (After months the figure is that of another season, and the days
 *     of a darker one may not reach it: the dropping out then stays said until they do.) Cloud
 *     does not do this (a panel under heavy overcast still shows sun by the test above); a loose
 *     or corroded connection, a failing panel or new shade does. A day whose report arrives late
 *     is looked at as a new one is: with it held, the last 3 days may begin or end the dropping
 *     out. A report that arrives a second time is not looked at again. The email that tells of a
 *     dropping out can go out days after it began (the Notecard did not take it): it tells of
 *     the last 3 days only while 2 of them are short, and else of the earlier days that began
 *     it.
 *   - what the days' profiles say (judge()), each said until the days no longer bear it out. A
 *     weak panel: its best half hour is under WEAK_PERCENT of its label, on days when the battery
 *     took all it gave through the middle of the day. On some days the power held flat after the
 *     best while the sun went down. Such a day counts neither as one of them nor as one on which
 *     the battery took all from morning to evening: the battery was full, and its charger set the
 *     power (shapeOf()). Weak is taken back by a day read at WEAK_END_PERCENT of the rated power or
 *     more, a little over half, so that a day just over half does not take it back only for it to
 *     be said again once that day is no longer held. A day that lowers the rated power takes it
 *     back at half. Days with nothing to read (no profile, or snow on the panel) neither begin it
 *     nor end it, however many come; once no day held is read, one of the two weeks that gave half
 *     at a poll ends it, and so does a lower rated power. The days held when a first or a higher
 *     rated power is entered, as for a bigger panel, begin no weak. A panel too small for its site:
 *     it is not weak, and on most of the last 7 days the battery took all it gave from morning to
 *     evening. It is taken back only once days show the battery filling: at its best the panel gave
 *     at least FILL_PERCENT of the most that any day read gave at that time of day, then less
 *     than that share while the sun was still well up, and the sun did not bring it back. Days
 *     that show nothing of it (no report, overcast, fog until the afternoon, snow on the
 *     panel) neither begin it nor end it, however many come. Only when the days read are all under
 *     WEAK_PERCENT of the rated power at their best (two weeks of heavy overcast, a glow through
 *     snow, or an overcast first day back after a client was away: below) is that best a weak
 *     panel's, and too small ends. Some
 *     weather shows what a battery that filled shows, and some days on which it
 *     filled show nothing (below). Shade: at the same time of day, on several days, the panel
 *     gave half or less of what it gave before and after. Once said, it stays said while days
 *     still show it, among them a day of thin haze or one whose best the battery held down, and
 *     through days that cannot show it (no report, overcast, snow on the panel, a day on which
 *     the battery filled, whose charger may have set the power then), however many come: the
 *     server keeps, also over a restart, the half hours where days last gave half or less and,
 *     for each shadow, its shoulder: the most that the days read then gave before those half
 *     hours, or after them, whichever is less. Once no day shows it, a day that gives one of
 *     those half hours lit ends it: three quarters of the shoulder or more, and of what the day
 *     itself gave before and after it, which is half the shoulder or more, with the battery
 *     taking all the panel gave through the middle of the day. A tree felled, or a sun
 *     that has moved past what shades the panel, ends it on the first such day (judge()). Of two
 *     shadows at other times of day, such a day takes back the one whose half hours it gives lit,
 *     and the other's still hold it. The first two
 *     need the panel's label (its rated power, times the number of panels), which a person enters
 *     with the client's settings. A daily report's profile is of the 24 hours before it, so two
 *     reports less than 24 hours apart carry some of the same sun (the hour of the report was
 *     moved earlier, or a report went out late): of two less than 20 hours apart only the newer
 *     one's profile is read (daysRead()), and the up to 4 hours that two read days 20 to 24
 *     hours apart share count once for shade (shadeSlots()). Only the days of the two weeks up to
 *     the newest are read, as for the usual sun: the strip keeps STRIP_DAYS reports, and after a
 *     client was away for longer, days from before would stand for a panel that may have failed
 *     since, or been repaired. What was said is then held, or ended, by the days since alone, and
 *     they begin what they show by the rules above, as a new client's first days do: three dim days
 *     back say weak of a healthy panel as of one that failed while the client was away, until a
 *     day back gives WEAK_END_PERCENT of the rated power, and an overcast first day back is all
 *     the days read, and ends too small.
 *   - what the battery's figures in the client's settings say with the days (judgeBattery()). A
 *     lead-acid battery too big for its panel: at a clear noon the panel's label gives it less
 *     than a twentieth of its capacity in amps, and it never quite fills. A panel that barely
 *     keeps up: its best sunny day on which the battery took all it gave put back under two and
 *     a half days of the site's use. Like too small, it is taken back only once days show the
 *     battery filling or the panel putting back more: days that show nothing of it neither
 *     begin it nor end it. A battery whose usable charge lasts under three days of that use.
 *     The last two need the site's use, which the client measures only where the TankAlarm
 *     draws its power from the charger's LOAD output (useOf()). There the TankAlarm is behind
 *     the charger's low voltage disconnect. Once either is said, the days that the disconnect
 *     cuts too short to judge count as well: those that polls covered for 6 hours or more
 *     (USE_HOLD_SEEN_MIN) hold it with any use over the floor that they give, and end it with
 *     none measured (no figure, or one under the floor). A week of shorter ones shows nothing
 *     of the use: it begins neither, nor ends one said for want of a use, and what else ends
 *     it still does. A change of the settings that could make it less true has it judged on
 *     the use of those days, and ends it where they show none.
 *
 * A day is judged only when polls covered JUDGED_SEEN_MIN of it, and its sun minutes are taken
 * per 24 hours covered, so that a day with a gap, or one that ran on because a report was missed,
 * compares with the others.
 *
 * What none of this sees: a panel that has lost part of its power but still fills the battery by
 * mid-morning looks the same as a healthy one, because a full battery, not the panel, then sets
 * the current. Such a day's profile is a table and not a hill, and nothing is read from it. That
 * needs the controller's charge state, which is not bench-proven yet. A battery that fills at the
 * day's best, in fog or with a light load, shows only in what its charger does after it: the
 * power holds flat while the sun goes down (chargerHeld()). A hold that cannot be told from the
 * sun's own fall leaves a day that reads as one on which the battery took all the panel gave, and
 * WEAK_DAYS such days at the level of the best of the days read, under half the rated power, read
 * as a weak panel: a hold under three tenths of the best (a light load on a day of thin fog); one
 * that the sun brings under before its course has fallen to the bar (half of where the hold began,
 * two thirds for a float at one level right after the absorption, 62% for one that steps between
 * six and seven tenths), as it mostly does at six or seven tenths and does on some days at four or
 * five; and an absorption that ends so late that its float stays at one level for less than two
 * whole half hours before dusk, as in '012345667777999999653', or whose last half hour is under
 * eight tenths, so that the float is taken to begin there, as in '012345667777999997553' (in the
 * simulation: winter fog until 13:00, then an absorption of 185 to 195 minutes that ends between
 * 16:05 and 16:15, or of 170 minutes that ends at 15:50, and a float of 13.4
 * or 13.5 V). A weak panel whose battery fills at its best (a light load, long summer days) shows
 * its charger and not itself on those days, and is said to be weak later, or not at all. A full
 * battery's best and an overcast day's can stay under the share of the rated power that takes weak
 * back (WEAK_END_PERCENT, a little over half): so a weak that those holds, or two weeks of heavy
 * overcast, say of a healthy panel at a light load stays said until a day read gives that share,
 * as does a weak panel's weak after its repair. In the simulated winters that was 14 to 40 days at
 * 0.25 A, ending in spring, and 44 days for three begun in March, which lasted to the end of the
 * run; at 0.15 A the last 122 days of one run, and the 117 days after their repair of two weak
 * panels; in fog at 0.05 to 0.15 A, 11 to 44 days, to the end of the run.
 * Taking weak back once no day read shows the battery taking all through the middle of the day
 * would shorten some of those (three of the winters', the repaired panels', and two in fog, though
 * not their first emails, which go out at the start), but it would end a weak panel's weak too
 * where its battery fills day after day (a light load, long days): in all the simulations it took
 * back nearly three days of weak panels' weak for each day of a healthy one's (2.7), and said weak
 * again, with a second email, of two weak panels and of two healthy panels in fog. While no working
 * day gave the best, a full battery may have set it: the words then
 * give no figure, only its share of the rated power. The other way, haze that thins as the sun goes
 * down can hold a hungry battery's power as a charger would, and such a day counts for neither weak
 * nor too small. A clear day of a steep panel turned well west of south can be held in clean air:
 * its power stays near its best late into the afternoon, while the course that chargerHeld() reads,
 * centred on the middle of the sun's time, falls by half. Such a day counts for neither weak nor
 * too small, nor does it end a shade held by its half hours (shadeSlotsLit()); for the margin it is
 * a sunny day on which the battery filled. So a weak or too small panel mounted so is said to be so
 * later, or not at all, a held shade ends later, and a margin can end and be said again, with a
 * second email. In a second model of clear days, in clean winter air, 1 to 20 in 100 of those of
 * such panels were held (facing 210 to 270 degrees, tilted 75 degrees or more facing 210 and 35 or
 * more facing west), and none of panels facing south or east, or tilted 30 degrees or less, nor any
 * in air of average clarity. A laxer bar would hold some of those too: 70% for any stretch at 8 or
 * 9 tenths, which would see that late absorption, holds about one in fourteen of 423 modelled clear
 * days of average air, of panels facing east to west or following the sun. Nor is shade seen at the
 * ends of the day, where it looks like a later sunrise or an earlier sunset, and two weeks of heavy
 * overcast (or of a glow through snow) read as a weak panel, and end too small, which is said
 * again, with its email, once the hungry days are back. After a client was away for longer than
 * two weeks the days back are all the days read, as a new client's first days are: an overcast
 * first one ends too small the same way, and three dim ones read as a weak panel, with its email,
 * until a day back gives WEAK_END_PERCENT of the rated power.
 * Weak begun by such a fortnight, on a panel
 * that gives 50 to 55% of the rated power at its best, never ends while the panel gives that (its
 * words then call its best half hour about half of it), and on one that gives 55 to 60%, only once
 * a day read shows that. What shaded the panel and was taken away while the days could not show it
 * (a tree felled in a grey fortnight) is said to shade it until the first day that gives those
 * half hours lit (above). Days that did not show the dip can set the shoulder above every day that
 * did (a bright morning on one day, a bright afternoon on another), so a day only as bright as the
 * days that showed the dip need not end the hold. At a site whose battery fills on days of
 * sun, that is one on which it did not, as after a cloudy spell, which can take weeks, in summer
 * too where the battery fills before the shaded hours on every sunny day: in simulated summers at
 * half load, of 13 seasons that said shade when a tree was felled, 6 saw no such day in the 20 to
 * 60 days left, and 7 saw one 0 to 57 days after. A shadow that moved to
 * another time of day meanwhile is taken for gone on the first such day that gives its old time
 * lit, and is said again, with its email, once four days show it at its new time and no day read
 * still gives that time lit, up to two weeks after it moved. A shadow one half hour wide that moves
 * with the season is so said again each time it moves into the next half hour. Two shadows at half
 * hours side by side are one to the hold (shadeSlotsGone()): a day that gives the half hours of one
 * lit takes both back, and the other is said again, with its email, once four days show it. A
 * fourth shadow and any after it share the third's shoulder, the highest of theirs
 * (SHADE_SHOULDERS), so one of those at a dimmer time of day may not be shown gone that season.
 * And a shadow keeps its shoulder from when the days last showed it: taken away while the days grow
 * shorter (a tree that shaded the panel at 7:00 in summer, felled in October), it is not shown gone
 * until days as bright come back at its time of day, and where its half hours leave the sun's time
 * (at latitude 47, 6:30 to 7:30 by the sun is dark from late November to late January) not before
 * spring: it is said to shade the panel all winter. In simulated autumns at latitudes 41.6 to 49,
 * each of 38 shadows near the ends of the day taken away in October or November was still said in
 * mid-December, at the end of the run; in simulated years at latitude 47, each of 4 taken away in
 * October was said all winter, and shown gone between the end of March and early May. Dropping
 * the half hours that no day held gives sun would end such holds in November, but in the dark a
 * shadow still there looks the same: in those autumns it also ended 39 holds of shadows still
 * there, 25 of them while part of the shadow's time still had sun, and in each of 8 simulated
 * years with the shadow still there it said shade again in spring, with a second email.
 * Under a grey sky a pole or a tank hardly darkens the panel, so an overcast day can give the
 * shaded half hours as much as it gave before and after them. It ends shade only where that is
 * three quarters of the shoulder kept, which takes a shoulder kept from dim days: then shade ends
 * while what shades the panel stays, and is said again, with its email, once four days show it
 * (in none of the simulated seasons). Nor does a day's power always
 * tell whether the battery filled (fillShown()). A clear morning and heavy cloud from about noon to
 * the evening shows what a battery that filled at noon, and then took only the site's use, shows: a
 * few such days in a week take too small back, and it is said again, with a second email, once the
 * hungry days are back. And a full battery's best half hour is its absorption, whose power the
 * battery sets: cloud in the morning, or the size of the panel, can put that half hour where the
 * other days gave far more, and the day then shows nothing. So after the site's use is cut, too
 * small can stay said about one and a half times as long in cloudy weather as in clear (more than
 * twice in fog until the afternoon), up to about two weeks after the battery first fills, until the
 * hungry days are no longer among those read. The margin ends on sunny days whose power
 * fell from the best and did not come back (fellFromBest()), as a full battery's mostly does: cloud
 * before the best followed by a steady fall, or a clear morning with heavy cloud after it, reads so
 * on a hungry battery as well, and a few such days among too few harvest days end the margin, which
 * is said again, with a second email, once the hungry days are back. The other way, broken cloud on
 * a full battery takes the power after the best under what the battery then takes, and the sun
 * brings it back: such days do not end the margin, which ends later, or stays said through them
 * while the battery is full. The battery's own voltage on the day, or the controller's charge
 * state, would tell these apart.
 *
 * Nothing here talks to hardware, so tests/host/panel_day runs it on a PC. It needs ArduinoJson
 * (v7), so the sketches include this header themselves.
 *
 * Copyright (c) 2025-2026 Senax Inc. All rights reserved.
 */

#ifndef TANKALARM_PANEL_DAY_H
#define TANKALARM_PANEL_DAY_H

#include <ctype.h>
#include <math.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include <ArduinoJson.h>

#include "TankAlarm_Battery.h"  // BatteryType and batteryIsLeadAcid(), for the battery's rules

namespace panelday {

// ---------------------------------------------------------------------------------------------
// The sun test
// ---------------------------------------------------------------------------------------------

// Sun on the panel: it is this far above the battery ...
static const float SUN_MARGIN_V = 1.0f;
// ... or this much is going into the battery. The charge current reads up to 0.03 A at night.
static const float SUN_CHARGE_A = 0.2f;

// A reading that is not a number was not taken (Sample), and shows no sun: the other one decides.
inline bool sunOn(float panelVolts, float batteryVolts, float chargeAmps) {
  return (isfinite(panelVolts) && isfinite(batteryVolts) && panelVolts >= batteryVolts + SUN_MARGIN_V) ||
         (isfinite(chargeAmps) && chargeAmps >= SUN_CHARGE_A);
}

// ---------------------------------------------------------------------------------------------
// Numbers
// ---------------------------------------------------------------------------------------------

// What a voltage, a charge current or a power may be here; anything else in a file or a note is
// not taken.
static const float VOLTS_MAX = 200.0f;
static const float AMPS_MAX = 200.0f;
static const float WATTS_MAX = 20000.0f;
// ... and a day's energy: 24 hours at WATTS_MAX.
static const float WATT_HOURS_MAX = 480000.0f;

inline uint32_t addCapped(uint32_t a, uint32_t b) { return b > 0xFFFFFFFFUL - a ? 0xFFFFFFFFUL : a + b; }
inline uint16_t capped16(uint32_t value) { return value > 0xFFFFUL ? (uint16_t)0xFFFF : (uint16_t)value; }
inline uint32_t minutesOf(uint32_t sec) { return sec / 60UL + (sec % 60UL >= 30UL ? 1UL : 0UL); }
// Minutes of sun: the same, and one at the least for any sun at all. So the second that
// Watch::addPoll() counts for a poll with sun that stands for no time is told: a day, and the
// time that an alarm's text is about (Change), is told as one without sun only when no poll of
// it showed any. Two cases aside, both a day's: a poll with sun before the day has covered any
// time is not counted, and a day that polls covered for under half a minute has no minutes at
// all in its report (writeDay()).
inline uint32_t sunMinutesOf(uint32_t sunSec) {
  const uint32_t minutes = minutesOf(sunSec);
  return (sunSec > 0 && minutes == 0) ? 1UL : minutes;
}

// To one or two decimals, as a double, so that the JSON says 19.2 and not 19.2000008.
inline double rounded(float value, double scale) {
  const double scaled = (double)value * scale;
  return (double)(int32_t)(scaled + (scaled >= 0.0 ? 0.5 : -0.5)) / scale;
}
inline double tenths(float value) { return rounded(value, 10.0); }
inline double hundredths(float value) { return rounded(value, 100.0); }

// A time, in UTC seconds: not zero (a clock that was never set), and not far from now either way.
inline bool isTime(double epoch) { return epoch > 1.6e9 && epoch < 4.0e9; }

inline bool plausibleVolts(JsonVariantConst value) {
  if (!value.is<float>()) {
    return false;
  }
  const float volts = value.as<float>();
  return volts >= 0.0f && volts <= VOLTS_MAX;
}

inline bool plausibleWatts(JsonVariantConst value) {
  if (!value.is<float>()) {
    return false;
  }
  const float watts = value.as<float>();
  return watts >= 0.0f && watts <= WATTS_MAX;
}

inline bool plausibleWattHours(JsonVariantConst value) {
  if (!value.is<float>()) {
    return false;
  }
  const float wattHours = value.as<float>();
  return wattHours >= 0.0f && wattHours <= WATT_HOURS_MAX;
}

// ---------------------------------------------------------------------------------------------
// The client's watch
// ---------------------------------------------------------------------------------------------

// One poll stands for the time since the poll before, when that is no longer than this, or than
// three and a half times the time from one poll to the next when that is longer
// (Watch::setPollInterval()). Polls come a little further apart than they are due, so that
// leaves room for two that failed between two that succeeded, however far apart the client
// takes them: the solar reader tries a poll once, not three times, after one that failed, so a
// second failure in a row is the likely one. In CRITICAL_HIBERNATE, where the client's loop
// sleeps 5 minutes between passes, that is 17.5 minutes at the least; polls a minute apart have
// the 15 minutes, in which thirteen may fail. (The client tells the watch what its settings
// give, or how far apart its last three tries at a poll really came where that is more, an
// hour at the most. So the time of two polls that failed between two that succeeded is within
// what the watch allows in any power state, around a change of state, and where a pass of the
// client's loop takes long, up to three and a half hours. See panelPollSpacingMs() in the
// client's sketch.)
// A poll that comes later than that stands for no time, as the first one after a start does: the
// link was down, or the client off, and what the panel did meanwhile is not known. (Sun at such a
// poll still counts as a second of sun, see Watch::addPoll().) Were such a
// poll given the longest step instead, a link that brings one poll in sixteen would make 22.5
// covered hours of a day, all of them without steady sun, since each of its polls also starts a
// run of sun over: the alarm of a panel that nobody watched.
static const uint32_t STEP_CAP_MS = 900000UL;
// The watch has the time of each poll as the client's millis() gives it, which starts over every
// 49.7 days. A poll 49.7 days and 11 minutes after the last one that counted then looks 11
// minutes after it, and would stand for those minutes. Where that last poll had sun and no daily
// report ended the day since (the client sends none in CRITICAL_HIBERNATE, in which it still
// polls), its run of sun would still be on, and one poll with sun would make it steady sun: it
// would end the time without it, and send "panel_ok". So the client tells the watch of every try
// at a poll that failed (Watch::tried()), as the watch tells itself of a poll that it passes
// over: once the last poll that counted is further back than this, and than a poll may stand
// for, it is let go, and the next poll comes after a gap, as the first one after a start does.
// Until then a try changes nothing. This is half of the 49.7 days, and the tries come far more
// often than the other half: polls cannot be set further apart than 65,535 seconds, about 18
// hours. Nor does it take any time from a poll that the clock has not started over for: no poll
// of the client stands for more than 3 days (three and a half times the spacing that it tells
// the watch, Watch::setPollInterval()), so one that came this long after the last stood for none.
static const uint32_t WRAP_GUARD_MS = 0x80000000UL;
// This long without steady sun is the alarm, ...
static const uint32_t DARK_ALERT_SEC = 26UL * 3600UL;
// ... which is said again this long after, while it lasts.
static const uint32_t DARK_REPEAT_SEC = 24UL * 3600UL;
// Steady sun: sun at every poll for this long, counted from the first of them, within one day
// (Watch::finishDay()). One poll with sun is never steady sun, however long ago the poll before
// it was.
static const uint32_t SUN_BACK_SEC = 600UL;
// The panel's highest voltage without sun is taken from this long into it: dusk on the last good
// day would otherwise pass for what a dead panel reads.
static const uint32_t DARK_SETTLE_SEC = 2UL * 3600UL;

// What one poll read. A panel voltage or a charge current that the poll did not take is given
// as not a number (NAN). The solar reader leaves the value of an earlier poll in place of one
// that is out of range (SolarData::arrayVoltageRead), and that is no reading of this poll: taken
// for one, the sun of an earlier poll would count again at every poll like it.
// The current out of the charger's LOAD output is given to Watch::addPoll() beside a Sample
// (`loadAmps`), as not a number when the poll did not take it, as these are. It is not one of
// them because a Sample is also what the sun's return keeps of the poll that brought it back
// (Change::back), for its note and in the flash copy, and neither tells of that current.
struct Sample {
  float batteryVolts;
  float panelVolts;
  float chargeAmps;
};

// The last 24 hours by the half hour, for the day's profile (writeProfile()). A half hour is one
// of the SLOTS of the UTC day; half hour 0 runs from 00:00 to 00:30. Held are the SLOTS half
// hours before the one that is on, each at its place in the day, and the one that is on apart
// from them: it takes its place when it is over. So a profile is always of whole half hours,
// whenever the daily report goes out, and has none that only just began.
static const uint8_t SLOTS = 48;
static const uint32_t SLOT_SEC = 1800UL;
// A half hour is known when polls covered this much of it, and has sun with this much sun: one
// stray reading makes neither.
static const uint16_t SLOT_MIN_SEC = 300;

struct Slots {
  // The half hour that is on, UTC seconds / SLOT_SEC: that of the clock at the last poll or
  // turnTo() that moved it (moveHand()). No poll need have come in it yet: the daily report turns
  // it to its own time. After the clock is set back by less than a day it stays where it was, the
  // polls go to the half hours before it, and the daily report has no profile until the clock is
  // back in its half hour (turnTo()). 0: none yet (no clock so far, or the flash copy read had no
  // half hours).
  uint32_t hand;
  // The SLOTS half hours before the hand's:
  uint16_t seenSec[SLOTS];  // covered by polls, capped at 0xFFFF as is the next
  uint16_t sunSec[SLOTS];   // ... with sun on the panel
  float wattSec[SLOTS];     // the energy into the battery: battery voltage x charge current x seconds,
                            // of the polls with sun on the panel
  // The hand's half hour, which is on:
  uint16_t nowSeenSec;
  uint16_t nowSunSec;
  float nowWattSec;
};

// The day so far.
struct Day {
  uint32_t seenSec;  // covered by polls
  uint32_t useSec;   // ... by polls that read the current out of the charger's LOAD output
  float useWattSec;  // what that output gave in them: battery voltage x LOAD current x seconds
                     // (Watch::addPoll())
  uint32_t sunSec;   // covered by polls with sun on the panel (a second for a poll with sun that
                     // stands for no time)
  float panelMaxV;   // the highest panel voltage of any poll
  float bestW;       // the highest battery voltage x charge current of any poll
};

// A day with nothing in it: no time, and no reading of a poll that stood for none.
inline bool empty(const Day &day) {
  return day.seenSec == 0 && day.sunSec == 0 && day.panelMaxV == 0.0f && day.bestW == 0.0f && day.useSec == 0 &&
         day.useWattSec == 0.0f;
}

enum Event : uint8_t {
  EVENT_NONE = 0,
  EVENT_DARK = 1,        // DARK_ALERT_SEC without steady sun
  EVENT_STILL_DARK = 2,  // ... and DARK_REPEAT_SEC more
  EVENT_BACK = 3         // steady sun again, after one of the two above
};

// What a poll changed.
struct Change {
  Event event;
  uint32_t darkSec;  // how long without steady sun: so far, or for EVENT_BACK until it came back
  // For EVENT_DARK and EVENT_STILL_DARK, over the day before it (from DARK_SETTLE_SEC in, or
  // since the event before, or since that one was told where it was told late: Watch::said()):
  float panelMaxV;   // the panel's highest voltage, of the polls that read it
  bool voltsRead;    // a poll of that time read the panel's voltage. Without one (each poll read the
                     // charge current alone), panelMaxV is 0 and no reading: writeAlert() leaves it
                     // out, and the server's text names no voltage
  uint32_t sunSec;   // the time with sun on it, in runs too short to be steady (a second for a
                     // poll with sun that stands for no time)
  // For EVENT_BACK: what the poll that brought the sun back read, with not a number for a
  // reading that it did not take (Sample), and for all three where the return was read from a
  // flash copy of the version before, which kept none. Its note gives these however late it is
  // made, or with none kept the battery's voltage of the poll at which it is made
  // (readingsToTell()).
  Sample back;
};

// What the watch keeps over a restart of the client.
struct State {
  Day day;
  uint32_t darkSec;        // without steady sun
  uint32_t sinceAlertSec;  // since EVENT_DARK or the last EVENT_STILL_DARK
  uint32_t windowSunSec;   // Change::sunSec so far
  float windowMaxV;        // Change::panelMaxV so far
  bool windowVoltsRead;    // Change::voltsRead so far
  bool alert;              // EVENT_DARK was given, and EVENT_BACK not yet
  Change owed;             // the event that is still to be told (Watch::owed()); EVENT_NONE: none
  Slots slots;             // the last 24 hours by the half hour
};

class Watch {
 public:
  Watch()
      : sunRunSec_(0), inRun_(false), sunAtLastPoll_(false), lastTryEmpty_(false), havePrev_(false), prevMs_(0),
        remainderMs_(0), stepCapMs_(STEP_CAP_MS), dayBeganMs_(0), dayBeganAfterPoll_(false) {
    memset(&state_, 0, sizeof(state_));
  }

  // The time from one poll to the next as the client takes them now, which may be an hour: a poll
  // then stands for up to three and a half times that (see STEP_CAP_MS). It is the time between
  // the polls, not the interval they are set to, where the two differ: a client that looks only
  // every 5 minutes whether a poll is due takes polls set to a minute 5 minutes apart, and one
  // whose pass takes a quarter of an hour takes them that far apart (the client measures how far
  // apart its tries came, panelPollSpacingMs() in its sketch).
  // It is what holds at the poll: when the client sets its polls further apart, the time since
  // the poll before would be judged by the new spacing, and hours of polls that failed could
  // count once the polls are set to an hour. So the client says pollsStopped() with that change.
  void setPollInterval(uint32_t intervalMs) {
    const uint64_t longest = (uint64_t)intervalMs * 7 / 2;
    stepCapMs_ =
        longest <= STEP_CAP_MS ? STEP_CAP_MS : (longest > 0xFFFFFFFFULL ? 0xFFFFFFFFUL : (uint32_t)longest);
  }

  // After each poll that succeeded. The first poll after a start stands for no time, and neither
  // does the first one after the polls were stopped (pollsStopped()), nor one that comes later
  // after the poll before it than a poll may stand for. A sample whose battery voltage is not a
  // number, or that has neither a panel voltage nor a charge current (Sample), is passed over, as
  // a poll that failed is (tried()). One that lacks only the panel voltage or only the charge
  // current counts, with what it has: its time is covered, and it shows sun when the reading it
  // has shows it. An event that this gives is owed until said() (a repeat joins an alarm that is
  // still owed: see owed()).
  // The first poll after a daily report (finishDay()) stands in the new day only for the time
  // since the report: the time before it was the day's that ended, which went out without it.
  // The time without steady sun takes the whole of its time, as at any poll.
  // `epoch` is the client's clock, UTC seconds: with it the poll also goes to its half hour of
  // the last 24 hours. Without one (0: the clock is not set) it does not.
  // `loadAmps` is the current out of the charger's LOAD output, not a number when the poll did
  // not take it (Sample), and no reading either when it is below zero. The day's use takes the
  // battery's voltage x that current for the seconds that the poll stands for in the day, which
  // are those of the day's time: so a poll that stands for no time adds no use, and the first
  // poll after a daily report adds the use of the time since the report only. A poll that is
  // passed over adds no use, as it adds no time.
  Change addPoll(uint32_t nowMs, const Sample &s, uint32_t epoch = 0, float loadAmps = NAN) {
    Change change;
    change.event = EVENT_NONE;
    change.darkSec = state_.darkSec;
    change.panelMaxV = 0.0f;
    change.voltsRead = false;
    change.sunSec = 0;
    change.back.batteryVolts = NAN;
    change.back.panelVolts = NAN;
    change.back.chargeAmps = NAN;
    const bool haveVolts = isfinite(s.panelVolts);
    const bool haveAmps = isfinite(s.chargeAmps);
    if (!isfinite(s.batteryVolts) || (!haveVolts && !haveAmps)) {
      tried(nowMs);
      return change;
    }
    uint32_t stepMs = (uint32_t)(nowMs - prevMs_);
    // A gap: no poll before this one (since the start, or since the polls were stopped), or none
    // for longer than a poll may stand for. The poll after it stands for no time: its readings
    // count, and the time before it is not known. What was left over of a second before the gap
    // belongs to that time, and goes with it.
    const bool gap = !havePrev_ || stepMs > stepCapMs_;
    // A daily report came since the poll before (finishDay()): what of the time came before the
    // report is not the new day's. (A report whose time is not between the two polls changes
    // nothing here. The client makes one so only where its flash copy reads after a daily report,
    // just after restore(): the poll after it is then the first after a start, a gap.)
    uint32_t beforeDayMs = 0;
    if (dayBeganAfterPoll_ && !gap) {
      const uint32_t reportMs = (uint32_t)(dayBeganMs_ - prevMs_);
      if (reportMs <= stepMs) {
        beforeDayMs = reportMs;
      }
    }
    dayBeganAfterPoll_ = false;
    if (gap) {
      stepMs = 0;
      remainderMs_ = 0;
    }
    havePrev_ = true;
    prevMs_ = nowMs;
    // Whole seconds, with what is left over carried to the next poll: polls a little over a
    // minute apart would otherwise lose minutes a day.
    const uint64_t totalMs = (uint64_t)stepMs + remainderMs_;
    const uint32_t sec = (uint32_t)(totalMs / 1000U);
    // The day's seconds: those of `sec` that end after the report. What was left over before
    // this poll came before the report, so the seconds up to the report are counted with it.
    const uint32_t daySec = sec - (uint32_t)(((uint64_t)beforeDayMs + remainderMs_) / 1000U);
    remainderMs_ = (uint32_t)(totalMs % 1000U);

    // A reading that was not taken is never the highest, never sun, and gives no power, and
    // neither does one below zero.
    const float panelV = haveVolts ? s.panelVolts : 0.0f;
    const float amps = haveAmps ? s.chargeAmps : 0.0f;
    const float watts = (s.batteryVolts > 0.0f && amps > 0.0f) ? s.batteryVolts * amps : 0.0f;
    const bool sun = sunOn(s.panelVolts, s.batteryVolts, s.chargeAmps);

    if (isTime((double)epoch)) {
      // A poll without sun gives no energy: the charge current reads up to 0.03 A at night,
      // and a night of that would be some watt-hours that never went into the battery.
      addToSlots(epoch, sec, sun, sun ? watts : 0.0f);
    }

    // Sun at a poll is a second of sun at the least, also at a poll that stands for no time: so
    // that a day, or an alarm's day, in which a poll showed sun is not told as one without any
    // (sunMinutesOf()). Never more sun than time, which the flash copy's reader goes by: so
    // the second is not counted while all the time so far had sun. That leaves a day whose
    // polls showed sun told as one without in two cases: a poll with sun before the day has
    // covered any time that no other poll with sun follows, and a day that polls covered for
    // under half a minute, whose report has no minutes at all (writeDay()).
    const uint32_t sunStepSec = sec > 0 ? sec : 1UL;
    // ... and in the day, of the time that is the day's (above): its readings are the day's.
    const uint32_t daySunSec = daySec > 0 ? daySec : 1UL;

    Day &day = state_.day;
    if (panelV > day.panelMaxV) day.panelMaxV = panelV;
    if (watts > day.bestW) day.bestW = watts;
    day.seenSec = addCapped(day.seenSec, daySec);
    // The use, of the same seconds: only a poll that read the LOAD current adds them to useSec, so
    // a day each second of which had a reading has as many of them as seenSec, and only such a
    // day's report tells of its use (writeDay()). The battery's voltage stands for the output's:
    // the charger's LOAD switch drops little of it. A power beyond what may be (WATTS_MAX) counts
    // as that much, as in the half hours.
    if (isfinite(loadAmps) && loadAmps >= 0.0f) {
      float useW = s.batteryVolts > 0.0f ? s.batteryVolts * loadAmps : 0.0f;
      if (useW > WATTS_MAX) {
        useW = WATTS_MAX;
      }
      day.useSec = addCapped(day.useSec, daySec);
      day.useWattSec += useW * (float)daySec;
    }
    if (sun) {
      day.sunSec = addCapped(day.sunSec, daySunSec);
      if (day.sunSec > day.seenSec) day.sunSec = day.seenSec;
      // A run of sun is as long as the time from its first poll to this one. Its first poll adds
      // nothing to it, whatever time that poll stands for, and a poll after a gap starts the run
      // over: one reading with sun after the link was down, or between polls that come far
      // apart, must not pass for steady sun.
      sunRunSec_ = (inRun_ && !gap) ? addCapped(sunRunSec_, sec) : 0;
    }
    inRun_ = sun;
    sunAtLastPoll_ = sun;
    lastTryEmpty_ = false;

    if (sun && sunRunSec_ >= SUN_BACK_SEC) {
      // Steady sun.
      if (state_.alert) {
        change.event = EVENT_BACK;
        change.darkSec = addCapped(state_.darkSec, sec);
        change.back = s;
        state_.owed = change;
      } else {
        change.darkSec = 0;
      }
      state_.darkSec = 0;
      state_.sinceAlertSec = 0;
      state_.windowSunSec = 0;
      state_.windowMaxV = 0.0f;
      state_.windowVoltsRead = false;
      state_.alert = false;
      return change;
    }

    state_.darkSec = addCapped(state_.darkSec, sec);
    change.darkSec = state_.darkSec;
    if (state_.alert) {
      state_.sinceAlertSec = addCapped(state_.sinceAlertSec, sec);
    }
    if (state_.alert || state_.darkSec >= DARK_SETTLE_SEC) {
      if (panelV > state_.windowMaxV) state_.windowMaxV = panelV;
      if (haveVolts) state_.windowVoltsRead = true;
      if (sun) {
        // Of a poll that stands for time from before DARK_SETTLE_SEC in and from after, only the
        // time after: the time before is the day's last light, and its sun is not the alarm's
        // (a poll from 1 h 10 min to 2 h 10 min is 10 minutes of sun, not 60). A second at the
        // least, as for any poll with sun, also at one that ends at the mark. With the alarm on,
        // all of the time is the alarm's.
        const uint32_t afterMark = state_.darkSec - DARK_SETTLE_SEC;
        uint32_t windowSec = sunStepSec;
        if (!state_.alert && sec > afterMark) {
          windowSec = afterMark > 0 ? afterMark : 1UL;
        }
        state_.windowSunSec = addCapped(state_.windowSunSec, windowSec);
        if (state_.windowSunSec > state_.darkSec) state_.windowSunSec = state_.darkSec;
      }
    }
    if (sun) {
      // Nothing is said during a run of sun: it may yet turn steady, and then there is nothing
      // to say. If it breaks off, the next poll without sun says it.
      return change;
    }
    if (!state_.alert) {
      if (state_.darkSec < DARK_ALERT_SEC) {
        return change;
      }
      state_.alert = true;
      change.event = EVENT_DARK;
    } else {
      if (state_.sinceAlertSec < DARK_REPEAT_SEC) {
        return change;
      }
      change.event = EVENT_STILL_DARK;
    }
    change.panelMaxV = state_.windowMaxV;
    change.voltsRead = state_.windowVoltsRead;
    change.sunSec = state_.windowSunSec;
    state_.sinceAlertSec = 0;
    state_.windowSunSec = 0;
    state_.windowMaxV = 0.0f;
    state_.windowVoltsRead = false;
    if (change.event == EVENT_STILL_DARK &&
        (state_.owed.event == EVENT_DARK || state_.owed.event == EVENT_STILL_DARK)) {
      // A repeat falls due while the alarm before it, or the repeat before it, is still to be
      // told. The two are told as one: what is owed stays the event it is, with the hours of
      // this poll and the figures of both, which are those of all the time since the last alarm
      // that was told, up to this poll (owedNow() adds the time from here to the telling). So
      // an alarm that was never told is not made a repeat: a repeat may be left out (the client
      // leaves them out in CRITICAL_HIBERNATE), and that must not leave out the only word there
      // is of the alarm. And sun in bursts that it had to tell of is not lost behind a later
      // day without any, whose text would say "no sun" of the whole time.
      state_.owed.darkSec = change.darkSec;
      if (change.panelMaxV > state_.owed.panelMaxV) state_.owed.panelMaxV = change.panelMaxV;
      if (change.voltsRead) state_.owed.voltsRead = true;
      state_.owed.sunSec = addCapped(state_.owed.sunSec, change.sunSec);
      if (state_.owed.sunSec > state_.owed.darkSec) state_.owed.sunSec = state_.owed.darkSec;
    } else {
      state_.owed = change;
    }
    return change;
  }

  // Ends the day at a daily report, made at `nowMs` (by the clock that addPoll() is given), and
  // starts the next one there: the first poll after it stands in the new day only for the time
  // since the report (addPoll()). The time without steady sun runs on. A run of sun does not: it
  // starts over with the day, so that steady sun is SUN_BACK_SEC of sun within one day, and
  // never some minutes at the end of one and the rest in the next. The server goes by that
  // (noSteadySun()): a day with fewer minutes of sun than that in it had no steady sun, and all
  // the time that polls covered of it was time without.
  // The half hours run on as well: they are of the last 24 hours whenever the report goes out.
  Day finishDay(uint32_t nowMs) {
    const Day day = state_.day;
    memset(&state_.day, 0, sizeof(state_.day));
    inRun_ = false;
    dayBeganMs_ = nowMs;
    dayBeganAfterPoll_ = true;
    return day;
  }

  const Day &today() const { return state_.day; }
  const Slots &slots() const { return state_.slots; }
  const State &state() const { return state_; }
  bool alert() const { return state_.alert; }
  uint32_t darkSec() const { return state_.darkSec; }

  // The event that is still to be told: the last one addPoll() gave, until said(). It is part of
  // the flash copy, so that a restart between an event and its alarm does not lose the alarm.
  // A newer event takes the place of one that was never told, as what the panel does now is
  // what has to be said: the sun's return that of an alarm or a repeat, and a new alarm that of
  // a return. A repeat does not: it joins an alarm or a repeat that is still owed, which stays
  // the event it is and tells of the time of both (addPoll()). EVENT_NONE when nothing is owed.
  const Change &owed() const { return state_.owed; }
  // What is owed, as it is told now: an alarm or a repeat tells of all the time until its
  // telling, and not of the time until the poll at which it fell due. A note that could not be
  // made then (the client had no memory for it) is made hours later, and carries the time of
  // its making. The server holds its hours against what a daily report said of the alarm in
  // between, and takes the later word (ClientPanel::say()): with the hours of the event its
  // count would go back, and the text would give fewer hours than there have been. So the hours
  // are those that the time without steady sun has reached by now. The highest voltage and the
  // sun in bursts are those of the same time: what is owed, and what the panel has shown since
  // the event. A text that named the hours of now with the figures of the event alone would say
  // "no sun" of hours in which the panel showed some. The sun's return is told as it is: its
  // hours are those of the time that it ended, and its readings those of the poll that brought
  // it back (Change::back).
  //
  // An alarm or a repeat is not told while the sun is on, which is while the last poll that
  // counted showed sun: this gives EVENT_NONE then, and the event stays owed. It falls due at a
  // poll without sun only (addPoll()), so this holds back one that is told late, and for the
  // reason that addPoll() says nothing during a run of sun: the run may yet turn steady, and
  // then the sun's return is what there is to say, and takes the alarm's place (owed()). Told
  // in the run, the alarm would count the run's sun so far as sun in bursts: its text would
  // tell of a few minutes of sun in bursts, and of a loose connection, where the sun was coming
  // back, and the return's note would follow it within minutes. When the run breaks off, the
  // next poll without sun tells the alarm, with the run's sun as the burst that it then was.
  // The day's end leaves this as it is (finishDay() starts the run over, and the sun is on all
  // the same); so do polls that are passed over and polls that stop.
  // Nor is an alarm or a repeat told at a try that gave the watch nothing: one that failed
  // (tried()), or a poll that addPoll() passed over, which read neither of the panel's readings
  // or no battery voltage. The panel's state is not known then: after a restart no poll may have
  // read it yet, and an alarm whose note found no memory as it fell due would be told of a time
  // that the try cannot say goes on. The next poll that counts tells it, unless it shows sun.
  // (Before any try since a restart (restore()), this gives what the copy owes.)
  Change owedNow() const {
    Change told = state_.owed;
    if (told.event == EVENT_DARK || told.event == EVENT_STILL_DARK) {
      if (sunAtLastPoll_ || lastTryEmpty_) {
        return Change();
      }
      if (state_.darkSec > told.darkSec) {
        told.darkSec = state_.darkSec;
      }
      if (state_.windowMaxV > told.panelMaxV) {
        told.panelMaxV = state_.windowMaxV;
      }
      if (state_.windowVoltsRead) {
        told.voltsRead = true;
      }
      told.sunSec = addCapped(told.sunSec, state_.windowSunSec);
      if (told.sunSec > told.darkSec) {
        told.sunSec = told.darkSec;
      }
    }
    return told;
  }
  // The owed event was told as owedNow() gives it, or is one that is left out on purpose. With
  // an alarm or a repeat, what the panel has shown since the event is told as well (or left out
  // with it), so it is not kept for the next repeat: that one tells of the time from here on.
  // The repeat still falls due DARK_REPEAT_SEC after the event, however late the telling was.
  // The sun's return leaves it all as it is: what is counted by then belongs to the time
  // without steady sun that began after it.
  void said() {
    if (state_.owed.event == EVENT_DARK || state_.owed.event == EVENT_STILL_DARK) {
      state_.windowSunSec = 0;
      state_.windowMaxV = 0.0f;
      state_.windowVoltsRead = false;
    }
    state_.owed = Change();
  }

  // From the flash copy (readState()). The time of the last poll is not kept: millis() starts
  // over with the client. So the first poll after it stands for no time and, as after any gap,
  // starts a run of sun over: steady sun has to show again. What the last poll showed is not
  // kept either: no poll has shown sun yet, and what is owed is told (owedNow()) at the first
  // poll that counts, unless it shows sun.
  void restore(const State &saved) {
    state_ = saved;
    havePrev_ = false;
    sunAtLastPoll_ = false;
    lastTryEmpty_ = false;
  }

  // The polls stop, or start over: the charger's monitoring is switched off, its reader is
  // stopped and started again (for new settings, or around a firmware update that then fails),
  // or the polls are set to come at another interval. The time until the next poll is not time
  // that polls covered, however short it is, so that poll stands for no time and starts a run
  // of sun over, as the first one after a start does. Two polls with sun on either side of the
  // stop are then not steady sun, and the time between is not time without it. Everything else
  // stays: the day's figures, the time without steady sun, an alarm that is on, and the event
  // that is owed.
  void pollsStopped() { havePrev_ = false; }

  // A try at a poll that failed, at the time it was made, by the clock that the polls are timed
  // by (addPoll() calls it for a poll that it passes over). Once the last poll that counted is
  // further back than WRAP_GUARD_MS, and than a poll may stand for now (setPollInterval()), it
  // is let go, as pollsStopped() lets it go: the next poll stands for no time and starts a run
  // of sun over, however soon after the last one the clock, which may have started over since,
  // makes it look. Before that, a try changes nothing: a poll stands for the time since the last
  // one that counted, failed tries between or none. Nor does it where no poll has counted since
  // a start or a stop. Everything else stays, as with pollsStopped(), but that an alarm or a
  // repeat that is owed is not told until a poll counts again (owedNow()).
  void tried(uint32_t nowMs) {
    lastTryEmpty_ = true;
    const uint32_t sinceMs = (uint32_t)(nowMs - prevMs_);
    if (havePrev_ && sinceMs > WRAP_GUARD_MS && sinceMs > stepCapMs_) {
      havePrev_ = false;
    }
  }

  // The client's clock reads `epoch` (UTC seconds), and no poll comes with it: the half hours
  // move on to it as they do at a poll, so that those held are the 24 hours before the half hour
  // that is on now, with nothing in the ones that no poll came in. The client says this with the
  // time of its daily report (the report's "t", by which the server places the half hours:
  // heldHalf()) before it writes the day's profile (writeProfile()). Polls can have stopped hours
  // before the daily report, with the charger's link down: the half hours held are then still the
  // day before the last poll, and at the places of the hours that no poll covered today the
  // profile would show the sun of the day before, told a second time.
  // False when `epoch` is no time (the clock is not set): the half hours stay as they are, and
  // what they hold may be of any age (they come back from the flash copy after a restart, and
  // polls without a clock do not move them), so the client then sends no profile.
  // False too while `epoch` is before the hand's half hour, as after a clock set back by less
  // than a day: the hand stays where it was (moveHand()), and the half hours held, the 24 hours
  // before it, reach past `epoch`. The server reads a profile as the 24 hours before its report,
  // and would take the half hours from that of `epoch` up to the hand's, which polls before the
  // clock was set back filled, for the same hours of the day before. So the client sends no
  // profile until its clock is back in the hand's half hour.
  bool turnTo(uint32_t epoch) {
    if (!isTime((double)epoch)) {
      return false;
    }
    moveHand(epoch / SLOT_SEC);
    return epoch / SLOT_SEC >= state_.slots.hand;
  }

 private:
  // The hand moves on with the clock, to the half hour `half` (UTC seconds / SLOT_SEC). The half
  // hour it leaves takes its place among those held, where it replaces the one of a day before,
  // and the half hours it passes over are emptied: no poll came in them. So the SLOTS held are
  // always the last 24 hours before the half hour that is on, with nothing in the half hours the
  // client was off, or its link down, for longer than a poll may stand for.
  void moveHand(uint32_t half) {
    Slots &sl = state_.slots;
    if (sl.hand == 0 || half > sl.hand + SLOTS || half + SLOTS <= sl.hand) {
      // The first time with a clock, a clock more than a day on from the hand's, or one a day or
      // more back: nothing held is of the last 24 hours. (A day on, the half hour that is on is
      // the oldest of them, and takes its place below.)
      memset(&sl, 0, sizeof(sl));
      sl.hand = half;
    } else if (half > sl.hand) {
      setSlot(sl.hand, sl.nowSeenSec, sl.nowSunSec, sl.nowWattSec);
      for (uint32_t h = sl.hand + 1; h < half; ++h) {
        setSlot(h, 0, 0, 0.0f);
      }
      sl.nowSeenSec = 0;
      sl.nowSunSec = 0;
      sl.nowWattSec = 0.0f;
      sl.hand = half;
    }
    // A clock set back by less than a day leaves the hand where it is.
  }

  // The poll's time, sun and power into the half hours it stands for: the `sec` seconds up to
  // `epoch`, which can run back over several half hours when polls come far apart. The hand
  // moves on with the clock first (moveHand()). A power beyond what a panel may give (WATTS_MAX)
  // counts as that much, so that one wild reading cannot make the energy a number that is none.
  void addToSlots(uint32_t epoch, uint32_t sec, bool sun, float watts) {
    Slots &sl = state_.slots;
    if (watts > WATTS_MAX) {
      watts = WATTS_MAX;
    }
    moveHand(epoch / SLOT_SEC);
    // After a clock set back by less than a day the hand is where it was: the poll goes to its
    // half hours, which are among those held.
    uint32_t end = epoch;
    uint32_t left = sec;
    while (left > 0) {
      // The half hour of the second before `end`, and as much of it as the poll stands for.
      const uint32_t in = (end - 1U) / SLOT_SEC;
      uint32_t part = end - in * SLOT_SEC;
      if (part > left) {
        part = left;
      }
      if (in == sl.hand) {
        sl.nowSeenSec = capped16(addCapped(sl.nowSeenSec, part));
        if (sun) {
          sl.nowSunSec = capped16(addCapped(sl.nowSunSec, part));
        }
        sl.nowWattSec += watts * (float)part;
      } else if (in < sl.hand && in + SLOTS >= sl.hand) {
        const uint8_t i = (uint8_t)(in % SLOTS);
        sl.seenSec[i] = capped16(addCapped(sl.seenSec[i], part));
        if (sun) {
          sl.sunSec[i] = capped16(addCapped(sl.sunSec[i], part));
        }
        sl.wattSec[i] += watts * (float)part;
      }
      end -= part;
      left -= part;
    }
  }

  // Half hour `half` at its place among those held.
  void setSlot(uint32_t half, uint16_t seenSec, uint16_t sunSec, float wattSec) {
    const uint8_t i = (uint8_t)(half % SLOTS);
    state_.slots.seenSec[i] = seenSec;
    state_.slots.sunSec[i] = sunSec;
    state_.slots.wattSec[i] = wattSec;
  }

  State state_;
  uint32_t sunRunSec_;  // from the first poll of the run of sun that is on, to the latest
  bool inRun_;          // the last poll had sun, in this day: a run is on
  bool sunAtLastPoll_;  // the last poll that counted showed sun, in this day or the one before
                        // (owedNow())
  bool lastTryEmpty_;   // the last try at a poll gave the watch nothing: it failed, or addPoll()
                        // passed it over (owedNow())
  bool havePrev_;
  uint32_t prevMs_;
  uint32_t remainderMs_;
  uint32_t stepCapMs_;
  uint32_t dayBeganMs_;     // the daily report that began the day under way (finishDay())
  bool dayBeganAfterPoll_;  // ... came after the last poll that counted: the next one stands in
                            // this day only for the time since it
};

// Whether a poll ended a long time without steady sun: `before` and `after` are
// Watch::darkSec() around it. The client then writes its flash copy at once, as it does for an
// event, when that copy still holds DARK_SETTLE_SEC or more of the time. While the alarm is
// off, steady sun ends the time without it and there is no event; a copy written before that
// still holds the time, and a restart would bring it back with the sun that ended it
// forgotten: the nights after it would make an alarm of a panel that is well.
// From DARK_SETTLE_SEC on, which a night always is. A shorter time ends many times a day in
// broken weather, and each write wears the flash: one of those that a restart brings back
// makes the alarm of a panel that then does stay dark come that much sooner, and no more. The
// same goes for what the copy holds, which the client keeps track of: a copy with less than
// DARK_SETTLE_SEC of the time in it brings back less than that, and needs no write. So in
// broken weather a break in the cloud is written only when a write before it fell two hours or
// more into the cloud.
inline bool endedLongDark(uint32_t before, uint32_t after) { return after == 0 && before >= DARK_SETTLE_SEC; }

// ---------------------------------------------------------------------------------------------
// The client's JSON
// ---------------------------------------------------------------------------------------------
//
// The day in the daily report, in the solar block as "panel":
//   seen   minutes covered by polls
//   sun    ... with sun on the panel (one at the least when any poll showed sun: sunMinutesOf())
//   vMax   the highest panel voltage, V
//   wMax   the best power, W
//   use    what the charger's LOAD output gave, Wh (battery voltage x LOAD current), when polls
//          covered any of the day and read that current at every second of it (left out
//          otherwise)
//   dark   hours without steady sun, while the alarm for it is on (left out otherwise)
//
// The use is of all the time that "seen" is of, or it is not told: the server takes it per 24
// hours of that time, as it takes the sun, and a figure that lacked some of its seconds would
// read low. So a client that does not read the LOAD current sends none, and neither does a day
// with a second without a reading, such as the day that an update finds under way: its flash
// copy has no use (readState()).
//
// About 55 characters with its key, 66 with the use, and 96 at the very most (testSizes()).

inline void writeDay(const Day &day, bool alert, uint32_t darkSec, JsonObject out) {
  const uint32_t seenMin = minutesOf(day.seenSec);
  const uint32_t sunMin = sunMinutesOf(day.sunSec);
  out["seen"] = seenMin;
  out["sun"] = sunMin < seenMin ? sunMin : seenMin;  // never more sun than time (readDay())
  out["vMax"] = tenths(day.panelMaxV < VOLTS_MAX ? day.panelMaxV : VOLTS_MAX);
  out["wMax"] = tenths(day.bestW < WATTS_MAX ? day.bestW : WATTS_MAX);
  if (day.useSec == day.seenSec && day.seenSec > 0) {
    const float wattHours = day.useWattSec / 3600.0f;
    out["use"] = tenths(wattHours < WATT_HOURS_MAX ? wattHours : WATT_HOURS_MAX);
  }
  if (alert) {
    const uint32_t hours = darkSec / 3600UL;
    out["dark"] = hours > 0xFFFFUL ? 0xFFFFUL : (hours > 0 ? hours : 1UL);
  }
}

// The last 24 hours by the half hour (the SLOTS half hours before the one that is on), next to
// the day's figures in "panel":
//   wh    the energy that went into the battery, Wh: a half hour with sun counts whole, at the
//         mean power of its polls (as its level does), so that polls that missed part of it take
//         nothing from the day; any other half hour as its polls with sun on the panel read it
//   pk    the best half hour's mean power, W
//   prof  SLOTS characters, one for each half hour of the UTC day, the first for 00:00 to 00:30:
//           '-'         not known: polls covered less than SLOT_MIN_SEC of it
//           '.'         no sun: less than SLOT_MIN_SEC of it had sun on the panel
//           '0' to '9'  sun, and its mean power in tenths of pk (the best half hour has '9')
// Left out (false) while no half hour is known, which is the case until the client's clock is
// set. The client turns the half hours to the report's time first (Watch::turnTo()), so that they
// are the 24 hours before the report, and leaves the profile out while its clock is not set, and
// while the report's time is behind the half hours held, after the clock was set back.
// About 78 characters with the keys, and 84 at the very most (testProfileSizes()).
static const char PROFILE_UNKNOWN = '-';
static const char PROFILE_NO_SUN = '.';

// The profile's characters into `prof` (SLOTS + 1 characters hold them), with the best half
// hour's mean power and the energy ("wh"). False when no half hour is known.
inline bool profileOf(const Slots &slots, char *prof, float *peakW, float *wattHours) {
  float mean[SLOTS];
  float peak = 0.0f;
  double energy = 0.0;
  bool any = false;
  for (uint8_t i = 0; i < SLOTS; ++i) {
    const bool known = slots.seenSec[i] >= SLOT_MIN_SEC;
    const bool sun = known && slots.sunSec[i] >= SLOT_MIN_SEC;
    mean[i] = -1.0f;  // not known, or no sun
    prof[i] = known ? PROFILE_NO_SUN : PROFILE_UNKNOWN;
    any = any || known;
    if (slots.wattSec[i] > 0.0f) {
      // A half hour with sun at its mean power for all of SLOT_SEC: one that polls covered for 5
      // minutes counts as much as one they covered whole, where the power was the same.
      energy += sun ? (double)slots.wattSec[i] * (double)SLOT_SEC / (double)slots.seenSec[i]
                    : (double)slots.wattSec[i];
    }
    if (sun) {
      mean[i] = slots.wattSec[i] > 0.0f ? slots.wattSec[i] / (float)slots.seenSec[i] : 0.0f;
      if (mean[i] > peak) {
        peak = mean[i];
      }
    }
  }
  for (uint8_t i = 0; i < SLOTS; ++i) {
    if (mean[i] < 0.0f) {
      continue;
    }
    int level = peak > 0.0f ? (int)(10.0f * mean[i] / peak) : 0;
    if (level > 9) {
      level = 9;
    }
    prof[i] = (char)('0' + level);
  }
  prof[SLOTS] = '\0';
  *peakW = peak;
  *wattHours = (float)(energy / 3600.0);
  return any;
}

inline bool writeProfile(const Slots &slots, JsonObject out) {
  char prof[SLOTS + 1];
  float peakW = 0.0f;
  float wattHours = 0.0f;
  if (!profileOf(slots, prof, &peakW, &wattHours)) {
    return false;
  }
  out["wh"] = tenths(wattHours < WATT_HOURS_MAX ? wattHours : WATT_HOURS_MAX);
  out["pk"] = tenths(peakW < WATTS_MAX ? peakW : WATTS_MAX);
  out["prof"] = prof;  // copied: `prof` is a char array, not a string that stays
  return true;
}

// The alarm, in a solar alarm note next to its "bv", "av" and "ic" (readingsToTell(); one that
// the poll did not read is left out: Sample):
//   alert  "panel_dark" (EVENT_DARK, EVENT_STILL_DARK) or "panel_ok" (EVENT_BACK)
//   h      hours without steady sun
//   avMax  the panel's highest voltage over the day before, V      (panel_dark only; 0 when no
//          poll of that day read one)
//   sunM   minutes of sun in that day, in runs too short to count  (panel_dark only, when any:
//          one at the least when a poll of that day showed sun, sunMinutesOf())
// "The day before" is the time since the alarm before was told, or was left out: the client
// leaves a repeat out in its lowest power state, and what that repeat had to tell goes with it
// (Watch::said()). Where the alarm before could not be told, this one tells of the time of both
// (Watch::owed()). An alarm that is told late tells of all the time until its telling, in all
// three (Watch::owedNow()), and the repeat after it of the time since.
static const char *const ALERT_DARK = "panel_dark";
static const char *const ALERT_OK = "panel_ok";

// What the note of `told` gives of the battery, the panel's voltage and the charge current, where
// `lastPoll` is what the poll at which the note is made read. An alarm or a repeat tells of the
// time until now, with what that poll read. The sun's return tells what the poll that brought it
// back read (Change::back): its note may be made polls later, when there was no memory for it
// at first or a restart came between, at a poll that may have no sun, and "sun again" would then
// come with the voltage of a dark panel. A return that the flash copy of an older version owed
// has no readings kept (readState()): its note gives the battery's of now, and neither of the
// other two.
inline Sample readingsToTell(const Change &told, const Sample &lastPoll) {
  if (told.event != EVENT_BACK) {
    return lastPoll;
  }
  if (isfinite(told.back.batteryVolts)) {
    return told.back;
  }
  Sample now;
  now.batteryVolts = lastPoll.batteryVolts;
  now.panelVolts = NAN;
  now.chargeAmps = NAN;
  return now;
}

// False, and nothing written, for a change without an event.
inline bool writeAlert(const Change &change, JsonObject out) {
  if (change.event == EVENT_NONE) {
    return false;
  }
  const uint32_t hours = change.darkSec / 3600UL;
  out["alert"] = change.event == EVENT_BACK ? ALERT_OK : ALERT_DARK;
  out["h"] = hours > 0xFFFFUL ? 0xFFFFUL : hours;
  if (change.event != EVENT_BACK) {
    // The highest voltage only where a poll read one: 0 V would be taken for a reading, and the
    // server would tell of an input with nothing behind it (describeAlert()).
    if (change.voltsRead) {
      out["avMax"] = tenths(change.panelMaxV < VOLTS_MAX ? change.panelMaxV : VOLTS_MAX);
    }
    const uint32_t sunMin = sunMinutesOf(change.sunSec);
    if (sunMin > 0) {
      out["sunM"] = sunMin > 0xFFFFUL ? 0xFFFFUL : sunMin;
    }
  }
  return true;
}

// The watch's flash copy: the day so far and the time without sun, in seconds, and the event
// that is still to be told, while there is one ("ev", 1 to 3 as in Event, with what it says in
// "evD", "evV" and "evS"; for the sun's return also what the poll that brought it back read, in
// "evB", "evA" and "evI", each that the poll took). While polls that read the LOAD current
// covered any of the day, it has the day's use too: "use", whole watt-seconds, and "useS", its
// seconds. A copy without the two holds no use: where it holds any of the day's time, those
// seconds count as seconds without a reading, and the day goes out without its use
// (writeDay()). Every copy of a version before the use is such a copy, and is read so: that is
// why the version is still 1 (with a 2, this version would refuse those copies at the update,
// and lose the day, the time without sun and an alarm still owed). A restart loses the time
// since the last copy from the day's time and its use alike, so the day still goes out with its
// use.
// The panel's highest voltage of the time that an alarm tells of ("dV" so far, "evV" of the owed
// alarm) is there only where a poll of that time read the panel's voltage (Change::voltsRead).
// Once the clock is set the copy also has the last 24 hours by the half hour: "hand", and in
// "sl" three numbers for each half hour (the seconds covered by polls, the seconds of them with
// sun, and the watt-seconds into the battery), the SLOTS that are held and after them the one
// that is on. A copy without the two is one from before there were half hours, and is read as
// having none. It takes about 700 characters once a day of half hours is held, 730 with the use,
// and STATE_JSON_MAX at the very most (testStateSizes()). The version before the use reads no
// more than 256 characters of the copy, and a copy cut short is none. So of a copy of this one it
// reads only one without half hours (written before the clock was first set) and no longer than
// that, and passes over the use there. One with half hours, 392 characters at the least
// (testUseSizes()), it does not read, as it would not read one of another version: going back to
// it starts the day and the time without sun from nothing, and an alarm that is on, or one still
// owed, goes with them.
static const uint8_t STATE_VERSION = 1;
static const size_t STATE_JSON_MAX = 1472;
static const size_t STATE_SLOT_NUMBERS = 3;

// A reading of a poll in the flash copy, to two decimals and within what readReading() takes.
// Nothing for a reading that the poll did not take (not a number).
inline void writeReading(JsonObject out, const char *key, float value, float most) {
  if (isfinite(value)) {
    out[key] = hundredths(value < 0.0f ? 0.0f : (value < most ? value : most));
  }
}

// ... and back. Not a number for one that is not there: the poll did not take it, or the copy is
// one of a version that kept none. False for one that is no reading.
inline bool readReading(JsonVariantConst in, float most, float *value) {
  if (in.isNull()) {
    *value = NAN;
    return true;
  }
  if (!in.is<float>()) {
    return false;
  }
  const float reading = in.as<float>();
  if (!(reading >= 0.0f && reading <= most)) {
    return false;
  }
  *value = reading;
  return true;
}

inline void writeState(const Watch &watch, JsonObject out) {
  const State &s = watch.state();
  out["ver"] = STATE_VERSION;
  out["seen"] = s.day.seenSec;
  out["sun"] = s.day.sunSec;
  out["vMax"] = hundredths(s.day.panelMaxV < VOLTS_MAX ? s.day.panelMaxV : VOLTS_MAX);
  out["wMax"] = hundredths(s.day.bestW < WATTS_MAX ? s.day.bestW : WATTS_MAX);
  if (s.day.useSec > 0) {
    // Whole watt-seconds, and no more than readState() takes for the seconds: WATTS_MAX for each
    // of them, which a sum of floats can pass by a little. The half is added in double: a float
    // from 2^23 to 2^24 is a whole number with no room for it, and would round to the even one.
    const uint64_t most = (uint64_t)WATTS_MAX * s.day.useSec;
    const float kept = s.day.useWattSec;
    const uint32_t whole = kept > 0.0f ? (kept < 4.0e9f ? (uint32_t)((double)kept + 0.5) : 0xFFFFFFFFUL) : 0UL;
    out["use"] = whole < most ? whole : (uint32_t)most;  // `most` is then no more than `whole`
    out["useS"] = s.day.useSec;
  }
  out["dark"] = s.darkSec;
  out["al"] = s.alert ? 1 : 0;
  out["rep"] = s.sinceAlertSec;
  if (s.windowVoltsRead) {
    out["dV"] = hundredths(s.windowMaxV < VOLTS_MAX ? s.windowMaxV : VOLTS_MAX);
  }
  out["dSun"] = s.windowSunSec;
  if (s.owed.event != EVENT_NONE) {
    out["ev"] = (uint8_t)s.owed.event;
    out["evD"] = s.owed.darkSec;
    if (s.owed.voltsRead) {
      out["evV"] = hundredths(s.owed.panelMaxV < VOLTS_MAX ? s.owed.panelMaxV : VOLTS_MAX);
    }
    out["evS"] = s.owed.sunSec;
    if (s.owed.event == EVENT_BACK) {
      writeReading(out, "evB", s.owed.back.batteryVolts, VOLTS_MAX);
      writeReading(out, "evA", s.owed.back.panelVolts, VOLTS_MAX);
      writeReading(out, "evI", s.owed.back.chargeAmps, AMPS_MAX);
    }
  }
  if (s.slots.hand != 0) {
    out["hand"] = s.slots.hand;
    JsonArray sl = out["sl"].to<JsonArray>();
    for (uint8_t i = 0; i <= SLOTS; ++i) {
      const bool held = i < SLOTS;  // the last is the half hour that is on
      const uint16_t seenSec = held ? s.slots.seenSec[i] : s.slots.nowSeenSec;
      const float kept = held ? s.slots.wattSec[i] : s.slots.nowWattSec;
      sl.add(seenSec);
      sl.add(held ? s.slots.sunSec[i] : s.slots.nowSunSec);
      // Whole watt-seconds, and no more than readState() takes for the seconds covered: a half
      // hour at WATTS_MAX for 0xFFFF seconds still fits 32 bits.
      const uint32_t most = (uint32_t)WATTS_MAX * (uint32_t)seenSec;
      const uint32_t whole = kept > 0.0f ? (kept < 4.0e9f ? (uint32_t)(kept + 0.5f) : 0xFFFFFFFFUL) : 0UL;
      sl.add(whole < most ? whole : most);
    }
  }
}

// False, and the watch left as it was, when `in` is not a flash copy this version can read.
inline bool readState(JsonObjectConst in, Watch *watch) {
  if (!in["ver"].is<int>() || in["ver"].as<int>() != STATE_VERSION) {
    return false;
  }
  const char *const kSeconds[] = {"seen", "sun", "dark", "rep", "dSun"};
  for (size_t i = 0; i < sizeof(kSeconds) / sizeof(kSeconds[0]); ++i) {
    if (!in[kSeconds[i]].is<uint32_t>()) {
      return false;
    }
  }
  // "dV" and "evV" are left out where no poll read the panel's voltage, and are voltages where
  // they are there.
  if (!plausibleVolts(in["vMax"]) || !plausibleWatts(in["wMax"]) ||
      (!in["dV"].isNull() && !plausibleVolts(in["dV"])) || !in["al"].is<int>() ||
      (in["al"].as<int>() != 0 && in["al"].as<int>() != 1)) {
    return false;
  }
  State s;
  memset(&s, 0, sizeof(s));
  s.day.seenSec = in["seen"].as<uint32_t>();
  s.day.sunSec = in["sun"].as<uint32_t>();
  s.day.panelMaxV = in["vMax"].as<float>();
  s.day.bestW = in["wMax"].as<float>();
  s.darkSec = in["dark"].as<uint32_t>();
  s.alert = in["al"].as<int>() == 1;
  s.sinceAlertSec = in["rep"].as<uint32_t>();
  if (!in["dV"].isNull()) {
    s.windowMaxV = in["dV"].as<float>();
    s.windowVoltsRead = true;
  }
  s.windowSunSec = in["dSun"].as<uint32_t>();
  if (s.day.sunSec > s.day.seenSec || s.sinceAlertSec > s.darkSec || s.windowSunSec > s.darkSec) {
    return false;
  }
  // The day's use: a copy without "use" and "useS" holds none. With either, both are whole
  // numbers, of no more seconds than the day's time, and of no more than WATTS_MAX in each.
  if (!in["use"].isNull() || !in["useS"].isNull()) {
    if (!in["use"].is<uint32_t>() || !in["useS"].is<uint32_t>()) {
      return false;
    }
    const uint32_t useWattSec = in["use"].as<uint32_t>();
    s.day.useSec = in["useS"].as<uint32_t>();
    if (s.day.useSec > s.day.seenSec || (uint64_t)useWattSec > (uint64_t)WATTS_MAX * s.day.useSec) {
      return false;
    }
    s.day.useWattSec = (float)useWattSec;
  }
  // The event still to be told: a copy without "ev" owes none.
  if (!in["ev"].isNull()) {
    if (!in["ev"].is<int>() || !in["evD"].is<uint32_t>() || (!in["evV"].isNull() && !plausibleVolts(in["evV"])) ||
        !in["evS"].is<uint32_t>()) {
      return false;
    }
    const int event = in["ev"].as<int>();
    if (event != EVENT_DARK && event != EVENT_STILL_DARK && event != EVENT_BACK) {
      return false;
    }
    s.owed.event = (Event)event;
    s.owed.darkSec = in["evD"].as<uint32_t>();
    if (!in["evV"].isNull()) {
      s.owed.panelMaxV = in["evV"].as<float>();
      s.owed.voltsRead = true;
    }
    s.owed.sunSec = in["evS"].as<uint32_t>();
    // The sun's return is owed with the alarm off, the other two with it on.
    if ((s.owed.event == EVENT_BACK) == s.alert || s.owed.sunSec > s.owed.darkSec) {
      return false;
    }
    s.owed.back.batteryVolts = NAN;
    s.owed.back.panelVolts = NAN;
    s.owed.back.chargeAmps = NAN;
    if (s.owed.event == EVENT_BACK &&
        (!readReading(in["evB"], VOLTS_MAX, &s.owed.back.batteryVolts) ||
         !readReading(in["evA"], VOLTS_MAX, &s.owed.back.panelVolts) ||
         !readReading(in["evI"], AMPS_MAX, &s.owed.back.chargeAmps))) {
      return false;
    }
  }
  // The last 24 hours by the half hour: a copy without "hand" and "sl" has none.
  if (!in["hand"].isNull() || !in["sl"].isNull()) {
    JsonArrayConst sl = in["sl"].as<JsonArrayConst>();
    if (!in["hand"].is<uint32_t>() || sl.size() != ((size_t)SLOTS + 1U) * STATE_SLOT_NUMBERS) {
      return false;
    }
    s.slots.hand = in["hand"].as<uint32_t>();
    if (!isTime((double)s.slots.hand * (double)SLOT_SEC)) {
      return false;
    }
    for (uint8_t i = 0; i <= SLOTS; ++i) {
      JsonVariantConst seen = sl[(size_t)i * STATE_SLOT_NUMBERS];
      JsonVariantConst sun = sl[(size_t)i * STATE_SLOT_NUMBERS + 1];
      JsonVariantConst wattSec = sl[(size_t)i * STATE_SLOT_NUMBERS + 2];
      if (!seen.is<uint16_t>() || !sun.is<uint16_t>() || !wattSec.is<uint32_t>()) {
        return false;
      }
      const uint16_t seenSec = seen.as<uint16_t>();
      const uint16_t sunSec = sun.as<uint16_t>();
      // No more sun than polls, and no more power than a panel may give.
      if (sunSec > seenSec || wattSec.as<uint32_t>() > (uint32_t)WATTS_MAX * (uint32_t)seenSec) {
        return false;
      }
      const float energy = (float)wattSec.as<uint32_t>();
      if (i < SLOTS) {
        s.slots.seenSec[i] = seenSec;
        s.slots.sunSec[i] = sunSec;
        s.slots.wattSec[i] = energy;
      } else {  // the last is the half hour that is on
        s.slots.nowSeenSec = seenSec;
        s.slots.nowSunSec = sunSec;
        s.slots.nowWattSec = energy;
      }
    }
  }
  watch->restore(s);
  return true;
}

// The watch from the text of its flash copy (what writeState() wrote, as JSON). False, and the
// watch left as it was, when the text is not a flash copy this version can read, and also when
// there was no memory to read it with. `noMemory` tells the two apart: a copy that could not be
// read for lack of memory may be a good one, and must not be written over as if it were none.
inline bool readStateText(const char *text, Watch *watch, bool *noMemory) {
  *noMemory = false;
  if (text == nullptr) {
    return false;
  }
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, text);
  if (error == DeserializationError::NoMemory) {
    *noMemory = true;
    return false;
  }
  return error == DeserializationError::Ok && readState(doc.as<JsonObjectConst>(), watch);
}

// ---------------------------------------------------------------------------------------------
// The server's days
// ---------------------------------------------------------------------------------------------

static const uint8_t STRIP_DAYS = 14;
// A day is judged when polls covered this much of it (20 hours).
static const uint16_t JUDGED_SEEN_MIN = 1200;
// Less sun than this in 24 hours is a day without sun.
static const uint16_t DARK_DAY_SUN_MIN = 30;
// With fewer minutes of sun than this in it, a day cannot have had steady sun (SUN_BACK_SEC).
static const uint16_t STEADY_SUN_MIN = (uint16_t)(SUN_BACK_SEC / 60UL);
// Dropping out: less than this share of the usual sun, ...
static const uint8_t DROP_PERCENT = 60;
// ... on DROP_DAYS of the last DROP_OF_DAYS days that were judged (2 of the last 3), as far as
// they ended within DROP_WINDOW_SEC of the newest: after a client was away, a day from before is
// not one of the last three. The count is needed beside the time: days of 20 hours, as when the
// hour of the report is moved, put four of them into the 60 hours.
// A day in the 60 hours that was not judged is neither short nor good, and does not let an older
// day in, though that day may be one of the last three that were judged. With reports 24 hours
// apart, one such day leaves two, both of which must then be short to begin the dropping out (or
// good to end it), and two leave one, which begins and ends nothing. So the alert can come a day
// later than the last three days that were judged would give it (short, good, a day not judged
// and short begin nothing, as the first short day ended 72 hours before the newest; a short day
// after them does), and a panel of which no two days that were judged end within 60 hours of
// each other (two days in three not judged, say) is not said to drop out at all: only the sun
// and the usual figure in its badge's details then show its short days. A dropping out that was
// said stays said in the same way.
static const uint8_t DROP_DAYS = 2;
static const uint8_t DROP_OF_DAYS = 3;
static const uint32_t DROP_WINDOW_SEC = 60UL * 3600UL;
// The usual sun is the median of the days kept that had DARK_DAY_SUN_MIN of sun or more and that
// ended within this long of the newest (two weeks). The strip keeps a number of days, not a span
// of time: after a client was away it still holds days from before, and a summer's days are not
// what is usual in winter. The profiles of those days alone are read (daysRead()), and their polls
// (Reading::polledWTenths), for the same reason: a panel that failed while its client was away is
// not the one that the days from before show.
static const uint32_t USUAL_WINDOW_SEC = (uint32_t)STRIP_DAYS * 86400UL;
// There must be at least this many of them, ...
static const uint8_t DROP_MIN_DAYS = 5;
// ... and the median at least this much, or nothing is said.
static const uint16_t DROP_MIN_USUAL_MIN = 120;

// One day of the strip.
struct DayMark {
  uint32_t end;         // when the day ended: the time of its daily report, UTC seconds
  uint16_t seenMin;     // capped at 0xFFFF, as is the next
  uint16_t sunMin;
  uint16_t maxVTenths;  // the highest panel voltage, in tenths of a volt
  uint16_t bestWTenths; // the best power of one poll, in tenths of a watt (capped at 0xFFFF)
  // The day's profile, as its daily report carried it (setProfile()). All three are zero for a
  // day whose report had none: one of a client without profiles, or whose clock was not set or
  // was behind the half hours it held, after it was set back (Watch::turnTo()). And for a day
  // that the server ended at its note's time, not at the report's own (noteTime()): the server
  // leaves its profile out (its notePanelDay()).
  uint16_t peakWTenths;     // the best half hour's mean power, in tenths of a watt (capped at 0xFFFF)
  uint16_t wattHours;       // the energy into the battery, Wh: each half hour with sun whole
                            // (profileOf()); capped at 0xFFFF
  // What the charger's LOAD output gave in the day, Wh, as its daily report carried it ("use",
  // readDay()): capped at 0xFFFF, and 1 at the least, so that 0 is a day without the figure.
  uint16_t useWh;
  uint8_t prof[SLOTS / 2];  // the level of each half hour, two to a byte (levelAt())
};

inline bool judged(const DayMark &mark) { return mark.seenMin >= JUDGED_SEEN_MIN; }

// A half hour's level in a day's profile: 0 to 9 with sun, the mean power in tenths of the
// day's best half hour, or one of these two.
static const int8_t LEVEL_UNKNOWN = -2;  // polls covered too little of it
static const int8_t LEVEL_NO_SUN = -1;

// In DayMark::prof a half hour takes four bits: 0 for not known, so that a zeroed day has no
// profile, 1 to 10 for the levels 0 to 9, and 11 for no sun.
inline int8_t levelAt(const DayMark &mark, uint8_t slot) {
  const uint8_t both = mark.prof[slot / 2U];
  const uint8_t code = (slot % 2U) == 0 ? (uint8_t)(both & 0x0FU) : (uint8_t)(both >> 4);
  if (code == 0 || code > 11U) {
    return LEVEL_UNKNOWN;
  }
  return code == 11U ? LEVEL_NO_SUN : (int8_t)(code - 1U);
}

inline void setLevel(DayMark *mark, uint8_t slot, int8_t level) {
  uint8_t code = 0;
  if (level == LEVEL_NO_SUN) {
    code = 11;
  } else if (level >= 0 && level <= 9) {
    code = (uint8_t)(level + 1);
  }
  const uint8_t both = mark->prof[slot / 2U];
  mark->prof[slot / 2U] =
      (slot % 2U) == 0 ? (uint8_t)((both & 0xF0U) | code) : (uint8_t)((both & 0x0FU) | (uint8_t)(code << 4));
}

// A level as the character a profile has for it (writeProfile()), and back. False for a character
// that is none of a profile's.
inline char levelChar(int8_t level) {
  if (level == LEVEL_NO_SUN) {
    return PROFILE_NO_SUN;
  }
  return level >= 0 && level <= 9 ? (char)('0' + level) : PROFILE_UNKNOWN;
}

inline bool charLevel(char c, int8_t *level) {
  if (c == PROFILE_UNKNOWN) {
    *level = LEVEL_UNKNOWN;
  } else if (c == PROFILE_NO_SUN) {
    *level = LEVEL_NO_SUN;
  } else if (c >= '0' && c <= '9') {
    *level = (int8_t)(c - '0');
  } else {
    return false;
  }
  return true;
}

// A day with a profile that says something of the panel: its best half hour gave power.
inline bool profiled(const DayMark &mark) { return mark.peakWTenths > 0; }

inline void clearProfile(DayMark *mark) {
  mark->peakWTenths = 0;
  mark->wattHours = 0;
  memset(mark->prof, 0, sizeof(mark->prof));
}

// Whether the day has a profile at all, with or without a best half hour that gave power.
inline bool hasProfile(const DayMark &mark) {
  for (uint8_t i = 0; i < sizeof(mark.prof); ++i) {
    if (mark.prof[i] != 0) {
      return true;
    }
  }
  return false;
}

// Gives a day its profile: `text` is the SLOTS characters of writeProfile(). False, and the day
// left without one, when the text is not that, when no half hour of it is known, or when it has
// a best half hour (`peakWTenths` above 0) and no half hour with sun.
inline bool setProfile(DayMark *mark, const char *text, uint16_t peakWTenths, uint16_t wattHours) {
  clearProfile(mark);
  if (text == nullptr || strlen(text) != SLOTS) {
    return false;
  }
  DayMark read = *mark;
  bool known = false;
  bool sun = false;
  for (uint8_t i = 0; i < SLOTS; ++i) {
    int8_t level = LEVEL_UNKNOWN;
    if (!charLevel(text[i], &level)) {
      return false;
    }
    setLevel(&read, i, level);
    known = known || level != LEVEL_UNKNOWN;
    sun = sun || level >= 0;
  }
  if (!known || (peakWTenths > 0 && !sun)) {
    return false;
  }
  read.peakWTenths = peakWTenths;
  read.wattHours = wattHours;
  *mark = read;
  return true;
}

// The profile's characters back: SLOTS of them and a terminating zero. An empty text for a day
// without a profile.
inline void profileText(const DayMark &mark, char *out) {
  if (!hasProfile(mark)) {
    out[0] = '\0';
    return;
  }
  for (uint8_t i = 0; i < SLOTS; ++i) {
    out[i] = levelChar(levelAt(mark, i));
  }
  out[SLOTS] = '\0';
}

// The profile a daily report carries next to its day (writeProfile()). False, and the day left
// without one, when the report has none or has one this version does not read: the day's other
// figures count all the same.
inline bool readProfile(JsonObjectConst in, DayMark *mark) {
  clearProfile(mark);
  const char *text = in["prof"].as<const char *>();
  if (text == nullptr || !plausibleWatts(in["pk"]) || !plausibleWattHours(in["wh"])) {
    return false;
  }
  return setProfile(mark, text, capped16((uint32_t)(in["pk"].as<float>() * 10.0f + 0.5f)),
                    capped16((uint32_t)(in["wh"].as<float>() + 0.5f)));
}

// The day's minutes of sun per 24 hours covered by polls. For a day that is judged. One at the
// least for a day with any sun (a minute in a day of over 48 hours would round to none, as
// would two in a day of over 96): the texts say "no sun" of a day only when its report has
// none (sunMinutesOf()).
// A day is not always 24 hours. A daily report that goes out late ends a longer day and
// begins a shorter one. The client tries a report that it lacks the memory for over a little
// more than two hours (each try comes a quarter of an hour after the one before was made),
// which makes days of about 26 hours and about 22 (up to an hour less with polls set to an
// hour, as a day lacks the time from its last poll to the report that ends it): the sun of
// the late hours counts to the long day, and where they were dark, the long day shows about
// a thirteenth less here than its sun, and the short one, with a day's sun in 22 hours, about
// an eleventh more: little against the rule for a panel that drops out, which asks for under
// DROP_PERCENT of the usual on DROP_DAYS days. A report can be later than that: the tries
// are not made while the client is in its lowest power state and do not end in its
// solar-only mode, and a report whose hour passes in the lowest power state waits for the
// end of that. The day after a report that was more than four hours late, when the next
// report comes at its hour, has under JUDGED_SEEN_MIN, and is not judged (with polls set to
// an hour, so can the day after one that was more than three hours late). A day that the
// client held over goes out with the next one as one day of 48 hours, and shows the mean of
// the two.
inline uint16_t sunPerDay(const DayMark &mark) {
  if (mark.seenMin == 0) {
    return 0;
  }
  const uint32_t perDay = ((uint32_t)mark.sunMin * 1440UL + mark.seenMin / 2U) / mark.seenMin;
  if (perDay == 0 && mark.sunMin > 0) {
    return 1;
  }
  return perDay > 1440UL ? (uint16_t)1440 : (uint16_t)perDay;
}

// The day's use (DayMark::useWh) per 24 hours covered by polls, Wh, taken as sunPerDay() takes the
// sun: one at the least for a day with the figure, and capped at 0xFFFF. 0 for a day without it,
// and for a day of which polls covered nothing.
inline uint16_t usePerDay(const DayMark &mark) {
  if (mark.useWh == 0 || mark.seenMin == 0) {
    return 0;
  }
  const uint32_t perDay = ((uint32_t)mark.useWh * 1440UL + mark.seenMin / 2U) / mark.seenMin;
  return perDay == 0 ? (uint16_t)1 : capped16(perDay);
}

inline bool darkDay(const DayMark &mark) { return judged(mark) && sunPerDay(mark) < DARK_DAY_SUN_MIN; }

// A day in which the sun was never steady: it had fewer minutes of sun than steady sun takes,
// and a run of sun does not reach from one day into the next (Watch::finishDay()). By the
// minutes as the report has them, not per 24 hours covered: a run of steady sun is as long in a
// day of 20 covered hours as in one of 48. Days like this are the client's alarm's to report,
// which comes when the time without steady sun reaches DARK_ALERT_SEC. A single such day need
// not reach it: with steady sun until shortly before the report that begins it and again
// shortly after the one that ends it (reports made near noon), its 24 hours of polls stay
// under the 26. No alert tells of that day then; the daily email's line and the site page's
// badge do (darkDay()). A day without sun (darkDay()) that had more is not one of these: 10 to
// 29 minutes of steady sun a day keep the alarm off.
// (A day with 10 minutes or more, none of them steady, is not told from one with steady sun: it
// counts as a short day here, while the alarm may tell of it as well.)
inline bool noSteadySun(const DayMark &mark) { return judged(mark) && mark.sunMin < STEADY_SUN_MIN; }

// The day a daily report carries (writeDay()), with its profile when it has one this version
// reads (writeProfile()), and its use when it has that ("use": what the charger's LOAD output gave
// in the day, Wh to tenths, which the client writes only for a day of which every second covered
// by polls had a reading of it). False when `in` is not a day this version reads. `darkHours` is
// 0 unless the client's alarm is on. A use that is not an energy leaves the day without the
// figure, and is no reason to refuse the day, as a profile that is not one is not. A use of
// nothing is kept as 1 Wh, so that the day has the figure (DayMark::useWh).
inline bool readDay(JsonObjectConst in, uint32_t end, DayMark *mark, uint16_t *darkHours) {
  if (!in["seen"].is<uint32_t>() || !in["sun"].is<uint32_t>() || !plausibleVolts(in["vMax"]) ||
      !plausibleWatts(in["wMax"])) {
    return false;
  }
  const uint32_t seen = in["seen"].as<uint32_t>();
  const uint32_t sun = in["sun"].as<uint32_t>();
  if (sun > seen) {
    return false;
  }
  uint16_t dark = 0;
  if (!in["dark"].isNull()) {
    if (!in["dark"].is<uint16_t>()) {
      return false;
    }
    dark = in["dark"].as<uint16_t>();
  }
  // A day too long for its minutes keeps its share of sun, and a minute of it at the least when
  // it had any (sunMinutesOf()).
  uint32_t seenKept = seen;
  uint32_t sunKept = sun;
  if (seen > 0xFFFFUL) {
    sunKept = (uint32_t)(((uint64_t)sun * 0xFFFFULL) / seen);
    if (sunKept == 0 && sun > 0) {
      sunKept = 1;
    }
    seenKept = 0xFFFFUL;
  }
  mark->end = end;
  mark->seenMin = (uint16_t)seenKept;
  mark->sunMin = (uint16_t)sunKept;
  mark->maxVTenths = (uint16_t)(in["vMax"].as<float>() * 10.0f + 0.5f);
  mark->bestWTenths = capped16((uint32_t)(in["wMax"].as<float>() * 10.0f + 0.5f));
  readProfile(in, mark);
  // The use in whole Wh, scaled as the sun is for a day too long for its minutes, so that it
  // keeps its share of the minutes kept (usePerDay()).
  mark->useWh = 0;
  if (plausibleWattHours(in["use"])) {
    uint32_t use = (uint32_t)(in["use"].as<float>() + 0.5f);
    if (seen > 0xFFFFUL) {
      use = (uint32_t)(((uint64_t)use * 0xFFFFULL) / seen);
    }
    mark->useWh = use == 0 ? (uint16_t)1 : capped16(use);
  }
  *darkHours = dark;
  return true;
}

// The last STRIP_DAYS days of a client, the oldest first. Zeroed it is empty, as a global is and
// as `Strip strip{};` makes one: it has no constructor, so that the server can keep it in a struct
// that it clears with memset().
class Strip {
 public:
  void clear() { count_ = 0; }
  uint8_t size() const { return count_; }
  const DayMark &at(uint8_t i) const { return days_[i]; }
  const DayMark *newest() const { return count_ > 0 ? &days_[count_ - 1] : nullptr; }
  // Whether a day with this end is held.
  bool holds(uint32_t end) const {
    for (uint8_t i = 0; i < count_; ++i) {
      if (days_[i].end == end) {
        return true;
      }
    }
    return false;
  }

  // Puts a day where its end puts it. A day with the end of one held is that day again (the
  // server handled its report twice) and replaces it. With STRIP_DAYS held the oldest goes, and a
  // day older than all of them is not taken: false then, and nothing changes.
  bool add(const DayMark &mark) {
    for (uint8_t i = 0; i < count_; ++i) {
      if (days_[i].end == mark.end) {
        days_[i] = mark;
        return true;
      }
    }
    uint8_t pos = count_;
    while (pos > 0 && days_[pos - 1].end > mark.end) {
      --pos;
    }
    if (count_ == STRIP_DAYS) {
      if (pos == 0) {
        return false;
      }
      memmove(&days_[0], &days_[1], (size_t)(pos - 1) * sizeof(DayMark));
      days_[pos - 1] = mark;
      return true;
    }
    memmove(&days_[pos + 1], &days_[pos], (size_t)(count_ - pos) * sizeof(DayMark));
    days_[pos] = mark;
    ++count_;
    return true;
  }

  // The usual minutes of sun in a day: the median of the days held that ended within
  // USUAL_WINDOW_SEC of the newest, were judged and were not days without sun (darkDay(): they
  // had DARK_DAY_SUN_MIN or more per 24 hours covered). 0 with fewer than DROP_MIN_DAYS of them,
  // or with a median under DROP_MIN_USUAL_MIN.
  uint16_t usualSunMin() const {
    uint16_t sorted[STRIP_DAYS];
    uint8_t n = 0;
    const uint32_t newestEnd = count_ > 0 ? days_[count_ - 1].end : 0;
    for (uint8_t i = 0; i < count_; ++i) {
      if (newestEnd - days_[i].end > USUAL_WINDOW_SEC || !judged(days_[i]) || darkDay(days_[i])) {
        continue;
      }
      const uint16_t value = sunPerDay(days_[i]);
      uint8_t pos = n;
      while (pos > 0 && sorted[pos - 1] > value) {
        sorted[pos] = sorted[pos - 1];
        --pos;
      }
      sorted[pos] = value;
      ++n;
    }
    if (n < DROP_MIN_DAYS) {
      return 0;
    }
    const uint16_t median =
        (n % 2U) != 0 ? sorted[n / 2U] : (uint16_t)(((uint32_t)sorted[n / 2U - 1U] + sorted[n / 2U]) / 2U);
    return median >= DROP_MIN_USUAL_MIN ? median : (uint16_t)0;
  }

  // Of the last DROP_OF_DAYS days that were judged, as far as they ended within DROP_WINDOW_SEC
  // of the newest: how many showed less than DROP_PERCENT of `usual` (`shortDays`; `alarmDays` of
  // them cannot have had steady sun, noSteadySun()), and how many showed that much or more
  // (`goodDays`). A day that was not judged is passed over, and is not one of the three; it still
  // takes its time of the 60 hours, so a day before them is not looked at in its place.
  void lastDays(uint16_t usual, uint8_t *shortDays, uint8_t *alarmDays, uint8_t *goodDays) const {
    *shortDays = 0;
    *alarmDays = 0;
    *goodDays = 0;
    if (count_ == 0) {
      return;
    }
    const uint32_t newestEnd = days_[count_ - 1].end;
    uint8_t looked = 0;
    for (int i = (int)count_ - 1; i >= 0 && looked < DROP_OF_DAYS; --i) {
      const DayMark &m = days_[i];
      if (newestEnd - m.end > DROP_WINDOW_SEC) {
        break;
      }
      if (!judged(m)) {
        continue;
      }
      ++looked;
      if ((uint32_t)sunPerDay(m) * 100UL < (uint32_t)usual * DROP_PERCENT) {
        ++*shortDays;
        if (noSteadySun(m)) {
          ++*alarmDays;
        }
      } else {
        ++*goodDays;
      }
    }
  }

 private:
  DayMark days_[STRIP_DAYS];
  uint8_t count_;
};

// ---------------------------------------------------------------------------------------------
// The server's reading of the profiles
// ---------------------------------------------------------------------------------------------
//
// Three things are read from the profiles of the days read (below), and each is said of a panel
// until the days no longer bear it out:
//
//   weak     the panel's best half hour of all the days read is under WEAK_PERCENT of its label,
//            and on WEAK_DAYS of the days at that level the battery took all the panel gave
//            through the middle of the day. Without those days a low best says nothing, even of a
//            weak panel: a battery that fills by mid-morning sets the power itself, and so does
//            one that fills at the day's best, as in fog after the site's use is cut, and whose
//            charger then holds the power flat while the sun goes down (shapeOf()). The days held
//            when a first or a higher rated power was entered are not among the WEAK_DAYS: they
//            may be of a smaller panel than the one now fitted. It ends once the best is not under
//            WEAK_END_PERCENT of the rated power (WEAK_PERCENT, on a day that lowers it), or no
//            rated power is entered. Days with none to read (no profile, or snow on the panel) do
//            not end it, however many come: two weeks of them leave no best, which shows nothing of
//            the panel's power. Once none is read, a day of the two weeks whose best poll gave
//            WEAK_PERCENT shows it, and a lower rated power, which nothing judges then, ends it
//            too. A full battery can keep every day's best under WEAK_END_PERCENT, so weak said of
//            a healthy panel at a light load can stay said for weeks or months (the header's top
//            comment).
//   small    weak is not said, the best is not under WEAK_PERCENT of the rated power, and on
//            SMALL_DAYS of the days that ended within SMALL_WINDOW_SEC of the newest (the last 7)
//            the battery took all the panel gave from morning to evening, and so did not fill. It
//            ends once no more than SMALL_END_DAYS of the last 7 show that and more than
//            SMALL_END_DAYS show the battery filling: at its best the panel gave FILL_PERCENT of
//            the most that any day read gave at that time, or more, then less than that while the
//            sun was still well up, and the sun did not bring it back (fillShown()). Days that show
//            neither do not end it, as they do not begin it, however many come: a client that sends
//            no report while its battery is flat, overcast days, fog until the afternoon, snow on
//            the panel. But once the days read are all under WEAK_PERCENT of the rated power at
//            their best (two weeks of heavy overcast, a glow through snow, or an overcast first
//            day back after a client was away for longer), the best is under that share, as a weak
//            panel's is, and too small ends. Days of sun until about noon and
//            heavy cloud after it show the battery filling though it did not, and on cloudy days a
//            battery that fills once the site's use is cut can show nothing (the header's top
//            comment, "What none of this sees").
//   shade    at the same half hour, on WITNESS_DAYS of the days read, the power was at most
//            NOTCH_PERCENT of what the day gave before and after it. It stays said while
//            SHADE_END_DAYS of them show it (NOTCH_HOLD_PERCENT), and then until a day of sun
//            on which the battery took all the panel gave through the middle of the day gives
//            one of the half hours that last bore it out lit, at three quarters of its shoulder
//            or more (shadeShoulderOf()): days without the sun out then, dimmer ones, and ones
//            on which the battery filled do not end it. Of two shadows at other
//            times of day, such a day takes back the one it gives lit (judge()).
//
// The first two need the panel's label (its rated power, times the number of panels), which a
// person enters with the client's settings; the third does not.
//
// The days read for all three are the days held with a profile that ended in the two weeks up to
// the newest (USUAL_WINDOW_SEC), but of two that ended less than PROFILE_APART_SEC apart only the
// newer one (daysRead()). The strip keeps STRIP_DAYS reports, not two weeks: after a client was
// away for longer, the days from before would be taken for the panel now. Their best would hide a
// panel that failed meanwhile, their envelope fill in the dip of a shadow that came, and their own
// dips count as witnesses of the days since. So the days since are read alone, and what was said
// is held, or ended, by them (judge()). A profile is of the 24 hours before its
// report, so a report that comes sooner after the one before can carry the sun of that one again:
// the hour of the report was moved earlier, or the client's solar-only mode sent a report 20 hours
// after the one before and another at its hour. Counted twice, that sun would say what the days do
// not: too small after four days of it, or "on 8 days of the last week". Two days read that ended
// 20 to 24 hours apart still share up to 4 hours: the hour moved up to 4 hours earlier, a report
// that went out late and the next at its hour, the solar-only mode's report 20 hours after the one
// before. Each is a day for the first two, which read a day's shape, and shade counts a half hour
// of those hours once (shadeSlots()).

// The label's power from a client's settings: their "solarPanel", with "watts" (the rated power
// of one panel) and "count" (how many panels, 1 when it is not given). In watts: each panel's
// power to the nearest tenth of a watt (half up), as the server's page saves it and shows a figure
// written by hand, times the count, in whole tenths, rounded half up. That is the page's own sum
// (batterySizingText()), so the two agree on every label, whatever the figure is held as. A product
// of floats would not: ArduinoJson reads "16.3" as 163 times 0.1f, 16.3000011, and 15 panels of it
// come to 244.50002 W, but the nearest float to 16.3, of a figure held as a double, is 16.2999992,
// and 15 of those come to 244.49998 W: 245 W from the one, 244 W from the other. 0 when no label is
// entered, and for one that is not a power above 0 for a whole number of panels from 1 to
// PANELS_MAX, or that comes to more than WATTS_MAX in all or to under half a watt in all: no label
// to judge against. The other figures of a panel's label that the settings hold (model, Vmp, Imp,
// Voc, Isc) are for the person who reads them, and are not read here. The server's words call this
// figure the panel's rated power ("its rated 140 W" for two panels of 70 W), and never the label's:
// no label shows the total of two panels or more.
static const uint8_t PANELS_MAX = 100;
inline uint16_t labelWatts(JsonVariantConst solarPanel) {
  JsonVariantConst watts = solarPanel["watts"];
  if (!watts.is<double>()) {
    return 0;
  }
  const double each = watts.as<double>();
  uint8_t count = 1;
  JsonVariantConst panels = solarPanel["count"];
  if (!panels.isNull()) {
    if (!panels.is<uint8_t>()) {
      return 0;
    }
    count = panels.as<uint8_t>();
  }
  // A panel of more than a watt over WATTS_MAX is over it however it rounds, and keeps lround() in
  // its range; the limit itself is on the tenths.
  if (count < 1 || count > PANELS_MAX || !(each > 0.0) || !(each <= (double)WATTS_MAX + 1.0)) {
    return 0;
  }
  const uint32_t tenths = (uint32_t)lround(each * 10.0) * count;
  if (tenths > (uint32_t)WATTS_MAX * 10UL) {
    return 0;
  }
  return (uint16_t)((tenths + 5UL) / 10UL);  // 0 for under half a watt in all: no label either
}

// One day's shape. The sun's time on the panel is the half hours from the end of the longest
// stretch without sun, around the clock, to its start. It is read only when it is at least this
// long and every half hour of it is known.
static const uint8_t WINDOW_MIN = 12;
// A first or last half hour of sun at this level or under is dawn or dusk.
static const int8_t EDGE_LEVEL = 1;
// "At the day's best": this many tenths of the best half hour, ...
static const int8_t WORK_LEVEL = 7;
// ... but more than TABLE_PERCENT of the sun's time at TABLE_LEVEL or above is a table and not a
// hill: the battery, not the sun, then set the power.
static const int8_t TABLE_LEVEL = 8;
static const uint8_t TABLE_PERCENT = 60;
// Nor is a day a hill on which the battery filled at its best and the charger then held the power
// (chargerHeld()): after the day's first half hour at 9 tenths, a stretch of half hours within one
// level of each other, all at PLATEAU_LEVEL or above, over which the sun's course (sunCourse())
// fell to PLATEAU_COURSE_PERCENT of what it was where the stretch began. A power that followed
// that course would have fallen as far (not that of a steep panel turned well west of south, which
// stays near its best later: the header's top comment), and within one level, from PLATEAU_LEVEL
// on, the power falls to no less than PLATEAU_LEVEL / (PLATEAU_LEVEL + 2) of its highest, three
// fifths (a level is the power in tenths of the best, rounded down). At 2 tenths that bound is a
// half, with nothing to spare, and in broken cloud a hungry battery's power can hold so (a day of
// rules_sim.py's fortnights).
static const int8_t PLATEAU_LEVEL = 3;
static const uint8_t PLATEAU_COURSE_PERCENT = 50;
static_assert(PLATEAU_LEVEL * 100 > (PLATEAU_LEVEL + 2) * PLATEAU_COURSE_PERCENT,
              "a power that follows the sun cannot stay within one level while its course falls that far");
// A stretch that steps between STEP_LEVEL and the level above it, 6 and 7 tenths, is held once the
// course has fallen to STEP_COURSE_PERCENT: there a power that followed the sun falls to no less
// than STEP_LEVEL / (STEP_LEVEL + 2) of its highest, three quarters, and the bar is five sixths of
// that, as PLATEAU_COURSE_PERCENT is of three fifths. A full battery's float can stay at 7 tenths
// through an overcast winter afternoon and then step down to 6, while the course falls to 58 or
// 59% (in the simulated seasons, a site at 24 V with a light load, where without this rule two or
// three such days said weak of a healthy panel in each of six winters).
static const int8_t STEP_LEVEL = 6;
static const uint8_t STEP_COURSE_PERCENT = 62;
static_assert(STEP_LEVEL * 100 > (STEP_LEVEL + 2) * STEP_COURSE_PERCENT,
              "a power that follows the sun cannot stay within 6 and 7 tenths while its course falls that far");
// Nor where the battery filled at the day's best and the charger, its absorption over, then held
// its float (chargerHeld()): right after the half hours at TABLE_LEVEL or above that run on from
// the day's first at 9 tenths, a stretch of two half hours or more at one level, PLATEAU_LEVEL or
// above, over which the sun's course fell to FLOAT_COURSE_PERCENT of what it was where the stretch
// began. A power that followed the sun would have fallen as far, and at one level, from
// PLATEAU_LEVEL on, the power falls to no less than PLATEAU_LEVEL / (PLATEAU_LEVEL + 1) of its
// highest, three quarters. Over the two half hours before the sun's last the course falls to under
// two thirds, so a float that fills them is seen. The bar is two thirds and not near three quarters
// to leave room for a sun that does not quite keep to the course (in the simulation, 70% took weak
// from one more weak panel and saw no more of the floats). And it is only right after the
// absorption, where a float begins: later on, a hungry battery's power can stay at one level for a
// while under cloud that thins as the sun goes down.
static const uint8_t FLOAT_COURSE_PERCENT = 67;
static_assert(PLATEAU_LEVEL * 100 > (PLATEAU_LEVEL + 1) * FLOAT_COURSE_PERCENT,
              "a power that follows the sun cannot stay at one level while its course falls that far");
// From morning to evening: the later half of the sun's time gave this share of the earlier half.
static const uint8_t ALLDAY_PERCENT = 80;

enum Shape : uint8_t {
  SHAPE_NONE = 0,   // nothing is read from the day's shape
  SHAPE_WHOLE = 1,  // the sun's whole time on the panel is in the profile, from dawn to dusk
  SHAPE_CUT = 2     // its end is, its start is not: the client had no polls when the sun came up
};

struct DayShape {
  Shape kind;
  bool working;  // through the middle of the sun's time the battery took all the panel gave
  bool allDay;   // ... and until evening as well (a whole day only)
};

// `sun` has bit k set for a half hour k with sun. The sun's time: its first half hour into
// *first, and the number of half hours, which run on around the clock from there. 0 without
// any sun, or with sun all around the clock. Of two stretches without sun that are equally
// long, the first from half hour 0 is the night.
inline uint8_t sunSpan(uint64_t sun, uint8_t *first) {
  const uint64_t all = (1ULL << SLOTS) - 1ULL;
  *first = 0;
  sun &= all;
  if (sun == 0 || sun == all) {
    return 0;
  }
  uint8_t bestLen = 0;
  uint8_t bestStart = 0;
  for (uint8_t start = 0; start < SLOTS; ++start) {
    // A stretch without sun starts where the half hour before had sun.
    if (((sun >> start) & 1ULL) != 0 || ((sun >> ((start + SLOTS - 1U) % SLOTS)) & 1ULL) == 0) {
      continue;
    }
    uint8_t n = 0;
    while (((sun >> ((start + n) % SLOTS)) & 1ULL) == 0) {
      ++n;
    }
    if (n > bestLen) {
      bestLen = n;
      bestStart = start;
    }
  }
  *first = (uint8_t)((bestStart + bestLen) % SLOTS);
  return (uint8_t)(SLOTS - bestLen);
}

// The sun's course over a sun's time of n half hours, at half hour k of it: what a clear sun
// gives a panel, to scale, taken as a parabola from dawn to dusk (close to a clear day's sine).
// n * n at the middle, and about half of that a seventh of the way in from either end.
inline uint32_t sunCourse(uint8_t k, uint8_t n) {
  return (uint32_t)(2U * k + 1U) * (uint32_t)(2U * n - 2U * k - 1U);
}

// Whether the charger held the power after the day's best (PLATEAU_LEVEL, STEP_COURSE_PERCENT,
// FLOAT_COURSE_PERCENT):
// `level` has the levels of the sun's time, n half hours of it in their order.
inline bool chargerHeld(const int8_t *level, uint8_t n) {
  uint8_t best = 0;  // the first half hour at 9 tenths
  while (best < n && level[best] != 9) {
    ++best;
  }
  for (uint8_t from = (uint8_t)(best + 1U); from < n; ++from) {
    int8_t low = level[from];
    int8_t high = level[from];
    for (uint8_t to = from; to < n; ++to) {
      if (level[to] < low) {
        low = level[to];
      }
      if (level[to] > high) {
        high = level[to];
      }
      if (high - low > 1 || low < PLATEAU_LEVEL) {
        break;
      }
      const uint8_t bar = (low == STEP_LEVEL && high == STEP_LEVEL + 1) ? STEP_COURSE_PERCENT : PLATEAU_COURSE_PERCENT;
      if (sunCourse(to, n) * 100UL <= sunCourse(from, n) * (uint32_t)bar) {
        return true;
      }
    }
  }
  uint8_t start = best;  // the float's first half hour: the first under TABLE_LEVEL from the best on
  while (start < n && level[start] >= TABLE_LEVEL) {
    ++start;
  }
  if (start < n && level[start] >= PLATEAU_LEVEL) {
    for (uint8_t to = (uint8_t)(start + 1U); to < n && level[to] == level[start]; ++to) {
      if (sunCourse(to, n) * 100UL <= sunCourse(start, n) * (uint32_t)FLOAT_COURSE_PERCENT) {
        return true;
      }
    }
  }
  return false;
}

// A day's shape. A working day: half of the middle third of the sun's time at WORK_LEVEL or above,
// not a table, and no stretch after its best that the charger held (chargerHeld()). All day as
// well: a whole working day whose later half gave ALLDAY_PERCENT of its earlier half. What a day's
// shape cannot tell: the header's top comment, "What none of this sees".
inline DayShape shapeOf(const DayMark &mark) {
  DayShape shape = {SHAPE_NONE, false, false};
  uint64_t sun = 0;
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    if (levelAt(mark, slot) >= 0) {
      sun |= 1ULL << slot;
    }
  }
  uint8_t first = 0;
  const uint8_t n = sunSpan(sun, &first);
  if (n < WINDOW_MIN) {
    return shape;
  }
  int8_t level[SLOTS];  // of the sun's time, in its order; a half hour without sun in it is 0
  for (uint8_t k = 0; k < n; ++k) {
    const int8_t at = levelAt(mark, (uint8_t)((first + k) % SLOTS));
    if (at == LEVEL_UNKNOWN) {
      return shape;
    }
    level[k] = at > 0 ? at : (int8_t)0;
  }
  const bool startSeen =
      levelAt(mark, (uint8_t)((first + SLOTS - 1U) % SLOTS)) == LEVEL_NO_SUN || level[0] <= EDGE_LEVEL;
  const bool endSeen = levelAt(mark, (uint8_t)((first + n) % SLOTS)) == LEVEL_NO_SUN || level[n - 1] <= EDGE_LEVEL;
  if (!endSeen) {
    return shape;
  }
  shape.kind = startSeen ? SHAPE_WHOLE : SHAPE_CUT;
  const uint8_t third = (uint8_t)(n / 3U);
  const uint8_t middle = (uint8_t)(n - 2U * third);
  unsigned atBest = 0;
  for (uint8_t k = third; k < n - third; ++k) {
    if (level[k] >= WORK_LEVEL) {
      ++atBest;
    }
  }
  unsigned top = 0;
  for (uint8_t k = 0; k < n; ++k) {
    if (level[k] >= TABLE_LEVEL) {
      ++top;
    }
  }
  shape.working = atBest * 2U >= middle && top * 100U <= (unsigned)n * TABLE_PERCENT && !chargerHeld(level, n);
  const uint8_t half = (uint8_t)(n / 2U);
  unsigned earlier = 0;
  unsigned later = 0;
  for (uint8_t k = 0; k < half; ++k) {
    earlier += (unsigned)level[k];
    later += (unsigned)level[n - half + k];
  }
  shape.allDay = shape.kind == SHAPE_WHOLE && shape.working && later * 100U >= earlier * ALLDAY_PERCENT;
  return shape;
}

// The days read. "Weak": the best half hour is under this share of the label.
static const uint8_t WEAK_PERCENT = 50;
// Weak stays said until the best of the days read is this share of the rated power, so that a day
// a little over half does not end it, and begin too small in its place, only for weak to be said
// again, with a second email, once that day leaves the two weeks (judge()).
static const uint8_t WEAK_END_PERCENT = 55;
// A day at the panel's level: its best half hour is this share of the best of the days read,
// and, when the day is whole, its energy this share of the most of any day read.
static const uint8_t NEAR_PERCENT = 75;
static const uint8_t NEAR_WH_PERCENT = 85;
static const uint8_t WEAK_DAYS = 3;
static const uint8_t SMALL_DAYS = 5;
static const uint32_t SMALL_WINDOW_SEC = 156UL * 3600UL;
// "Small" stays said until no more than this many of those days are left, and more than this many
// of the last 7 show the battery filling (Reading::fullDays).
static const uint8_t SMALL_END_DAYS = 2;
// A day shows the battery filling (fillShown()) when a half hour at its best gave at least this
// share of the most that any day read gave at that half hour, and a later one, while the sun was
// still well up (BRIGHT_PERCENT), less than this share: the full battery took less than the panel
// gave on other days. Less than NEAR_PERCENT: a lead-acid battery near full already takes less
// than the panel gives, and a day's best half hour can be one of those. The battery that fills on
// a summer morning, while the sun is still low, holds the day's best down to a quarter of the
// days on which it took all, so no share of the best of the days read would do.
static const uint8_t FILL_PERCENT = 60;
// Shade: a half hour at this share of the lower shoulder or under, ...
static const uint8_t NOTCH_PERCENT = 50;
// ... between shoulders of at least this share of the best that any half hour gave, ...
static const uint8_t BRIGHT_PERCENT = 30;
// ... on this many days whose own shoulders are WITNESS_PERCENT of those.
static const uint8_t WITNESS_DAYS = 4;
static const uint8_t WITNESS_PERCENT = 50;
// "Shade" stays said while a half hour has this many such days, ...
static const uint8_t SHADE_END_DAYS = 2;
// ... and the envelope there is at most this share of its lower shoulder. So a day that gave a
// little more than NOTCH_PERCENT there, as one does whose best the battery held down, or one of
// thin haze, and a day that set the shoulder leaving the days read, do not take it back while
// the days that show the dip stand. A clear day without the dip (all of its shoulder there, or
// near it) on which the battery took all the panel gave still ends it at once. Once no half hour
// has such days, the half hours that last bore it out at NOTCH_PERCENT hold it
// (ClientPanel::shadeKept(), shadeSlotsToKeep()) until a day that could show the dip there gives
// one of them lit (shadeSlotsLit()); of two shadows, the half hours of the one it gives lit go,
// and the other's still hold it (shadeSlotsGone(), shadeSlotsHeld()).
static const uint8_t NOTCH_HOLD_PERCENT = 70;
// The shadows held each with a shoulder of its own (shadeRuns(), ClientPanel::shadeShoulders): a
// day shows a shadow gone against the shoulder of that shadow's own half hours, taken when the
// days last showed it (shadeShoulderOf()), and not against a brighter time of day's. From the
// third on they share one, the highest of theirs. No simulated season held more than three at
// once; each takes two bytes of a client's panel on the server.
static const uint8_t SHADE_SHOULDERS = 3;
// For the battery's rules (the margin, judgeBattery()): a sunny day is a whole day of the two weeks
// up to the newest (USUAL_WINDOW_SEC) that was read (daysRead()) and judged, whose best half hour
// is this share of the best of the days read, and, when a label is entered, WEAK_PERCENT of the
// label or more: a panel under that is the weak verdict's to report, and with a label an overcast
// fortnight has no sunny day. The margin gives way to weak (judgeBattery()), so the two are never
// said together. A harvest day is a sunny day on which the battery took all the panel gave from
// morning to evening, so that its energy is the panel's whole day: each half hour with sun counts
// whole in it, at the power that its polls read (profileOf()), so that polls missed through a link
// that fails now and then take nothing from it, as they take nothing from the site's use, which is
// per 24 hours covered (usePerDay()). A battery that is full by early afternoon cuts a sunny day's
// energy back to what it needed. A report that comes less than PROFILE_APART_SEC after a day is
// read in that day's place and is not judged, as it covers less than JUDGED_SEEN_MIN: the sun that
// the two carry is then no sunny day. A day less, and never one counted twice.
static const uint8_t SUNNY_PERCENT = 90;
// The panel's harvest is read with this many harvest days, when they make up at least half of
// the sunny days: where the battery fills on most sunny days the site has a surplus.
static const uint8_t HARVEST_MIN_DAYS = 2;
// Once the margin is said, its harvest is read with this many harvest days, when they make up one
// in HARVEST_END_SHARE of the sunny days or more: one in four. Days that show the panel keeping up
// end it (harvestKeepsUp(): fewer than that). At every count of sunny days that two weeks hold,
// some count of harvest days lies between those that end it and those that begin it
// (HARVEST_MIN_DAYS, and half): among as many sunny days, one harvest day more or less does not end
// it one day for the next to begin it again, which would owe its email a second time. With one in
// three none did at four sunny days: one harvest day ended it, and two began it again. No share
// holds it where the count of sunny days moves as well: five sunny days with one harvest day end
// it, and two days later, as two on which the battery filled have left the two weeks and a harvest
// day has come, four with two begin it again, with a second email.
static const uint8_t HARVEST_END_DAYS = 1;
static const uint8_t HARVEST_END_SHARE = 4;

// What is said of a client's panel and battery (ClientPanel::verdicts), as bits. The first three
// are what the profiles say of the panel (judge()), the rest what the battery's settings say with
// the days (judgeBattery(), below).
static const uint8_t VERDICT_WEAK = 0x01;
static const uint8_t VERDICT_SMALL = 0x02;
static const uint8_t VERDICT_SHADE = 0x04;
static const uint8_t VERDICT_BIG = 0x08;       // a lead-acid battery too big for its panel
static const uint8_t VERDICT_BIG_NEAR = 0x10;  // ... on the big side: a quiet note, words only
static const uint8_t VERDICT_MARGIN = 0x20;    // the panel barely keeps up with the site's use
static const uint8_t VERDICT_BACKUP = 0x40;    // the battery lasts too few days of the site's use
static const uint8_t VERDICT_PANEL = VERDICT_WEAK | VERDICT_SMALL | VERDICT_SHADE;
static const uint8_t VERDICT_BATTERY = VERDICT_BIG | VERDICT_BIG_NEAR | VERDICT_MARGIN | VERDICT_BACKUP;
// What is told: a status, a line of the daily email and an email alert each. The quiet note is
// not: it is in the words of the site page (writeStatus()), and nowhere else.
static const uint8_t VERDICT_TOLD = (uint8_t)((VERDICT_PANEL | VERDICT_BATTERY) & ~VERDICT_BIG_NEAR);
static const uint8_t VERDICT_ALL = VERDICT_PANEL | VERDICT_BATTERY;

// Of two days with a profile that ended less than this apart, only the newer one is read
// (daysRead()). It is as long as a day that is judged lasts at the least (JUDGED_SEEN_MIN), and as
// the days of 20 hours that the dropping out allows for.
static const uint32_t PROFILE_APART_SEC = (uint32_t)JUDGED_SEEN_MIN * 60UL;

// The days held that are read for what the profiles say, as bits (bit i: day i of the strip):
// those that ended in the two weeks up to the newest held, read or not (USUAL_WINDOW_SEC), with a
// profile that says something (profiled()), from the newest back, each one that ended
// PROFILE_APART_SEC or more before the one read after it. Of two closer than that the newer
// one is read: it has the later hours, and the hours that it shares with the older one are the
// same hours. Where the hour of the report was moved later, the older one's own earlier hours go
// unread with it: a day less, and never one counted twice. A day without such a profile is not
// read and keeps no other from it. Two days read that ended 20 to 24 hours apart still share up
// to 4 hours: shade counts a half hour of those once (shadeSlots()).
static_assert(STRIP_DAYS <= 16, "daysRead() has a bit for each day held");
inline uint16_t daysRead(const Strip &strip) {
  uint16_t read = 0;
  if (strip.size() == 0) {
    return read;
  }
  const uint32_t newestEnd = strip.newest()->end;
  bool newer = false;
  uint32_t newerEnd = 0;
  for (int i = (int)strip.size() - 1; i >= 0; --i) {
    const DayMark &m = strip.at((uint8_t)i);
    if (newestEnd - m.end > USUAL_WINDOW_SEC) {
      break;  // the strip is in order of end (Strip::add()): the days before it ended earlier still
    }
    if (!profiled(m) || (newer && newerEnd - m.end < PROFILE_APART_SEC)) {
      continue;
    }
    read = (uint16_t)(read | (1U << i));
    newer = true;
    newerEnd = m.end;
  }
  return read;
}

inline bool isRead(uint16_t read, uint8_t i) { return ((read >> i) & 1U) != 0; }

// A half hour's mean power in a day, for comparing days with one another: 0 without sun, -1
// when not known, and otherwise the middle of its level's band, in units of a twentieth of the
// day's best half hour (which is in tenths of a watt).
inline int32_t slotPower(const DayMark &mark, uint8_t slot) {
  const int8_t level = levelAt(mark, slot);
  if (level == LEVEL_UNKNOWN) {
    return -1;
  }
  if (level == LEVEL_NO_SUN) {
    return 0;
  }
  return (int32_t)(2 * level + 1) * (int32_t)mark.peakWTenths;
}

// The highest slotPower() of the days read (`read`, daysRead()) at each half hour: the most that
// the panel gave there. 0 where none of them had sun.
inline void powerEnvelope(const Strip &strip, uint16_t read, uint32_t *envelope) {
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    envelope[slot] = 0;
    for (uint8_t i = 0; i < strip.size(); ++i) {
      if (!isRead(read, i)) {
        continue;
      }
      const int32_t power = slotPower(strip.at(i), slot);
      if (power > 0 && (uint32_t)power > envelope[slot]) {
        envelope[slot] = (uint32_t)power;
      }
    }
  }
}

// A day that shows the battery filling: a half hour of the sun's time at the day's best (level 9)
// gave at least FILL_PERCENT of the envelope there (powerEnvelope()); a later one gave less than
// FILL_PERCENT of the envelope there while the sun was still well up (the envelope there at least
// BRIGHT_PERCENT of its highest); and from the best to the end of the sun's time the power did
// not come back: no half hour is more than a level above the lowest since. The battery took all
// the panel gave until it was nearly full, then less than the other days had from the same sun,
// and the afternoon's sun did not bring it back. An overcast day does not come near the other
// days at its best, and the power of one with cloud that came and went comes back after it. A
// day of fog until the afternoon, then sun, comes near them at its best and then follows them
// down to the evening: it gave no less. Nor does a day alone show anything, or one of days that
// are all alike: no day gave more after its best. readDays() asks only of whole days that are
// not of the shape of one that the battery took all of from morning to evening
// (DayShape::allDay): such a hill comes down from its best as well, with the sun.
// What a day's power cannot tell (the header's top comment, "What none of this sees"): heavy
// cloud from about noon to the evening after a clear morning gives less, and the sun does not
// bring it back, as after a battery that filled at noon; and a full battery's best half hour is
// its absorption, whose power the battery sets, and cloud in the morning, or the size of the
// panel, can put it where the other days gave far more.
inline bool fillShown(const DayMark &mark, const uint32_t *envelope) {
  uint64_t sun = 0;
  uint32_t top = 0;  // the envelope's highest
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    if (levelAt(mark, slot) >= 0) {
      sun |= 1ULL << slot;
    }
    if (envelope[slot] > top) {
      top = envelope[slot];
    }
  }
  uint8_t first = 0;
  const uint8_t n = sunSpan(sun, &first);
  bool best = false;  // that half hour at the day's best has come
  bool less = false;  // ... and after it one that gave less, while the sun was still well up
  int8_t low = 9;     // the lowest level since the best
  for (uint8_t k = 0; k < n; ++k) {
    const uint8_t slot = (uint8_t)((first + k) % SLOTS);
    const int8_t at = levelAt(mark, slot) > 0 ? levelAt(mark, slot) : (int8_t)0;
    const uint64_t power = slotPower(mark, slot) > 0 ? (uint64_t)slotPower(mark, slot) : 0ULL;
    if (!best) {
      best = at == 9 && power * 100ULL >= (uint64_t)envelope[slot] * FILL_PERCENT;
      continue;
    }
    if ((uint64_t)envelope[slot] * 100ULL >= (uint64_t)top * BRIGHT_PERCENT &&
        power * 100ULL < (uint64_t)envelope[slot] * FILL_PERCENT) {
      less = true;
    }
    if (at < low) {
      low = at;
    } else if (at > low + 1) {
      return false;
    }
  }
  return best && less;
}

// Whether a day's power fell from its best and did not come back, as a full battery's mostly does:
// from the day's first half hour at its best (level 9) to the end of its sun, no half hour more
// than a level above the lowest since. A table, and a fill in the afternoon, fall so; broken cloud
// on a hungry battery does not, as its power comes back after the best with the sun. The days on
// which the battery filled, for the margin's end (harvestKeepsUp()). The power does not always tell
// (the header's top comment, "What none of this sees"): cloud before the best and a steady fall
// after it, or a clear morning and heavy cloud after it, fall so on a hungry battery, and broken
// cloud on a full one does not, as the sun brings its power back up to what the battery takes.
inline bool fellFromBest(const DayMark &mark) {
  uint64_t sun = 0;
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    if (levelAt(mark, slot) >= 0) {
      sun |= 1ULL << slot;
    }
  }
  uint8_t first = 0;
  const uint8_t n = sunSpan(sun, &first);
  bool best = false;  // the first half hour at the day's best has come
  int8_t low = 9;     // the lowest level since
  for (uint8_t k = 0; k < n; ++k) {
    const int8_t level = levelAt(mark, (uint8_t)((first + k) % SLOTS));
    const int8_t at = level > 0 ? level : (int8_t)0;
    if (!best) {
      best = at == 9;
      continue;
    }
    if (at < low) {
      low = at;
    } else if (at > low + 1) {
      return false;
    }
  }
  return best;
}

// What the days read say, before what was said of the panel is taken into account (judge()).
struct Reading {
  uint16_t bestWTenths;    // the best half hour of the days read; 0 without such a day
  uint16_t mostWattHours;  // the most energy of any of them
  uint16_t harvestWh;      // the most energy of the harvest days (SUNNY_PERCENT); 0 without one
  uint16_t polledWTenths;  // the best power of one poll of the days of the two weeks, read or not
  uint8_t profiledDays;    // the days read (daysRead())
  uint8_t workDays;        // days at the panel's level on which it worked through the middle
  uint8_t workDaysSince;   // ... of them, those that ended after readDays()'s `since`
  uint8_t smallDays;       // of the last 7: days at its level on which the battery took all it gave
  uint8_t cutDays;         // ... of them, days without their start
  uint8_t fullDays;        // of the last 7: days that show the battery filling (fillShown())
  uint8_t sunnyDays;       // of the two weeks: sunny days (SUNNY_PERCENT), ...
  uint8_t harvestDays;     // ... and of them, days on which the battery took all the panel gave,
  uint8_t filledDays;      // ... and of the others, days on which it filled (fellFromBest())
  bool below;              // the best is under WEAK_PERCENT of the label
  bool bestWorking;        // a working day gave the best: the panel set it, and not a full battery
  bool weak;
  bool small;
};

// `labelW` is the label's power in watts; 0 when none is entered, and then neither weak nor
// small is read. A day on which the charger held the power after its best (shapeOf()) counts for
// neither, whatever its level: a full battery set its best. It is no harvest day for the margin
// either, and it can show the battery filling (fillShown()). So the best of the days read is the
// panel's own only where a working day gave it (Reading::bestWorking). `since`, a time in UTC
// seconds, only counts the work days that ended after it (judge()'s `raisedAt`).
inline Reading readDays(const Strip &strip, uint16_t labelW, uint32_t since = 0) {
  Reading r;
  memset(&r, 0, sizeof(r));
  if (strip.size() == 0) {
    return r;
  }
  const uint16_t read = daysRead(strip);
  const uint32_t newestEnd = strip.newest()->end;
  for (uint8_t i = 0; i < strip.size(); ++i) {
    const DayMark &m = strip.at(i);
    if (newestEnd - m.end <= USUAL_WINDOW_SEC && m.bestWTenths > r.polledWTenths) {
      r.polledWTenths = m.bestWTenths;
    }
    if (!isRead(read, i)) {
      continue;
    }
    ++r.profiledDays;
    if (m.peakWTenths > r.bestWTenths) {
      r.bestWTenths = m.peakWTenths;
    }
    if (m.wattHours > r.mostWattHours) {
      r.mostWattHours = m.wattHours;
    }
  }
  if (r.profiledDays == 0) {
    return r;
  }
  uint32_t envelope[SLOTS];
  powerEnvelope(strip, read, envelope);
  for (uint8_t i = 0; i < strip.size(); ++i) {
    const DayMark &m = strip.at(i);
    if (!isRead(read, i)) {
      continue;
    }
    const DayShape shape = shapeOf(m);
    if (shape.working && m.peakWTenths == r.bestWTenths) {
      r.bestWorking = true;
    }
    // The battery filling, whatever the day's level: a full battery holds its best and its energy
    // down.
    if (newestEnd - m.end <= SMALL_WINDOW_SEC && shape.kind == SHAPE_WHOLE && !shape.allDay && fillShown(m, envelope)) {
      ++r.fullDays;
    }
    // A sunny day, whatever its energy: one that a full battery cut back counts toward the share.
    if (newestEnd - m.end <= USUAL_WINDOW_SEC && judged(m) && shape.kind == SHAPE_WHOLE &&
        (uint32_t)m.peakWTenths * 100UL >= (uint32_t)r.bestWTenths * SUNNY_PERCENT &&
        (labelW == 0 || (uint32_t)m.peakWTenths * 100UL >= (uint32_t)labelW * 10UL * WEAK_PERCENT)) {
      ++r.sunnyDays;
      if (shape.allDay) {
        ++r.harvestDays;
        if (m.wattHours > r.harvestWh) {
          r.harvestWh = m.wattHours;
        }
      } else if (fellFromBest(m)) {
        ++r.filledDays;
      }
    }
    if (shape.kind == SHAPE_NONE || (uint32_t)m.peakWTenths * 100UL < (uint32_t)r.bestWTenths * NEAR_PERCENT) {
      continue;
    }
    // A day without its start has less energy than a whole one, whatever the panel gave.
    if (shape.kind == SHAPE_WHOLE && (uint32_t)m.wattHours * 100UL < (uint32_t)r.mostWattHours * NEAR_WH_PERCENT) {
      continue;
    }
    if (shape.working) {
      ++r.workDays;
      if (m.end > since) {
        ++r.workDaysSince;
      }
    }
    if (newestEnd - m.end <= SMALL_WINDOW_SEC && (shape.allDay || (shape.kind == SHAPE_CUT && shape.working))) {
      ++r.smallDays;
      if (shape.kind == SHAPE_CUT) {
        ++r.cutDays;
      }
    }
  }
  if (labelW > 0) {
    r.below = (uint32_t)r.bestWTenths * 100UL < (uint32_t)labelW * 10UL * WEAK_PERCENT;
    r.weak = r.below && r.workDays >= WEAK_DAYS;
    r.small = !r.below && r.smallDays >= SMALL_DAYS;
  }
  return r;
}

// The highest slotPower() of a day over `count` half hours from `first` on, around the clock.
// 0 when none of them is known.
inline uint32_t highestPower(const DayMark &mark, uint8_t first, uint8_t count) {
  int32_t highest = 0;
  for (uint8_t k = 0; k < count; ++k) {
    const int32_t power = slotPower(mark, (uint8_t)((first + k) % SLOTS));
    if (power > highest) {
      highest = power;
    }
  }
  return (uint32_t)highest;
}

// The half hour `slot` of the UTC day as the profile of a day that ended at `end` holds it, in
// half hours since 1970 (UTC seconds / SLOT_SEC). A profile holds the SLOTS whole half hours
// before the one its report went out in, so this is the last one at that time of day before the
// report. Two days that ended less than 24 hours apart hold some of the same half hours.
inline uint32_t heldHalf(uint32_t end, uint8_t slot) {
  const uint32_t newest = end / SLOT_SEC - 1U;  // the last whole half hour before the report
  return newest - (newest + SLOTS - slot) % SLOTS;
}

// The half hours with shade, as bits (bit k: the UTC half hour k of the day). The envelope is
// the highest power any day read (daysRead()) gave at each half hour. A half hour of it is a
// notch when it has at most `notchPercent` of its lower shoulder (the highest of the envelope
// before it and after it, within the sun's time), and that shoulder is at least BRIGHT_PERCENT of
// the envelope's top. It counts as shade when at least `minDays` of the days read show it
// themselves: their own shoulders are WITNESS_PERCENT of the envelope's, and at that half hour
// they have at most NOTCH_PERCENT of their lower one. So cloud, which comes at another time each
// day, makes no notch in the envelope, and one cloudy day is not a witness. While shade is said
// the envelope may be up to NOTCH_HOLD_PERCENT there (judge()); the witnesses' own bar stays.
// Two days read that ended 20 to 24 hours apart (daysRead()) hold up to 4 hours of the same half
// hours: the newer day's first ones are the older day's last. A notch there is one day's, and is
// a witness once, when either day shows it (heldHalf()). Either may be the one: in the newer
// day's profile the hours before it are of the next day, which may be no shoulder for it. The
// envelope keeps the higher of the two, which differ only in being rounded each to a level of its
// own day's best; with the newer one alone, the envelope there would change from report to report
// as such a day comes and goes, and shade could end and begin again.
inline uint64_t shadeSlots(const Strip &strip, uint8_t minDays, uint8_t notchPercent = NOTCH_PERCENT) {
  const uint16_t read = daysRead(strip);
  uint32_t envelope[SLOTS];
  powerEnvelope(strip, read, envelope);
  uint32_t top = 0;
  uint64_t lit = 0;
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    if (envelope[slot] > 0) {
      lit |= 1ULL << slot;
    }
    if (envelope[slot] > top) {
      top = envelope[slot];
    }
  }
  uint8_t first = 0;
  const uint8_t n = sunSpan(lit, &first);
  uint64_t shade = 0;
  uint32_t left = 0;  // the highest of the envelope before half hour i of the sun's time
  for (uint8_t i = 1; i + 1 < n; ++i) {
    const uint32_t before = envelope[(first + i - 1U) % SLOTS];
    if (before > left) {
      left = before;
    }
    uint32_t right = 0;
    for (uint8_t j = (uint8_t)(i + 1U); j < n; ++j) {
      const uint32_t after = envelope[(first + j) % SLOTS];
      if (after > right) {
        right = after;
      }
    }
    const uint8_t slot = (uint8_t)((first + i) % SLOTS);
    const uint32_t shoulder = left < right ? left : right;
    if (shoulder * 100UL < top * BRIGHT_PERCENT || envelope[slot] * 100UL > shoulder * notchPercent) {
      continue;
    }
    uint8_t witnesses = 0;
    uint32_t counted = 0;  // the half hour of the last witness: a newer day read may hold it too
    for (uint8_t d = 0; d < strip.size(); ++d) {
      const DayMark &m = strip.at(d);
      if (!isRead(read, d)) {
        continue;
      }
      const int32_t here = slotPower(m, slot);
      if (here < 0) {
        continue;
      }
      const uint32_t dayLeft = highestPower(m, first, i);
      const uint32_t dayRight = highestPower(m, (uint8_t)((first + i + 1U) % SLOTS), (uint8_t)(n - i - 1U));
      const uint32_t dayShoulder = dayLeft < dayRight ? dayLeft : dayRight;
      if (dayLeft * 100UL >= left * WITNESS_PERCENT && dayRight * 100UL >= right * WITNESS_PERCENT &&
          (uint32_t)here * 100UL <= dayShoulder * NOTCH_PERCENT) {
        // The days are in the order of their ends, so those that hold the same half hour come
        // together.
        const uint32_t half = heldHalf(m.end, slot);
        if (witnesses == 0 || half != counted) {
          ++witnesses;
          counted = half;
        }
      }
    }
    if (witnesses >= minDays) {
      shade |= 1ULL << slot;
    }
  }
  return shade;
}

// The half hours to name as shaded while that is said of a panel, as the days read show them:
// those with WITNESS_DAYS witnesses, or, when no half hour has that many any more, those that
// still keep it said. 0 when no half hour keeps it said: the days read can no longer show it, and
// it is held by the half hours that last bore it out (ClientPanel::shadeKept()).
inline uint64_t shadeSlotsToTell(const Strip &strip) {
  const uint64_t firm = shadeSlots(strip, WITNESS_DAYS);
  return firm != 0 ? firm : shadeSlots(strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT);
}

// The half hours that bear shade out while it is said, which ClientPanel::verdictChange() keeps
// with their shoulder to hold it once no day shows it: those with WITNESS_DAYS witnesses, or else
// those with SHADE_END_DAYS, where the envelope is NOTCH_PERCENT of its shoulder or less, as when
// shade began, and not the NOTCH_HOLD_PERCENT that keeps it said. A shallower notch is one that a
// dimmer day half fills (haze, a lower sun), and the shoulder taken with it, once the clear days
// that set the deeper one have left the days read, is a dim day's: an overcast day, under which a
// pole or a tank hardly darkens the panel, could then show the half hour lit (shadeSlotsLit()).
// Kept at that bar, 4 of 200 simulated seasons of a shaded site said shade again that way, with a
// second email, while a day at half the shoulder kept could end the hold; kept at this one, 1 did.
// Now that a day takes three quarters of it, none of the 200 does either way; of 270 more, one
// still does kept at that bar and not at this one, and one does at this one and not at that one,
// each with a shadow that moves with the season.
inline uint64_t shadeSlotsToKeep(const Strip &strip) {
  const uint64_t firm = shadeSlots(strip, WITNESS_DAYS);
  return firm != 0 ? firm : shadeSlots(strip, SHADE_END_DAYS);
}

// The envelope of the days read (`read`, powerEnvelope()) into `envelope`, and the sun's time in
// it as shadeSlots() takes it: the number of its half hours, from *first on.
inline uint8_t shadeSpan(const Strip &strip, uint16_t read, uint32_t *envelope, uint8_t *first) {
  powerEnvelope(strip, read, envelope);
  uint64_t lit = 0;
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    if (envelope[slot] > 0) {
      lit |= 1ULL << slot;
    }
  }
  return sunSpan(lit, first);
}

// The highest shoulder there is, in tenths of a watt: a profile's top level at the highest best
// half hour (slotPower()), 19 twentieths of 65535.
static const uint16_t SHADE_SHOULDER_MAX = (uint16_t)((19UL * 65535UL + 10UL) / 20UL);

// The envelope's lower shoulder at the half hours `halves` (shadeSlots()), as slotPower() gives
// power: the lower of the most that the days read gave before a half hour and the most after it,
// within their sun's time, and the highest of those where there are several. 0 when none of them
// is inside the sun's time of the days read.
inline uint32_t shadeShoulderPower(const Strip &strip, uint64_t halves) {
  uint32_t envelope[SLOTS];
  uint8_t first = 0;
  const uint8_t n = shadeSpan(strip, daysRead(strip), envelope, &first);
  uint32_t highest = 0;
  uint32_t left = 0;  // the highest of the envelope before half hour i of the sun's time
  for (uint8_t i = 1; i + 1 < n; ++i) {
    const uint32_t before = envelope[(first + i - 1U) % SLOTS];
    if (before > left) {
      left = before;
    }
    if (((halves >> ((first + i) % SLOTS)) & 1ULL) == 0) {
      continue;
    }
    uint32_t right = 0;
    for (uint8_t j = (uint8_t)(i + 1U); j < n; ++j) {
      const uint32_t after = envelope[(first + j) % SLOTS];
      if (after > right) {
        right = after;
      }
    }
    const uint32_t shoulder = left < right ? left : right;
    if (shoulder > highest) {
      highest = shoulder;
    }
  }
  return highest;
}

// A shadow's shoulder: shadeShoulderPower() in tenths of a watt, to the nearest, and 1 at the
// least. Of several half hours `halves`, it is the highest of theirs, so that a day must give any
// of them three quarters of that to show it lit (shadeSlotsLit()). Days that did not show the dip
// can set it above every day that did, as a bright morning on one day and a bright afternoon on
// another can. 0 when none of them is inside the sun's time of the days read.
inline uint16_t shadeShoulderOf(const Strip &strip, uint64_t halves) {
  const uint32_t highest = shadeShoulderPower(strip, halves);
  if (highest == 0) {
    return 0;
  }
  // slotPower() is in twentieths of a tenth of a watt: at most 19 x 65535, SHADE_SHOULDER_MAX tenths.
  const uint32_t tenths = (highest + 10U) / 20U;
  return tenths > 0 ? (uint16_t)tenths : (uint16_t)1;
}

// The half hours of `halves` that a day read gives lit where it could have shown the dip there:
// it is a working day (shapeOf()), so that the sun and not the charger set its power; its own
// shoulders there (the highest power before and after, within the sun's time of the days read)
// are both at least WITNESS_PERCENT of `shoulderWTenths`, the shoulder kept (shadeShoulderOf()),
// so that the sun was out then, at least half as bright as that; and the half hour gave at least
// NEAR_PERCENT of the lower of them and of the shoulder kept, where what shaded the panel held
// the days that showed the dip to half or less of their own.
// Haze that half fills a dip, snow on the panel and a day on which the battery filled give none,
// the last even where it filled after that time. Nor does an overcast day under three quarters of
// the shoulder kept: under a grey sky a pole or a tank hardly darkens the panel, so the half hour
// can be as high as its own shoulders while what shades the panel stays. Nor does a day whose
// charger held the battery full from before that time, letting through what the site used at a
// level that the sun's own fall could also give: it reads as a working day (chargerHeld()), and
// its shoulders and the half hour are all the charger's, but under three quarters of the shoulder
// kept.
inline uint64_t shadeSlotsLit(const Strip &strip, uint64_t halves, uint16_t shoulderWTenths) {
  const uint16_t read = daysRead(strip);
  uint32_t envelope[SLOTS];
  uint8_t first = 0;
  const uint8_t n = shadeSpan(strip, read, envelope, &first);
  const uint64_t shoulder = (uint64_t)shoulderWTenths * 20U;  // as slotPower() gives it
  uint64_t lit = 0;
  for (uint8_t d = 0; d < strip.size(); ++d) {
    const DayMark &m = strip.at(d);
    if (!isRead(read, d) || !shapeOf(m).working) {
      continue;
    }
    for (uint8_t i = 1; i + 1 < n; ++i) {
      const uint8_t slot = (uint8_t)((first + i) % SLOTS);
      const int32_t here = slotPower(m, slot);
      if (((halves >> slot) & 1ULL) == 0 || here < 0) {
        continue;
      }
      const uint32_t dayLeft = highestPower(m, first, i);
      const uint32_t dayRight = highestPower(m, (uint8_t)((first + i + 1U) % SLOTS), (uint8_t)(n - i - 1U));
      const uint32_t dayShoulder = dayLeft < dayRight ? dayLeft : dayRight;
      if ((uint64_t)dayShoulder * 100U >= shoulder * WITNESS_PERCENT &&
          (uint64_t)here * 100U >= (uint64_t)dayShoulder * NEAR_PERCENT &&
          (uint64_t)here * 100U >= shoulder * NEAR_PERCENT) {
        lit |= 1ULL << slot;
      }
    }
  }
  return lit;
}

// The half hours of `kept` whose shadow a day read shows gone: each run of them side by side,
// around the clock, of which a day gives a half hour lit (shadeSlotsLit(), against
// `shoulderWTenths`). Half hours side by side are taken for one shadow's, and one of them lit for
// that shadow gone or moved; another shadow, at another time of day, still holds shade (judge()).
inline uint64_t shadeSlotsGone(const Strip &strip, uint64_t kept, uint16_t shoulderWTenths) {
  uint64_t gone = shadeSlotsLit(strip, kept, shoulderWTenths);
  for (;;) {
    // The half hours kept next to one that is gone, half hour SLOTS - 1 next to half hour 0.
    const uint64_t next = (gone << 1 | gone >> (SLOTS - 1U) | gone >> 1 | gone << (SLOTS - 1U)) & kept;
    if ((next & ~gone) == 0) {
      return gone;
    }
    gone |= next;
  }
}

// The half hours of `kept` in runs side by side, around the clock, that neither hold nor touch any
// of `halves`: those of other shadows than the ones there. A run that holds or touches one of them
// is taken for the same shadow's, as it was or moved with the season (shadeSlotsGone()).
inline uint64_t shadeSlotsApart(uint64_t kept, uint64_t halves) {
  uint64_t same = halves;
  for (;;) {
    // The half hours kept next to one of the same shadow's, half hour SLOTS - 1 next to half hour 0.
    const uint64_t next = (same << 1 | same >> (SLOTS - 1U) | same >> 1 | same << (SLOTS - 1U)) & kept;
    if ((next & ~same) == 0) {
      return kept & ~same;
    }
    same |= next;
  }
}

// The shadows of `halves`: its runs of half hours side by side, around the clock, in the order in
// which they begin from half hour 0, into runs[k] as bits, the runs from the SHADE_SHOULDERS-th on
// all in the last. Gives how many of runs[] it filled; the rest are 0.
inline uint8_t shadeRuns(uint64_t halves, uint64_t *runs) {
  const uint64_t all = (1ULL << SLOTS) - 1ULL;
  for (uint8_t k = 0; k < SHADE_SHOULDERS; ++k) {
    runs[k] = 0;
  }
  halves &= all;
  if (halves == all) {
    runs[0] = all;
    return 1;
  }
  uint8_t count = 0;
  for (uint8_t slot = 0; slot < SLOTS; ++slot) {
    // A run begins where the half hour before is not one of `halves`.
    if (((halves >> slot) & 1ULL) == 0 || ((halves >> ((slot + SLOTS - 1U) % SLOTS)) & 1ULL) != 0) {
      continue;
    }
    const uint8_t k = count < SHADE_SHOULDERS ? count : (uint8_t)(SHADE_SHOULDERS - 1U);
    for (uint8_t j = slot; ((halves >> (j % SLOTS)) & 1ULL) != 0; ++j) {
      runs[k] |= 1ULL << (j % SLOTS);
    }
    if (count < SHADE_SHOULDERS) {
      ++count;
    }
  }
  return count;
}

// The half hours of `kept` that still hold shade: those of each shadow (runs[k] of shadeRuns())
// that no day read shows gone against its own shoulder, shoulders[k] (shadeSlotsGone()). None of
// a shadow without a shoulder, and none at all without shoulders.
inline uint64_t shadeSlotsHeld(const Strip &strip, uint64_t kept, const uint16_t *shoulders) {
  if (shoulders == nullptr) {
    return 0;
  }
  uint64_t runs[SHADE_SHOULDERS];
  const uint8_t count = shadeRuns(kept, runs);
  uint64_t held = 0;
  for (uint8_t k = 0; k < count; ++k) {
    if (shoulders[k] != 0) {
      held |= runs[k] & ~shadeSlotsGone(strip, runs[k], shoulders[k]);
    }
  }
  return held;
}

// What the days read say of the panel, given what was said of it before (`said`, bits of
// VERDICT_...). Each stays said a while after the days stop showing it, so that one day that misses
// the rule does not take it back and the next say it again: weak while the best is under
// WEAK_END_PERCENT of the rated power, a little over the half that begins it, or while no day held
// is read (two weeks without a profile, or under snow), which leaves no best to judge it by. Its
// line is WEAK_PERCENT with a rated power lower than `saidLabelW`, the one that the days were last
// judged against (0 when none is given): a change of the settings is judged as the days stand now.
// It ends on a day read at its line or over, or once no rated power is entered. While no day held
// is read it also ends on a day of the two weeks whose best poll gave WEAK_PERCENT
// (Reading::polledWTenths), and with a lower rated power, which may be less than twice what the
// panel gave: nothing judges that then. A higher one keeps it said: what the days showed is less of
// it. A full battery can keep every day's best under WEAK_END_PERCENT, so weak said of a healthy
// panel at a light load can stay said for weeks or months (the header's top comment).
// Weak begins only with WEAK_DAYS work days that ended after `raisedAt`, the end of the newest day
// held when the rated power last rose, from none as from a figure (0 for no such day). A first
// rated power, or a higher one, is also entered after another panel, or a bigger one, is fitted,
// and the days before it are of the panel that was there then. So a rated power entered for the
// first time, or corrected upward, for the same weak panel says weak on the third work day after
// the change, and not at once.
// Small while the best is not under WEAK_PERCENT and either more than SMALL_END_DAYS of the last 7
// days still show it or no more than SMALL_END_DAYS show the battery filling. So days that show
// nothing of the battery (no report, an overcast day, fog until the afternoon, one without a
// profile) do not take too small back, however many come: it is not seen to fill on them, and two
// weeks of them without a day read (no profile, or no sun) leave no best to be under that share. It
// ends with such days only where the days read are all under that share at their best (two weeks of
// heavy overcast, a glow through snow, or an overcast first day back after a client was away for
// longer, which is then all the days read): their best is a weak panel's, which a panel too small
// is not. Days of sun until about noon and heavy cloud after it do take it back, though the battery
// did not fill: they show what a battery that filled shows (fillShown()). Too small is never said
// with weak: a day read between the two lines holds weak, and does not begin too small.
// Shade while a half hour still has SHADE_END_DAYS witnesses (with the envelope there up to
// NOTCH_HOLD_PERCENT of its shoulder), and then while `shadeKept`, the half hours that last bore it
// out (ClientPanel::shadeKept()), holds a shadow that no day read has shown gone: none gave one of
// its half hours lit where it could have shown the dip (shadeSlotsHeld(), against the shadow's own
// shoulder of `shadeShoulders`, the envelope's shoulder there then). So days that do not give the
// shaded hours three quarters of that shoulder, or on which the battery filled, do not take shade
// back: on them the dip need not show, whatever stands in the sun's path. A clear
// day without the dip on which the battery took all the panel gave ends it at once.
// *reading gets readDays()'s result when it is not null.
inline uint8_t judge(uint8_t said, const Strip &strip, uint16_t labelW, Reading *reading = nullptr,
                     uint16_t saidLabelW = 0, uint32_t raisedAt = 0, uint64_t shadeKept = 0,
                     const uint16_t *shadeShoulders = nullptr) {
  const Reading r = readDays(strip, labelW, raisedAt);
  uint8_t now = 0;
  const bool noneShown = r.profiledDays == 0 && labelW >= saidLabelW &&
                         (uint32_t)r.polledWTenths * 100UL < (uint32_t)labelW * 10UL * WEAK_PERCENT;
  const uint8_t endPercent = labelW >= saidLabelW ? WEAK_END_PERCENT : WEAK_PERCENT;
  const bool heldBelow =
      r.profiledDays > 0 && (uint32_t)r.bestWTenths * 100UL < (uint32_t)labelW * 10UL * endPercent;
  if ((r.weak && r.workDaysSince >= WEAK_DAYS) ||
      ((said & VERDICT_WEAK) != 0 && labelW > 0 && (heldBelow || noneShown))) {
    now |= VERDICT_WEAK;
  }
  if ((now & VERDICT_WEAK) == 0 &&
      (r.small || ((said & VERDICT_SMALL) != 0 && labelW > 0 && !r.below &&
                   (r.smallDays > SMALL_END_DAYS || r.fullDays <= SMALL_END_DAYS)))) {
    now |= VERDICT_SMALL;
  }
  const bool shadeSaid = (said & VERDICT_SHADE) != 0;
  const bool shadeShown =
      shadeSlots(strip, shadeSaid ? SHADE_END_DAYS : WITNESS_DAYS, shadeSaid ? NOTCH_HOLD_PERCENT : NOTCH_PERCENT) != 0;
  if (shadeShown || (shadeSaid && shadeSlotsHeld(strip, shadeKept, shadeShoulders) != 0)) {
    now |= VERDICT_SHADE;
  }
  if (reading != nullptr) {
    *reading = r;
  }
  return now;
}

// ---------------------------------------------------------------------------------------------
// The battery against its panel and the site's use
// ---------------------------------------------------------------------------------------------
//
// With the battery's kind, voltage and capacity from the client's settings (Settings), three
// more things are said, read again with every day taken, as what the profiles say is
// (judgeBattery()):
//
//   big       a lead-acid battery too big for its panel: at a clear noon the panel's label charges
//             it at C/21 or slower (chargeRate()), under the C/20 that it needs to fill, and it
//             never quite fills and sulfates. From the settings alone, so it follows them and
//             needs no holding. From NEAR_RATE (NEAR_RATE_FLOODED for a flooded battery) to C/20
//             a quiet note is said instead (VERDICT_BIG_NEAR), which is only words on the site
//             page.
//   margin    the panel barely keeps up: on its best sunny day on which the battery took all it
//             gave, it put back less than MARGIN_TENTHS tenths of a day of the site's use (a
//             lithium battery, which gives back more of its charge, MARGIN_TENTHS_LITHIUM). Once
//             said, it is held through days that show nothing of the harvest (no report,
//             overcast, snow on the panel), and ends when the days show the panel keeping up
//             (harvestKeepsUp()) or a harvest END_TENTHS above the line. Too small and weak say
//             more of such a panel, from what the battery did and from the rated power, so the
//             margin gives way to them.
//   backup    the battery's usable charge lasts less than BACKUP_TENTHS tenths of a day of the
//             site's use.
//
// The last two need the site's use (useOf()), which the client measures on its charger's LOAD
// output: where the TankAlarm draws its power from the battery's posts, the LOAD output has
// nothing of it, and they are not said. On the LOAD output the TankAlarm is behind the charger's
// low voltage disconnect: once said, the two are held through the days that it cuts too short to
// judge (USE_HOLD_SEEN_MIN), which never end them with a use over the floor (USE_FLOOR_MA), and
// their figures are not given meanwhile. A change of the settings that could make one less true
// has it judged on those days' use (cutHoldsThrough()).
// Lead-acid, lithium and a battery of custom thresholds (judged as lead-acid) have them; none and
// LiPo (the Notecard's own cell) do not.

// The most capacity that is read, whole Ah of the whole bank, ...
static const uint16_t BATTERY_AH_MAX = 5000;
// ... and the longest battery model that the config page keeps, in characters. The model is for
// people, and is not read here.
static const uint8_t BATTERY_MODEL_MAX = 40;
// The share of its label that a panel gives at a clear noon: heat, haze, dirt, the wiring and the
// charger take the rest.
static const uint8_t LOSS_PERCENT = 77;
// A 12 V lead-acid battery takes its charge at about 14.5 V, and a 24 V one at twice that: tenths
// of a volt for each 12 V of battery.
static const uint8_t CHARGE_TENTHS_V = 145;
// C/20, a twentieth of the capacity in amps, is the least a lead-acid battery needs to fill (the
// words name it).
static const uint8_t LEAST_RATE = 20;
// C/21 or slower, with the rate rounded as the words give it, is too big: a battery shown at C/20
// is at the line, not under it.
static const uint8_t BIG_RATE = 21;
// From these to C/20 the battery is on the big side. A flooded battery needs more current, to
// stir its acid ...
static const uint8_t NEAR_RATE = 13;
static const uint8_t NEAR_RATE_FLOODED = 11;
// ... and fills well with these or more (the words).
static const uint8_t GOOD_RATE = 12;
static const uint8_t GOOD_RATE_FLOODED = 10;
// The site's use is measured with this many days measured of the last 7 (useOf()): for the
// margin or the backup to begin, and for the site page to show it. ...
static const uint8_t USE_DAYS = 3;
// ... Once either is said, this many keep it said, ...
static const uint8_t USE_END_DAYS = 1;
// ... and with fewer, the days too short to judge that polls covered for this many minutes (a
// quarter of a day) and that have the figure count as well. The use is measured only with the
// TankAlarm on the charger's LOAD output, which puts it behind the charger's low voltage
// disconnect: while the battery is flat the client is off for hours every night, and a restart
// loses what it had not yet copied to flash. Its days are then too short to judge, and they are
// what the backup warns of: they must not end it, nor the margin, only for both to begin again
// with a second email once the battery is back. The use that they carry is the site's, per 24
// hours covered (usePerDay()), but of the hours that they cover: a light on the LOAD output that
// draws most at night, which they leave out, gives them less. So they hold what is said whatever
// use over the floor they give (judgeBattery(), USE_FLOOR_MA: under it, no use is measured, which
// ends it), and that figure of the warning is not given while they hold it alone (marginUse(),
// backupUse()). A week none of whose days polls covered for this long shows nothing of the use, as
// a few hours could give any figure: the client sends such days where its daily report comes a few
// hours after the disconnect lets it back on, and the disconnect cuts it off again before its next
// flash copy. Such a week begins neither, gives no use meanwhile, and holds one said without a use
// (useOf()): what else ends it still does (judgeBattery()). Days covered for this long or more end
// them where none of them has the figure, or theirs is under the floor. Where enough judged days
// have the figure they alone are read, as they are for the begin, so that a week is never read one
// way to end a warning and another to begin it again the next day.
static const uint16_t USE_HOLD_SEEN_MIN = 360;
// A typical day under this mean current, in mA, is no use measured: the LOAD output then has
// nothing of the TankAlarm's on it, and reads its own offset or a light that someone left on. It
// is reckoned at the pack's nominal voltage (useOf()): 0.48 W at 12 V and 0.96 W at 24 V, 11.52
// and 23.04 Wh a day. At 24 V the TankAlarm's own draw, estimated at about 1.2 W and not yet
// checked on a bench, is only a quarter above it: a TankAlarm that draws less there may read as
// no use measured.
static const uint8_t USE_FLOOR_MA = 40;
// The SunSaver MPPT's own draw from the battery, in mA (its datasheet). Neither of its current
// readings sees it, so it is added to the use.
static const uint8_t CHARGER_OWN_MA = 35;
// The margin begins under this many tenths of a day of the site's use: a sunny day should put
// back two days' worth, that day's and a cloudy one's after it, and a lead-acid battery gives back
// about 80% of the charge it takes (2 / 0.8 = 2.5), a lithium one about 95% (2.1).
static const uint8_t MARGIN_TENTHS = 25;
static const uint8_t MARGIN_TENTHS_LITHIUM = 21;
// The backup begins under this many tenths of a day: a run of dark days, snow on the panel or a
// failed panel then flattens the battery before anyone gets there.
static const uint8_t BACKUP_TENTHS = 30;
// The margin and the backup stay said until their figure is this many tenths of a day above
// where they begin, so that a day around the line does not end them and the next say them again.
static const uint8_t END_TENTHS = 3;
// The share of the capacity that may be taken from the battery: half of a lead-acid one, so that
// it lasts, and 80% of a lithium one.
static const uint8_t USABLE_PERCENT = 50;
static const uint8_t USABLE_PERCENT_LITHIUM = 80;

// What a client's settings give the server to judge its panel and battery against
// (readSettings()). Each is 0 where the settings have none of it.
struct Settings {
  uint16_t labelW;      // the panel's label: labelWatts(), W
  uint16_t batteryAh;   // the capacity of the whole bank, 1 to BATTERY_AH_MAX Ah
  uint8_t batteryType;  // BatteryType (TankAlarm_Battery.h), 1 to 8, of a battery that is enabled
  uint8_t nominalV;     // 12 or 24
};

// The settings from a client's config as the server keeps it ("solarPanel" and "batteryConfig"),
// read as the client reads them: a battery is enabled unless "enabled" is false, of the type
// "batteryType" (AGM when it is not a whole number) and of "nominalVoltage" (12 when that is not
// a whole number). A type outside 1 to 8, a voltage other than 12 or 24 and a capacity
// ("capacityAh") that is not a whole number from 1 to BATTERY_AH_MAX are none. A config without
// "batteryConfig" has no battery: the client then takes AGM at 12 V for its alarms, with its
// battery not watched.
inline Settings readSettings(JsonVariantConst config) {
  Settings s;
  memset(&s, 0, sizeof(s));
  s.labelW = labelWatts(config["solarPanel"]);
  JsonVariantConst battery = config["batteryConfig"];
  if (!battery.is<JsonObjectConst>()) {
    return s;
  }
  const bool enabled = !battery["enabled"].is<bool>() || battery["enabled"].as<bool>();
  const int type = battery["batteryType"].is<int>() ? battery["batteryType"].as<int>() : (int)BATTERY_TYPE_AGM;
  if (enabled && type >= (int)BATTERY_TYPE_AGM && type <= (int)BATTERY_TYPE_CUSTOM) {
    s.batteryType = (uint8_t)type;
  }
  const int volts = battery["nominalVoltage"].is<int>() ? battery["nominalVoltage"].as<int>() : 12;
  if (volts == 12 || volts == 24) {
    s.nominalV = (uint8_t)volts;
  }
  JsonVariantConst ah = battery["capacityAh"];
  if (ah.is<uint16_t>() && ah.as<uint16_t>() >= 1 && ah.as<uint16_t>() <= BATTERY_AH_MAX) {
    s.batteryAh = ah.as<uint16_t>();
  }
  return s;
}

inline bool knownVolts(const Settings &s) { return s.nominalV == 12 || s.nominalV == 24; }
inline bool lithiumBattery(const Settings &s) {
  return s.batteryType == BATTERY_TYPE_LIFEPO4 || s.batteryType == BATTERY_TYPE_LI_ION;
}

// Whether the margin and the backup are judged for the battery: lead-acid, lithium or custom, at
// 12 or 24 V.
inline bool batteryRules(const Settings &s) {
  return knownVolts(s) && (batteryIsLeadAcid((BatteryType)s.batteryType) || lithiumBattery(s) ||
                           s.batteryType == BATTERY_TYPE_CUSTOM);
}

// The rate at which the panel's label charges the battery at a clear noon, as C/N: N hours of that
// current would fill the capacity. The current is the label's power at LOSS_PERCENT, at
// CHARGE_TENTHS_V for each 12 V of battery, so N = Ah x 14.5 x V / (12 x 0.77 x W), rounded half
// up, in whole numbers. 0, and nothing judged of the battery's size, unless the battery is
// lead-acid, of 1 to BATTERY_AH_MAX Ah and 12 or 24 V, with a label. (Lithium needs no least
// rate: it does not sulfate, and fills at any. A custom battery's kind is not known.)
// Not the best half hour that the days measured: a battery that fills early holds that down, and
// so do winter and cloud, so the battery would be called too big every winter.
inline uint32_t chargeRate(const Settings &s) {
  if (!batteryIsLeadAcid((BatteryType)s.batteryType) || s.labelW == 0 || s.batteryAh == 0 ||
      s.batteryAh > BATTERY_AH_MAX || !knownVolts(s)) {
    return 0;
  }
  const uint64_t num = 100ULL * CHARGE_TENTHS_V * s.batteryAh * s.nominalV;
  const uint64_t den = 120ULL * LOSS_PERCENT * s.labelW;
  return (uint32_t)((2ULL * num + den) / (2ULL * den));
}

// The panel's current into the battery at a clear noon by its label (chargeRate()), in tenths of
// an amp, rounded down. 0 without a label or a voltage of 12 or 24.
inline uint32_t noonTenths(const Settings &s) {
  if (s.labelW == 0 || !knownVolts(s)) {
    return 0;
  }
  return (12UL * LOSS_PERCENT * s.labelW) / ((uint32_t)CHARGE_TENTHS_V * s.nominalV);
}

// The current of C/k for `ah`, in tenths of an amp, rounded up: what the words ask for is never
// short of it.
inline uint32_t rateTenths(uint16_t ah, uint8_t k) { return k == 0 ? 0 : (10UL * ah + k - 1U) / k; }

// The label's power that charges the battery at C/k at a clear noon (chargeRate()), W, rounded up.
inline uint32_t rateWatts(const Settings &s, uint8_t k) {
  if (k == 0) {
    return 0;
  }
  const uint64_t num = 100ULL * CHARGE_TENTHS_V * s.batteryAh * s.nominalV;
  const uint64_t den = 120ULL * LOSS_PERCENT * k;
  return (uint32_t)((num + den - 1ULL) / den);
}

// A lead-acid battery is on the big side from this rate on, and fills well with that one or more.
inline uint8_t nearRate(const Settings &s) {
  return s.batteryType == BATTERY_TYPE_FLOODED ? NEAR_RATE_FLOODED : NEAR_RATE;
}
inline uint8_t goodRate(const Settings &s) {
  return s.batteryType == BATTERY_TYPE_FLOODED ? GOOD_RATE_FLOODED : GOOD_RATE;
}

// The charger's own draw (CHARGER_OWN_MA) in a day, Wh: 10 at 12 V and 20 at 24 V.
inline uint16_t chargerOwnWh(const Settings &s) {
  return knownVolts(s) ? (uint16_t)(((uint32_t)CHARGER_OWN_MA * s.nominalV * 24UL + 500UL) / 1000UL) : (uint16_t)0;
}

// The use per 24 hours covered (usePerDay()) of each day held that ended within SMALL_WINDOW_SEC
// of the newest, that polls covered for `leastMin` minutes or more and that has the figure, in
// `sorted` (room for STRIP_DAYS), smallest first: how many (useOf()). For a strip that holds a
// day.
inline uint8_t measuredDays(const Strip &strip, uint16_t leastMin, uint16_t *sorted) {
  uint8_t n = 0;
  const uint32_t newestEnd = strip.newest()->end;
  for (uint8_t i = 0; i < strip.size(); ++i) {
    const DayMark &m = strip.at(i);
    if (newestEnd - m.end > SMALL_WINDOW_SEC || m.seenMin < leastMin || m.useWh == 0) {
      continue;
    }
    const uint16_t value = usePerDay(m);
    uint8_t pos = n;
    while (pos > 0 && sorted[pos - 1] > value) {
      sorted[pos] = sorted[pos - 1];
      --pos;
    }
    sorted[pos] = value;
    ++n;
  }
  return n;
}

// Whether a day held that ended within SMALL_WINDOW_SEC of the newest was covered by polls for
// `leastMin` minutes or more, with the figure of the use or without (useOf()). For a strip that
// holds a day.
inline bool coveredDay(const Strip &strip, uint16_t leastMin) {
  const uint32_t newestEnd = strip.newest()->end;
  for (uint8_t i = 0; i < strip.size(); ++i) {
    const DayMark &m = strip.at(i);
    if (newestEnd - m.end <= SMALL_WINDOW_SEC && m.seenMin >= leastMin) {
      return true;
    }
  }
  return false;
}

// The site's use, Wh a day: what the charger's LOAD output gave on a typical day of the last week,
// with the charger's own draw added (chargerOwnWh()). The typical day is the median of the use
// per 24 hours covered (usePerDay()) of the days measured: the days held that ended within
// SMALL_WINDOW_SEC of the newest, were judged and have the figure, at least `minDays` of them
// (for an even number, the mean of the middle two, rounded down). So one odd day, a long download
// or a day at the low voltage disconnect, does not move it. While the margin or the backup is
// said (`holding`) and fewer than `minDays` judged days have the figure, the days that polls
// covered for USE_HOLD_SEEN_MIN count as well. `*shortDays`, when not null, says whether the use
// was read so: such a use holds what is said, and does not judge it (judgeBattery()). Where no day
// of the week was covered for that long, with the figure or without, the week shows nothing of the
// use: 0, and `*nothingShown`, when not null, says so, which judgeBattery() takes as a hold of what
// is said, and not as a use that is not measured. A median under USE_FLOOR_MA at the pack's nominal
// voltage (11.52 Wh a day at 12 V) is no use: the TankAlarm does not draw its power from the LOAD
// output. The use is summed at the battery's own voltage, which is mostly higher: from a battery
// at 13.7 V, as while it charges, an offset of about 35 mA on a LOAD output with nothing on it
// already reaches the floor. That is why the client's README asks for LOAD to read close to 0 A
// with nothing on it, on the bench, before the use is trusted. 0 where the use is not measured,
// which is said in one place below, and for a voltage other than 12 or 24.
inline uint16_t useOf(const Strip &strip, const Settings &s, uint8_t minDays, bool holding = false,
                      bool *shortDays = nullptr, bool *nothingShown = nullptr) {
  uint32_t load = 0;
  bool cut = false;
  bool blind = false;
  if (knownVolts(s) && strip.size() > 0) {
    uint16_t sorted[STRIP_DAYS];
    uint8_t n = measuredDays(strip, JUDGED_SEEN_MIN, sorted);  // the judged days (judged())
    if (holding && n < minDays) {
      n = measuredDays(strip, USE_HOLD_SEEN_MIN, sorted);
      cut = true;
      blind = n == 0 && !coveredDay(strip, USE_HOLD_SEEN_MIN);
    }
    if (n > 0 && n >= minDays) {
      const uint32_t median =
          (n % 2U) != 0 ? sorted[n / 2U] : ((uint32_t)sorted[n / 2U - 1U] + sorted[n / 2U]) / 2U;
      if (median * 1000UL >= (uint32_t)USE_FLOOR_MA * s.nominalV * 24UL) {
        load = median;
      }
    }
  }
  if (shortDays != nullptr) {
    *shortDays = cut && load > 0;
  }
  if (nothingShown != nullptr) {
    *nothingShown = blind;
  }
  // Not measured: nothing that needs the use is said. (Another source of the site's use, such as
  // a figure entered with the settings, would come in here.)
  if (load == 0) {
    return 0;
  }
  return capped16(load + chargerOwnWh(s));
}

// The panel's harvest for the margin: the most energy of the harvest days (Reading::harvestWh),
// when there are HARVEST_MIN_DAYS of them or more, and at least half of the sunny days are. Once
// the margin is said (`said`), HARVEST_END_DAYS of them are enough, when they make up at least
// one in HARVEST_END_SHARE of the sunny days. 0 otherwise: the battery filled on most sunny days,
// or there were too few of them to tell.
inline uint16_t harvestOf(const Reading &r, bool said = false) {
  const uint8_t least = said ? HARVEST_END_DAYS : HARVEST_MIN_DAYS;
  const uint16_t share = said ? HARVEST_END_SHARE : 2U;
  if (r.harvestDays < least || (uint16_t)r.harvestDays * share < (uint16_t)r.sunnyDays) {
    return 0;
  }
  return r.harvestWh;
}

// Whether the days held show the panel keeping up with the site, which ends a margin said that has
// no harvest to read (harvestOf()): the battery filled on HARVEST_MIN_DAYS sunny days or more
// (fellFromBest()), and the harvest days make up less than one in HARVEST_END_SHARE of the sunny
// days. Days that show nothing of the harvest (no report, overcast, snow on the panel: no sunny
// day) leave the margin as it was, and so do sunny days whose power came back after the best, as
// broken cloud's does on a hungry battery or a full one, and a single day on which the battery
// filled.
inline bool harvestKeepsUp(const Reading &r) {
  return r.filledDays >= HARVEST_MIN_DAYS && (uint16_t)r.harvestDays * HARVEST_END_SHARE < (uint16_t)r.sunnyDays;
}

// The battery's usable charge, Wh: its capacity at its voltage, times the share that may be taken
// from it (USABLE_PERCENT, USABLE_PERCENT_LITHIUM; a custom battery as lead-acid), rounded down.
// 0 without rules for it (batteryRules()) or a capacity.
inline uint8_t usablePercentOf(const Settings &s) {
  return lithiumBattery(s) ? USABLE_PERCENT_LITHIUM : USABLE_PERCENT;
}
inline uint32_t usableWh(const Settings &s) {
  if (!batteryRules(s) || s.batteryAh == 0 || s.batteryAh > BATTERY_AH_MAX) {
    return 0;
  }
  return (uint32_t)s.batteryAh * s.nominalV * usablePercentOf(s) / 100UL;
}

// The margin begins under this many tenths of a day (MARGIN_TENTHS).
inline uint8_t marginTenthsOf(const Settings &s) {
  return lithiumBattery(s) ? MARGIN_TENTHS_LITHIUM : MARGIN_TENTHS;
}

// How many days of the site's use `wh` is, in tenths of a day, rounded down, so that a figure
// shown is never at or over the line that it is under. 0 without a use.
inline uint32_t daysTenths(uint32_t wh, uint16_t use) { return use > 0 ? wh * 10UL / use : 0UL; }

// What the battery's settings `s` say with the days held, given what was said before (`said`,
// bits of VERDICT_...), what judge() says of the panel at this day (`panelNow`) and its reading
// of the days (`r`, of judge() with the label of `s`): bits of VERDICT_BATTERY.
// The margin and the backup each stay said a while, as what the profiles say does: with
// USE_END_DAYS measured days, and up to END_TENTHS above where they begin. With none, the days that
// the low voltage disconnect cut too short to judge (USE_HOLD_SEEN_MIN) hold those of `cutHolds`
// (bits of VERDICT_...: both, but on a day that the settings change, those that the change can only
// make more true, cutHoldsThrough()), whatever use over the floor they give; one that they do not
// hold is judged on that use. A week of shorter days shows nothing of the use (useOf()): it begins
// nothing, and holds those of `cutHolds` without a use, and one that it does not hold ends, as
// nothing judges it. Once said, the margin's harvest is read with fewer harvest days (harvestOf()),
// and while none can be read the margin is held, until the days show the panel keeping up
// (harvestKeepsUp()): days that show nothing of the harvest neither begin it nor end it. Whatever
// else they need and no longer have ends them: a battery with rules (batteryRules()), a capacity
// for the backup, a use that is measured where the days show one. Too small and weak end the
// margin too: it gives way to them, as they say more of such a panel.
inline uint8_t judgeBattery(uint8_t said, const Strip &strip, const Settings &s, uint8_t panelNow, const Reading &r,
                            uint8_t cutHolds = VERDICT_MARGIN | VERDICT_BACKUP) {
  uint8_t now = 0;
  const uint32_t rate = chargeRate(s);
  if (rate >= BIG_RATE) {
    now |= VERDICT_BIG;
  } else if (rate >= nearRate(s)) {
    now |= VERDICT_BIG_NEAR;
  }
  if (!batteryRules(s)) {
    return now;
  }
  const bool margin = (said & VERDICT_MARGIN) != 0;
  const uint16_t harvest = harvestOf(r, margin);
  bool marginHeld = false;   // its use read from days cut too short to judge
  bool marginBlind = false;  // ... or none, from a week that shows nothing of it
  const uint16_t useOfMargin =
      useOf(strip, s, margin ? USE_END_DAYS : USE_DAYS, margin, &marginHeld, &marginBlind);
  if ((panelNow & (VERDICT_SMALL | VERDICT_WEAK)) == 0 && marginBlind && (cutHolds & VERDICT_MARGIN) != 0 &&
      !harvestKeepsUp(r)) {
    now |= VERDICT_MARGIN;
  } else if ((panelNow & (VERDICT_SMALL | VERDICT_WEAK)) == 0 && useOfMargin > 0) {
    if (harvest > 0) {
      if ((marginHeld && (cutHolds & VERDICT_MARGIN) != 0) ||
          daysTenths(harvest, useOfMargin) < (uint32_t)marginTenthsOf(s) + (margin ? END_TENTHS : 0U)) {
        now |= VERDICT_MARGIN;
      }
    } else if (margin && !harvestKeepsUp(r)) {
      now |= VERDICT_MARGIN;
    }
  }
  const bool backup = (said & VERDICT_BACKUP) != 0;
  const uint32_t usable = usableWh(s);
  bool backupHeld = false;
  bool backupBlind = false;
  const uint16_t useOfBackup =
      useOf(strip, s, backup ? USE_END_DAYS : USE_DAYS, backup, &backupHeld, &backupBlind);
  if (usable > 0 && ((backupBlind && (cutHolds & VERDICT_BACKUP) != 0) ||
                     (useOfBackup > 0 &&
                      ((backupHeld && (cutHolds & VERDICT_BACKUP) != 0) ||
                       daysTenths(usable, useOfBackup) < (uint32_t)BACKUP_TENTHS + (backup ? END_TENTHS : 0U))))) {
    now |= VERDICT_BACKUP;
  }
  return now;
}

// Of the margin and the backup (VERDICT_MARGIN, VERDICT_BACKUP), those that the days too short to
// judge go on holding (judgeBattery()) on a day that the settings change from `was`, the ones that
// the days were last judged against, to `now`: those that the change can only make more true. The
// days hold them without judging them, so they hold them through such a change only. That is, for
// the backup, a battery of no more usable charge (usableWh()), and for the margin a line no lower
// (marginTenthsOf(): a lithium battery's is lower) at the same rated power, which counts its sunny
// days; and for both, a voltage no lower: a higher one adds to the charger's own draw
// (chargerOwnWh()), and so to the use, and a use under the floor that it raises (USE_FLOOR_MA) is
// none, which ends them. Any other change of a figure that one reads has it judged on the use of
// those days that day, as it was before they held it: a battery of 400 Ah entered while they hold
// the backup ends it.
inline uint8_t cutHoldsThrough(const Settings &was, const Settings &now) {
  uint8_t holds = 0;
  if (now.labelW == was.labelW && now.nominalV >= was.nominalV && marginTenthsOf(now) >= marginTenthsOf(was)) {
    holds |= VERDICT_MARGIN;
  }
  if (now.nominalV >= was.nominalV && usableWh(now) <= usableWh(was)) {
    holds |= VERDICT_BACKUP;
  }
  return holds;
}

// What a day changed (ClientPanel::addDay()), as bits.
static const uint16_t CHANGE_DROP_BEGAN = 0x01;
static const uint16_t CHANGE_DROP_ENDED = 0x02;
static const uint16_t CHANGE_WEAK_BEGAN = 0x04;
static const uint16_t CHANGE_WEAK_ENDED = 0x08;
static const uint16_t CHANGE_SMALL_BEGAN = 0x10;
static const uint16_t CHANGE_SMALL_ENDED = 0x20;
static const uint16_t CHANGE_SHADE_BEGAN = 0x40;
static const uint16_t CHANGE_SHADE_ENDED = 0x80;
static const uint16_t CHANGE_BIG_BEGAN = 0x0100;
static const uint16_t CHANGE_BIG_ENDED = 0x0200;
static const uint16_t CHANGE_MARGIN_BEGAN = 0x0400;
static const uint16_t CHANGE_MARGIN_ENDED = 0x0800;
static const uint16_t CHANGE_BACKUP_BEGAN = 0x1000;
static const uint16_t CHANGE_BACKUP_ENDED = 0x2000;

// The alerts the server still has to send for a panel (ClientPanel::owed). An alert that is said
// once must not be lost when the server cannot send it at that moment, so it is owed, also over
// a restart, until it is sent or there is nothing to say any more. Nor must it go out with a figure
// that a person has since changed in the settings (the panels' rated power, or the battery's
// capacity, type or voltage): one whose verdict reads such a figure waits for the client's next
// day, which judges the days with the new figures and takes it back, or keeps it owed with them.
// Days that hold a verdict without judging it (weak with no day read, judge(); the margin or the
// backup with days cut short alone, cutHoldsThrough()) keep it through a change that can only make
// it more true of the panel and battery they were days of, and with any other it is judged on
// what they give, or ends. A higher rated power is also entered after a bigger panel is fitted, of
// which those days say nothing: weak said of the one before is kept until a day read gives
// WEAK_END_PERCENT of the new rated power. A day of the new panel on which the battery filled need
// not, as its charger set the best. The email then gives no figure of it, only its share of the
// rated power (Reading::bestWorking): only a hold that shapeOf() cannot tell from the sun's fall
// (the header's top comment) puts such a day's best in it as the panel's. (The margin held through
// days that show nothing of the harvest, harvestOf(), is kept through a change of its line as well:
// nothing can judge it until a harvest can be read again.) The alert of kind k is bit 1 << k: the
// server sends them in that order. The quiet note (VERDICT_BIG_NEAR) has none.
static const uint8_t OWED_DROP = 0x01;    // the panel began to drop out
static const uint8_t OWED_WEAK = 0x02;    // ... to look weak
static const uint8_t OWED_SMALL = 0x04;   // ... to look too small
static const uint8_t OWED_SHADE = 0x08;   // ... to look shaded for part of the day
static const uint8_t OWED_BIG = 0x10;     // the battery began to look too big for its panel
static const uint8_t OWED_MARGIN = 0x20;  // the panel began to barely keep up
static const uint8_t OWED_BACKUP = 0x40;  // the battery began to last too few days
static const uint8_t OWED_ALL = OWED_DROP | OWED_WEAK | OWED_SMALL | OWED_SHADE | OWED_BIG | OWED_MARGIN | OWED_BACKUP;
// The kinds of alert, and the verdict that each tells of, none for the dropping out (kind 0).
static const uint8_t ALERT_KINDS = 7;
static const uint8_t VERDICT_OF_ALERT[ALERT_KINDS] = {0,           VERDICT_WEAK,   VERDICT_SMALL, VERDICT_SHADE,
                                                      VERDICT_BIG, VERDICT_MARGIN, VERDICT_BACKUP};
static_assert(OWED_ALL == (1U << ALERT_KINDS) - 1U, "the alert of kind k is owed as the bit 1 << k");

// The kind of the alert owed as `owes`, one of the OWED_...: k for the bit 1 << k.
inline uint8_t alertKind(uint8_t owes) {
  uint8_t kind = 0;
  while ((owes >>= 1) != 0) {
    ++kind;
  }
  return kind;
}

// The one that needs a look first, when several apply: the later here, the sooner.
enum Status : uint8_t {
  STATUS_NONE = 0,      // no day yet
  STATUS_OK = 1,
  STATUS_DROPPING = 2,  // dropping out
  STATUS_DARK_DAY = 3,  // the newest day had under DARK_DAY_SUN_MIN of sun
  STATUS_NO_SUN = 4,    // the client's alarm is on
  STATUS_WEAK = 5,      // these three come after dropping out and before OK
  STATUS_SMALL = 6,
  STATUS_SHADE = 7,
  STATUS_BACKUP = 8,    // these three come after too small and before shade
  STATUS_MARGIN = 9,
  STATUS_BIG = 10
};

// What the server keeps of a client's panel. Zeroed it is empty, and it has no constructor (see
// Strip).
struct ClientPanel {
  Strip strip;
  uint32_t saidAt;       // when the client last said whether its alarm is on, UTC seconds
  uint16_t darkHours;    // ... and for how many hours it then had no steady sun; 0: the alarm is off
  uint16_t usualSunMin;  // while it drops out: the usual sun it is held against; 0 otherwise
  uint32_t dropAt;       // ... and the end of the day that began it, UTC seconds; 0 otherwise
  // The settings that the days were last judged against (Settings), each 0 for none: ...
  uint16_t labelW;       // the label's power, W
  uint16_t batteryAh;    // the battery's capacity, Ah
  uint8_t batteryType;   // its kind (BatteryType)
  uint8_t nominalV;      // its voltage, 12 or 24
  uint8_t owed;          // the alerts still to send (OWED_...), until told()
  uint8_t verdicts;      // what is said of the panel and battery (VERDICT_...), as of the last day taken
  // While a verdict with an alert is said, the end of the day that began it, UTC seconds, as
  // dropAt has it of the dropping out; 0 otherwise (verdictStep()). That of the alert of kind k
  // (OWED_... 1 << k, VERDICT_OF_ALERT[k]) is at k - 1: alertAt().
  uint32_t verdictAt[ALERT_KINDS - 1];
  // The end of the newest day held when the rated power last rose, from none as from a figure, UTC
  // seconds; 0 for no such day. The days up to it begin no weak (judge()).
  uint32_t raisedAt;
  // While shade is said: the half hours that last bore out each shadow (shadeSlotsToKeep(),
  // verdictChange()), but for those of a shadow that a day has shown gone since (shadeSlotsGone()),
  // which hold it through days that cannot show the dip (judge()), as bits of the UTC half hours of
  // the day, the first 32 here and the last 16 next (shadeKept(): so a panel keeps to four bytes'
  // alignment); and for each shadow, a run of them (shadeRuns()), the envelope's lower shoulder
  // there when it was kept (shadeShoulderOf()), in tenths of a watt, 0 past the last.
  // All 0 while shade is not said, and in a file written by hand that says it: it is then held
  // only while its days show it.
  uint32_t shadeEarly;
  uint16_t shadeLate;
  uint16_t shadeShoulders[SHADE_SHOULDERS];

  // The half hours that hold shade, as bits of the UTC half hours of the day; 0 for none.
  uint64_t shadeKept() const { return ((uint64_t)shadeLate << 32) | shadeEarly; }

  // Keeps the half hours `halves` (bits of the UTC half hours of the day) and the shoulders of
  // their shadows, `shoulders` (SHADE_SHOULDERS of them, in tenths of a watt; none for null), to
  // hold shade with.
  void keepShade(uint64_t halves, const uint16_t *shoulders) {
    shadeEarly = (uint32_t)halves;
    shadeLate = (uint16_t)(halves >> 32);
    for (uint8_t k = 0; k < SHADE_SHOULDERS; ++k) {
      shadeShoulders[k] = shoulders != nullptr ? shoulders[k] : (uint16_t)0;
    }
  }

  // While what the alert of kind `kind` (OWED_... 1 << kind) tells of is said, the end of the day
  // that began it (dropAt, verdictAt[]); 0 otherwise. The server makes the alert's email id of it,
  // so that every try at the email has one id (dropChange()).
  uint32_t alertAt(uint8_t kind) const {
    return kind == 0 ? dropAt : kind < ALERT_KINDS ? verdictAt[kind - 1] : 0;
  }

  // What the client says of its alarm at `at`, in an alarm note (or in a daily report, through
  // addDay()): `hours` without steady sun, 0 for none. Something said before what is held is passed
  // over (false). Of two alarm notes of one minute the one that arrives later stands.
  bool say(uint32_t at, uint16_t hours) {
    if (at < saidAt) {
      return false;
    }
    saidAt = at;
    darkHours = hours;
    return true;
  }

  // The settings that the days were last judged against.
  Settings settings() const {
    Settings s;
    s.labelW = labelW;
    s.batteryAh = batteryAh;
    s.batteryType = batteryType;
    s.nominalV = nominalV;
    return s;
  }

  // The day a daily report carries, with what it says of the alarm, and the client's settings as
  // the server has them now (`given`, readSettings(): the panels' rated power and the battery;
  // none when not given). False when the day is not kept: the strip is full, and the day is older
  // than all its days.
  // `changes` gets the CHANGE_... of what the day begins or ends. A beginning is an alert that is
  // owed (OWED_...) until told(); an end takes that back, as there is then nothing to say.
  //
  // The dropping out is looked at for a day that the strip did not hold: the newest, or one that
  // arrives late, older than the newest day held: with it held, the last 3 days may begin or end
  // the dropping out. A day that arrives a second time (a day with the end of one held: the server
  // handled its report twice) replaces the one held and begins or ends no dropping out, whatever
  // arrived between: it was looked at the first time. (Looked at again right after it ended a
  // dropping out, it could begin one at once, against the usual figure of the days held then.)
  // What the profiles say (judge()) is read again for every day that is taken, a late one too,
  // because its words give the figures of the days held as they are now. The same days and
  // settings say the same again, so a day that arrives a second time changes nothing there.
  //
  // What a new day's report says of the alarm is taken when its time is later than what is
  // held, and not at the same time. Both times are whole minutes, and the server may handle an
  // alarm note before a report that the client made first. Of a report and an alarm note of one
  // minute the note therefore stands, whichever arrives first: either it is the later of the
  // two, or the report was made after it and says the same of the alarm. What a late day's
  // report says of the alarm is not taken: it is older than what the newest day's said.
  bool addDay(const DayMark &mark, uint16_t reportedDarkHours, uint16_t *changes,
              const Settings &given = Settings()) {
    *changes = 0;
    const DayMark *held = strip.newest();
    const bool isNew = held == nullptr || mark.end > held->end;
    const bool again = strip.holds(mark.end);
    const uint32_t heldEnd = held != nullptr ? held->end : 0;  // `held` may move with the day taken
    if (!strip.add(mark)) {
      return false;
    }
    if (isNew && mark.end > saidAt) {
      say(mark.end, reportedDarkHours);
    }
    if (!again) {
      *changes = dropChange(mark.end);
    }
    *changes = (uint16_t)(*changes | verdictChange(given, heldEnd, mark.end));
    return true;
  }

  // The dropping out, after a day that was not held (the newest or a late one) and ended at `at`:
  // CHANGE_DROP_BEGAN, CHANGE_DROP_ENDED or 0. The end of the day that begins it is kept while it
  // lasts (dropAt). The server makes the alert's email id of it, so that every try at the email
  // has one id, also after a restart: one before the file was written has the server handle the
  // report again, and the same day then begins it again.
  uint16_t dropChange(uint32_t at) {
    uint8_t shortDays = 0;
    uint8_t alarmDays = 0;
    uint8_t goodDays = 0;
    if (usualSunMin == 0) {
      // With nothing usual yet (0), no day is short.
      const uint16_t usual = strip.usualSunMin();
      strip.lastDays(usual, &shortDays, &alarmDays, &goodDays);
      // Days in which the sun cannot have been steady are the alarm's to report, not this
      // rule's. Every other short day counts, also one with so little sun that it is a day
      // without (darkDay()): the alarm does not come while the sun is steady once a day.
      if (shortDays - alarmDays >= DROP_DAYS) {
        usualSunMin = usual;
        dropAt = at;
        owed |= OWED_DROP;
        return CHANGE_DROP_BEGAN;
      }
      return 0;
    }
    strip.lastDays(usualSunMin, &shortDays, &alarmDays, &goodDays);
    if (goodDays >= DROP_DAYS) {
      usualSunMin = 0;
      dropAt = 0;
      owed &= (uint8_t)~OWED_DROP;
      return CHANGE_DROP_ENDED;
    }
    return 0;
  }

  // What the profiles and the battery's settings say of the days held, against `given`, which are
  // kept as the ones last judged against: the CHANGE_... of what begins and ends. Only figures that
  // the server's file reads back are kept (readClient()); the rules take any other as none, as
  // they take a figure of 0. The quiet note (VERDICT_BIG_NEAR) begins and ends nothing. Days that
  // hold what is said without judging it hold it through a change from the settings held before
  // only where the change can only make it more true of them (judge()'s `saidLabelW`,
  // cutHoldsThrough()). A first rated power, or a higher one, marks the days held, up to
  // `heldEnd`, the end of the newest before the day taken, as days that begin no weak (raisedAt):
  // they may be of a smaller panel than the one now fitted. The day taken ended at `at`: a verdict
  // that it begins keeps that while it is said (verdictStep()).
  uint16_t verdictChange(const Settings &given, uint32_t heldEnd, uint32_t at) {
    const uint8_t before = verdicts;
    const Settings was = settings();
    if (given.labelW > was.labelW) {
      raisedAt = heldEnd;
    }
    labelW = given.labelW;
    batteryAh = given.batteryAh <= BATTERY_AH_MAX ? given.batteryAh : (uint16_t)0;
    batteryType = given.batteryType <= BATTERY_TYPE_CUSTOM ? given.batteryType : (uint8_t)0;
    nominalV = knownVolts(given) ? given.nominalV : (uint8_t)0;
    const Settings held = settings();
    Reading reading;
    const uint8_t panelNow =
        judge(before, strip, held.labelW, &reading, was.labelW, raisedAt, shadeKept(), shadeShoulders);
    verdicts = (uint8_t)(panelNow | judgeBattery(before, strip, held, panelNow, reading, cutHoldsThrough(was, held)));
    // What holds shade: the half hours that bear it out while the days show them, and beside them
    // the half hours kept of other shadows (shadeSlotsApart()) that no day has shown gone since:
    // their days may have left the two weeks first, or been days that could not show them, and
    // nothing has shown that what shades the panel there went. While none bears it out, the half
    // hours kept: as they were of a shadow whose dip the days still show at up to
    // NOTCH_HOLD_PERCENT, and of the others those that no day has shown gone (shadeSlotsHeld()). So
    // a day that shows a shadow gone takes it back, whatever else keeps shade said. Where that is
    // only a dip that the days show and that never bore shade out, nothing may be left kept: those
    // days alone then hold shade, until they leave the two weeks or bear it out. Each shadow keeps
    // a shoulder of its own (shadeShoulderOf()): one that bears shade out, that of the days read
    // now at its half hours (where it is now, if it moved with the season), and one kept beside
    // them, the one it had. So a day shows a shadow gone against its own shoulder, and a shadow at
    // a dimmer time of day is not held to a brighter one's: with one shoulder for all, the
    // highest, simulated winters with a tree at 9:00 and a pole at noon both taken away still said
    // shade at the end in 7 of 10 runs, and with one each in none. Nothing once it is no longer
    // said.
    if ((panelNow & VERDICT_SHADE) == 0) {
      keepShade(0, nullptr);
    } else {
      const uint64_t kept = shadeKept();
      const uint64_t bearing = shadeSlotsToKeep(strip);
      uint64_t next = kept;
      if (bearing != 0) {
        next = bearing | (shadeSlotsApart(kept, bearing) & shadeSlotsHeld(strip, kept, shadeShoulders));
      } else {
        const uint64_t apart = shadeSlotsApart(kept, shadeSlots(strip, SHADE_END_DAYS, NOTCH_HOLD_PERCENT));
        next = (kept & ~apart) | (apart & shadeSlotsHeld(strip, kept, shadeShoulders));
      }
      uint64_t runs[SHADE_SHOULDERS];
      uint64_t keptRuns[SHADE_SHOULDERS];
      const uint8_t count = shadeRuns(next, runs);
      const uint8_t keptCount = shadeRuns(kept, keptRuns);
      uint16_t shoulders[SHADE_SHOULDERS];
      for (uint8_t k = 0; k < SHADE_SHOULDERS; ++k) {
        shoulders[k] = 0;
        if (k >= count) {
          continue;
        }
        // Where runs share a shoulder, the highest of theirs.
        const uint64_t shown = runs[k] & bearing;
        if (shown != 0) {
          shoulders[k] = shadeShoulderOf(strip, shown);
        }
        for (uint8_t j = 0; j < keptCount; ++j) {
          if ((keptRuns[j] & runs[k] & ~bearing) != 0 && shadeShoulders[j] > shoulders[k]) {
            shoulders[k] = shadeShoulders[j];
          }
        }
      }
      keepShade(next, shoulders);
    }
    uint16_t changes = 0;
    changes |= verdictStep(before, OWED_WEAK, CHANGE_WEAK_BEGAN, CHANGE_WEAK_ENDED, at);
    changes |= verdictStep(before, OWED_SMALL, CHANGE_SMALL_BEGAN, CHANGE_SMALL_ENDED, at);
    changes |= verdictStep(before, OWED_SHADE, CHANGE_SHADE_BEGAN, CHANGE_SHADE_ENDED, at);
    changes |= verdictStep(before, OWED_BIG, CHANGE_BIG_BEGAN, CHANGE_BIG_ENDED, at);
    changes |= verdictStep(before, OWED_MARGIN, CHANGE_MARGIN_BEGAN, CHANGE_MARGIN_ENDED, at);
    changes |= verdictStep(before, OWED_BACKUP, CHANGE_BACKUP_BEGAN, CHANGE_BACKUP_ENDED, at);
    return changes;
  }

  // The verdict that the alert `owes` (one of the OWED_... after OWED_DROP) tells of, from what was
  // said `before` the day taken, which ended at `at`, to what is said now: as it begins, the alert
  // is owed and `at` kept (verdictAt[]), `began`; as it ends, both are taken back, `ended`; else 0.
  // As of the dropping out (dropChange()), a report that the server handles again after a restart
  // before the file was written begins it again with the same day, so the email keeps its id.
  uint16_t verdictStep(uint8_t before, uint8_t owes, uint16_t began, uint16_t ended, uint32_t at) {
    const uint8_t kind = alertKind(owes);
    const uint8_t verdict = VERDICT_OF_ALERT[kind];
    const bool was = (before & verdict) != 0;
    const bool is = (verdicts & verdict) != 0;
    if (is && !was) {
      owed |= owes;
      verdictAt[kind - 1] = at;
      return began;
    }
    if (was && !is) {
      owed &= (uint8_t)~owes;
      verdictAt[kind - 1] = 0;
      return ended;
    }
    return 0;
  }

  // The alerts in `what` were sent, or have nobody to go to.
  void told(uint8_t what) { owed &= (uint8_t)~what; }

  Status status() const {
    const DayMark *newest = strip.newest();
    if (darkHours > 0) {
      return STATUS_NO_SUN;
    }
    if (newest == nullptr) {
      return STATUS_NONE;
    }
    if (darkDay(*newest)) {
      return STATUS_DARK_DAY;
    }
    if (usualSunMin > 0) {
      return STATUS_DROPPING;
    }
    if ((verdicts & VERDICT_WEAK) != 0) {
      return STATUS_WEAK;
    }
    if ((verdicts & VERDICT_SMALL) != 0) {
      return STATUS_SMALL;
    }
    if ((verdicts & VERDICT_BACKUP) != 0) {
      return STATUS_BACKUP;
    }
    if ((verdicts & VERDICT_MARGIN) != 0) {
      return STATUS_MARGIN;
    }
    if ((verdicts & VERDICT_BIG) != 0) {
      return STATUS_BIG;
    }
    return (verdicts & VERDICT_SHADE) != 0 ? STATUS_SHADE : STATUS_OK;
  }
};

inline const char *statusName(Status status) {
  switch (status) {
    case STATUS_OK: return "ok";
    case STATUS_DROPPING: return "drop";
    case STATUS_DARK_DAY: return "darkDay";
    case STATUS_NO_SUN: return "noSun";
    case STATUS_WEAK: return "weak";
    case STATUS_SMALL: return "small";
    case STATUS_SHADE: return "shade";
    case STATUS_BACKUP: return "backup";
    case STATUS_MARGIN: return "margin";
    case STATUS_BIG: return "bigBattery";
    default: return "none";
  }
}

// The site's use as what is said of the panel goes by (useOf()): with USE_END_DAYS measured days
// while the margin or the backup is said, which is what keeps them said (with none, days too short
// to judge: USE_HOLD_SEEN_MIN), and with USE_DAYS otherwise. So the use shown is the one that the
// verdict read. 0 when not measured, and while a week that shows nothing of the use holds them.
inline uint16_t siteUse(const ClientPanel &panel) {
  const bool said = (panel.verdicts & (VERDICT_MARGIN | VERDICT_BACKUP)) != 0;
  return useOf(panel.strip, panel.settings(), said ? USE_END_DAYS : USE_DAYS, said);
}

// The site's use as `verdict` (VERDICT_MARGIN or VERDICT_BACKUP) judges it (judgeBattery()): with
// USE_END_DAYS measured days while it is said, and with USE_DAYS otherwise. 0 when not measured,
// and while it is said and the days too short to judge give the use alone: they hold it without
// judging it, and a figure of them could say the opposite of it.
inline uint16_t judgedUse(const ClientPanel &panel, uint8_t verdict) {
  const bool said = (panel.verdicts & verdict) != 0;
  bool held = false;
  const uint16_t use = useOf(panel.strip, panel.settings(), said ? USE_END_DAYS : USE_DAYS, said, &held);
  return held ? (uint16_t)0 : use;
}

// ... of the margin and of the backup. When either is above 0 it is siteUse(), read of the same
// days. While the margin alone is said, siteUse() is the margin's, which fewer days keep: with
// fewer than USE_DAYS of them the backup cannot judge it, and backupUse() is 0.
inline uint16_t marginUse(const ClientPanel &panel) { return judgedUse(panel, VERDICT_MARGIN); }
inline uint16_t backupUse(const ClientPanel &panel) { return judgedUse(panel, VERDICT_BACKUP); }

// The panel's harvest as the margin goes by (harvestOf(), of the days read as `r`): with
// HARVEST_END_DAYS harvest days while the margin is said, as siteUse() reads the use. So the
// figure shown is the one that the verdict used. 0 when it cannot be read.
inline uint16_t panelHarvest(const ClientPanel &panel, const Reading &r) {
  return harvestOf(r, (panel.verdicts & VERDICT_MARGIN) != 0);
}

// The days of the use that the margin judges (marginUse()) that the panel's harvest covers
// (panelHarvest()), in tenths, as the margin judges them, and the days of the use that the backup
// judges (backupUse()) that the battery's usable charge lasts (usableWh()), as the backup does. 0
// when either figure cannot be had: a margin held through days that show nothing of the harvest
// has none, nor has the backup while the margin alone is said with fewer measured days than the
// backup needs, nor has either while days too short to judge hold it alone.
inline uint32_t marginOf(const ClientPanel &panel) {
  return daysTenths(panelHarvest(panel, readDays(panel.strip, panel.labelW)), marginUse(panel));
}
inline uint32_t backupOf(const ClientPanel &panel) { return daysTenths(usableWh(panel.settings()), backupUse(panel)); }

// When the server last heard of the panel, UTC seconds: the end of the newest day, or what the
// client last said of its alarm if that is later. 0 for a panel with nothing in it.
inline uint32_t lastHeard(const ClientPanel &panel) {
  const DayMark *newest = panel.strip.newest();
  const uint32_t dayEnd = newest != nullptr ? newest->end : 0;
  return panel.saidAt > dayEnd ? panel.saidAt : dayEnd;
}

// The time that what status() says stands for, UTC seconds: what the client last said of its
// alarm while that is on, and otherwise the end of the newest day, whose status it then is (a day
// without sun, a dropping out, OK). An alarm note that came after that day does not make the day
// any newer: a client whose daily reports no longer carry the panel's day (they are switched off,
// or do not include the solar block) still sends its alarm notes. For a panel with no day and its
// alarm off, which has no status to tell, it is lastHeard().
inline uint32_t statusAt(const ClientPanel &panel) {
  const DayMark *newest = panel.strip.newest();
  if (panel.darkHours > 0 || newest == nullptr) {
    return lastHeard(panel);
  }
  return newest->end;
}

// What the server has of a panel is old this long after the time it stands for: the daily email
// leaves the panel out once its status is older (statusAt()), and the site page shows its badge
// as old once the server has not heard of it for that long, and a badge of its newest day as old
// once that day ended that long ago (writeStatus()). That a client went quiet is the stale-client
// check's to report, which goes by the client's sensor records: of a client that has none (a
// solar charger and nothing else) only these two tell.
static const uint32_t FRESH_SEC = 48UL * 3600UL;

// Whether what status() says is recent enough to be told as the panel's state now. `now` is the
// server's clock, 0 when it has none: then nothing counts as old.
inline bool fresh(const ClientPanel &panel, double now) {
  return now <= 0.0 || now - (double)statusAt(panel) <= (double)FRESH_SEC;
}

// In a full table of panels: whether `held`, the panel that the server heard of longest ago,
// gives way to a client that the table does not hold and that the server hears of at `at`: the
// end of the day that the client's daily report carries. It does when the server had not heard
// of it for more than FRESH_SEC before that. A panel that still reports keeps its days.
// For a client's alarm note the server gives 0 as `at`, at which no panel gives way. It takes
// the alarm notes ahead of the daily reports that wait, so after a day or more without a link
// an alarm note would be held against a table that those reports had not yet brought up to
// date, and a panel whose reports were among them would give way.
// The rule cannot tell a silence of every panel at once from panels that went quiet. After more
// than FRESH_SEC in which the server heard of none of them (a route that failed, a carrier that
// was down for every site), all count as quiet: the first report of a client that the table
// does not hold then takes a place, and the panel that gave way can take the next one's with
// its own report, on through that day's reports.
// Were the one heard of longest ago to give way whatever its age, a single note of one client
// too many would take the place of the panel whose report is due next, that panel's report the
// place of the one due after it, and so on: within a day every panel would have lost its days.
inline bool givesWayTo(const ClientPanel &held, uint32_t at) {
  const uint32_t heard = lastHeard(held);
  return at > heard && at - heard > FRESH_SEC;
}

// The time a note of the client stands for, UTC seconds: its own ("t", the client's clock to the
// minute), unless that is no time or is more than CLOCK_AHEAD_SEC ahead of the reference, which
// is the time the note reached Notehub, or the server's clock for a note without one (0: no
// reference). Then it is the note's time at Notehub. Both stay the same when the server handles
// a note twice, so that a day then replaces itself. 0 when neither is a time. (A report that
// reaches the server twice comes in two notes, each with its own time: see ReportsTaken.)
static const double CLOCK_AHEAD_SEC = 600.0;

inline uint32_t noteTime(double reported, double noteEpoch, double serverNow) {
  const double reference = noteEpoch > 0.0 ? noteEpoch : serverNow;
  if (isTime(reported) && (reference <= 0.0 || reported <= reference + CLOCK_AHEAD_SEC)) {
    return (uint32_t)reported;
  }
  return isTime(noteEpoch) ? (uint32_t)noteEpoch : 0;
}

// A daily report that reaches the server twice. Notehub's route from the clients to the server
// (Route #1) passes the body of a client's note on, as it is, into a note of the server's own.
// When Notehub repeats a call to it that did not answer in time but had added the note (the
// route's automatic reroute on failure), or the call is sent again by hand from the route's log,
// the server gets a second note of the report, with a time of its own. A report that has a time
// of its own that the server takes (noteTime()) gives its day the same end in both notes, and
// the day replaces itself. One without, from a client whose clock is not set or is too far
// ahead, has the time of each note: its day would be kept twice, and a short day could count
// twice toward a dropping out. So the server knows a report by its body. It keeps the hashes
// (reportHash()) of the last REPORTS_TAKEN_MAX reports whose day it took into its table of
// panels, in RAM, and a report whose body is among them brings no day. Nor does one whose day
// waits for the file of panel days: the day holds its report's hash (Arrival::report,
// Arrivals::holdsReport()) until it is taken in its turn. One whose day was not taken (its client
// found no place in a full table, say, also in its turn after it waited, or its day gave way
// among more than wait) is not among them: when it comes again it is handled again, and may find
// room made since.
// What that cannot tell: a report sent again after REPORTS_TAKEN_MAX others were taken (each
// client sends one a day, so with every client of a full table, more than a day later), or
// after the server started again, is a day of its own once more. Two notes with the same body
// are one report: when the client did send it twice (the day is then the same), and also when
// the reports of two days from a client without a clock are the same in every figure, which
// only chance does, as a report holds the battery's voltage, the signal's strength and more.
// The second day is then not kept. And two reports that differ have the same hash about once
// in four billion: the second one's day is then not kept either, as the day of a report lost
// on the way is not.
static const uint8_t REPORTS_TAKEN_MAX = 32;

// FNV-1a, 32 bits, of what ArduinoJson writes of a note's body: ArduinoJson writes to any type
// that has these two write()s.
struct ReportHasher {
  uint32_t hash;
  size_t write(uint8_t c) {
    hash = (uint32_t)((hash ^ c) * 16777619u);
    return 1;
  }
  size_t write(const uint8_t *s, size_t n) {
    for (size_t i = 0; i < n; ++i) {
      write(s[i]);
    }
    return n;
  }
};

inline uint32_t reportHash(JsonVariantConst report) {
  ReportHasher hasher = {2166136261u};
  serializeJson(report, hasher);
  return hasher.hash;
}

// The hashes of the last REPORTS_TAKEN_MAX reports whose day was taken. Zeroed it is empty, and
// it has no constructor (see Strip).
class ReportsTaken {
 public:
  void clear() {
    count_ = 0;
    next_ = 0;
  }
  bool has(uint32_t hash) const {
    for (uint8_t i = 0; i < count_; ++i) {
      if (held_[i] == hash) {
        return true;
      }
    }
    return false;
  }
  // With REPORTS_TAKEN_MAX held, `hash` takes the place of the oldest.
  void add(uint32_t hash) {
    held_[next_] = hash;
    next_ = (uint8_t)((next_ + 1) % REPORTS_TAKEN_MAX);
    if (count_ < REPORTS_TAKEN_MAX) {
      ++count_;
    }
  }

 private:
  uint32_t held_[REPORTS_TAKEN_MAX];
  uint8_t count_;
  uint8_t next_;
};

// ---------------------------------------------------------------------------------------------
// The server's JSON
// ---------------------------------------------------------------------------------------------
//
// A client's panel in its line of the server's file of panel days (writeClientLine()): an array,
//   [version, usualSunMin, darkHours, saidAt, owed, dropAt, verdicts, labelW, batteryAh,
//    batteryType, nominalV, raisedAt, shadeKept, shadeShoulders, then the six of verdictAt, then
//    for each day: end, seenMin, sunMin, maxVTenths, bestWTenths, peakWTenths, wattHours,
//    "its profile", useWh]
// with shadeKept the half hours that hold shade as one number (ClientPanel::shadeKept(): bit k for
// the UTC half hour k), shadeShoulders their shadows' shoulders as one number, 16 bits each from
// the lowest (ClientPanel::shadeShoulders), the profile as writeProfile() has it, and an empty text
// for a day without one. 1611 characters at the most (testSizes()), and one more where a line read
// from a file gave a usual sun over a day's 1440 minutes, which the server keeps and writes back.
// An array, not objects, because the server writes the lines of up to 20 clients from one buffer.
//
// A line of version 1 is read as well. The firmware before the profiles wrote it: a head of the
// first six, and for each day the first five. It has no verdicts, no battery figures, no rise of
// the rated power, no half hours that hold shade and no use, which are then none.
static const uint8_t CLIENT_VERSION = 2;
static const size_t CLIENT_HEAD = 20;
static const size_t CLIENT_PER_DAY = 9;
static const uint8_t CLIENT_VERSION_1 = 1;
static const size_t CLIENT_HEAD_1 = 6;
static const size_t CLIENT_PER_DAY_1 = 5;
static const size_t CLIENT_JSON_MAX = 1616;

inline bool empty(const ClientPanel &panel) {
  return panel.strip.size() == 0 && panel.darkHours == 0 && panel.saidAt == 0;
}

inline void writeClient(const ClientPanel &panel, JsonArray out) {
  out.add(CLIENT_VERSION);
  out.add(panel.usualSunMin);
  out.add(panel.darkHours);
  out.add(panel.saidAt);
  out.add(panel.owed);
  out.add(panel.dropAt);
  out.add(panel.verdicts);
  out.add(panel.labelW);
  out.add(panel.batteryAh);
  out.add(panel.batteryType);
  out.add(panel.nominalV);
  out.add(panel.raisedAt);
  out.add(panel.shadeKept());
  uint64_t shoulders = 0;
  for (uint8_t k = 0; k < SHADE_SHOULDERS; ++k) {
    shoulders |= (uint64_t)panel.shadeShoulders[k] << (16U * k);
  }
  out.add(shoulders);
  for (uint8_t k = 0; k + 1U < ALERT_KINDS; ++k) {
    out.add(panel.verdictAt[k]);
  }
  for (uint8_t i = 0; i < panel.strip.size(); ++i) {
    const DayMark &m = panel.strip.at(i);
    out.add(m.end);
    out.add(m.seenMin);
    out.add(m.sunMin);
    out.add(m.maxVTenths);
    out.add(m.bestWTenths);
    out.add(m.peakWTenths);
    out.add(m.wattHours);
    char text[SLOTS + 1];
    profileText(m, text);
    out.add(text);  // copied: `text` is a char array, not a string that stays
    out.add(m.useWh);
  }
}

// False, and the panel left empty, when `in` is not what writeClient() writes, now or as
// version 1. A line of version 2 as the firmware wrote it before the battery figures (a head of
// seven, and eight for each day), before the rise of the rated power and the half hours that hold
// shade (a head of ten), or before the days that began the dropping out and the verdicts (a head of
// thirteen), is not one, nor a line of version 1 before the day that began the dropping out (a
// head of five): that firmware was never released.
inline bool readClient(JsonArrayConst in, ClientPanel *panel) {
  memset(panel, 0, sizeof(*panel));
  const size_t size = in.size();
  if (size == 0 || !in[0].is<int>()) {
    return false;
  }
  const int version = in[0].as<int>();
  if (version != CLIENT_VERSION && version != CLIENT_VERSION_1) {
    return false;
  }
  const bool first = version == CLIENT_VERSION_1;
  const size_t head = first ? CLIENT_HEAD_1 : CLIENT_HEAD;
  const size_t perDay = first ? CLIENT_PER_DAY_1 : CLIENT_PER_DAY;
  if (size < head || (size - head) % perDay != 0 || (size - head) / perDay > STRIP_DAYS) {
    return false;
  }
  if (!in[1].is<uint16_t>() || !in[2].is<uint16_t>() || !in[3].is<uint32_t>() || !in[4].is<uint8_t>() ||
      !in[5].is<uint32_t>()) {
    return false;
  }
  ClientPanel read;
  memset(&read, 0, sizeof(read));
  read.usualSunMin = in[1].as<uint16_t>();
  read.darkHours = in[2].as<uint16_t>();
  read.saidAt = in[3].as<uint32_t>();
  read.owed = in[4].as<uint8_t>();
  read.dropAt = in[5].as<uint32_t>();
  if (!first) {
    if (!in[6].is<uint8_t>() || !in[7].is<uint16_t>() || !in[8].is<uint16_t>() || !in[9].is<uint8_t>() ||
        !in[10].is<uint8_t>() || !in[11].is<uint32_t>()) {
      return false;
    }
    read.verdicts = in[6].as<uint8_t>();
    read.labelW = in[7].as<uint16_t>();
    read.batteryAh = in[8].as<uint16_t>();
    read.batteryType = in[9].as<uint8_t>();
    read.nominalV = in[10].as<uint8_t>();
    read.raisedAt = in[11].as<uint32_t>();
    // The battery figures as verdictChange() keeps them.
    if (read.batteryAh > BATTERY_AH_MAX || read.batteryType > BATTERY_TYPE_CUSTOM ||
        (read.nominalV != 0 && !knownVolts(read.settings()))) {
      return false;
    }
    if (!in[12].is<uint64_t>() || !in[13].is<uint64_t>()) {
      return false;
    }
    // The half hours that hold shade as verdictChange() keeps them: half hours of a day, only while
    // shade is said, with a shoulder for each of their shadows (shadeRuns()) and none past the
    // last, each up to the highest there is.
    static_assert(SHADE_SHOULDERS * 16U <= 48U, "the shoulders are one number of 15 digits at the most");
    const uint64_t kept = in[12].as<uint64_t>();
    const uint64_t packed = in[13].as<uint64_t>();
    if ((kept >> SLOTS) != 0 || (packed >> (16U * SHADE_SHOULDERS)) != 0 ||
        (kept != 0 && (read.verdicts & VERDICT_SHADE) == 0)) {
      return false;
    }
    uint64_t runs[SHADE_SHOULDERS];
    const uint8_t count = shadeRuns(kept, runs);
    uint16_t shoulders[SHADE_SHOULDERS];
    for (uint8_t k = 0; k < SHADE_SHOULDERS; ++k) {
      shoulders[k] = (uint16_t)(packed >> (16U * k));
      if ((shoulders[k] != 0) != (k < count) || shoulders[k] > SHADE_SHOULDER_MAX) {
        return false;
      }
    }
    read.keepShade(kept, shoulders);
    for (uint8_t k = 0; k + 1U < ALERT_KINDS; ++k) {
      if (!in[14U + k].is<uint32_t>()) {
        return false;
      }
      read.verdictAt[k] = in[14U + k].as<uint32_t>();
    }
  }
  // Only the alerts and verdicts this version knows, ...
  if ((read.owed & (uint8_t)~OWED_ALL) != 0 || (read.verdicts & (uint8_t)~VERDICT_ALL) != 0) {
    return false;
  }
  // ... an alert only while what it tells of is said, ...
  if (((read.owed & OWED_DROP) != 0 && read.usualSunMin == 0) ||
      ((read.owed & OWED_WEAK) != 0 && (read.verdicts & VERDICT_WEAK) == 0) ||
      ((read.owed & OWED_SMALL) != 0 && (read.verdicts & VERDICT_SMALL) == 0) ||
      ((read.owed & OWED_SHADE) != 0 && (read.verdicts & VERDICT_SHADE) == 0) ||
      ((read.owed & OWED_BIG) != 0 && (read.verdicts & VERDICT_BIG) == 0) ||
      ((read.owed & OWED_MARGIN) != 0 && (read.verdicts & VERDICT_MARGIN) == 0) ||
      ((read.owed & OWED_BACKUP) != 0 && (read.verdicts & VERDICT_BACKUP) == 0)) {
    return false;
  }
  // ... the day that began what an alert tells of while it is said, and none otherwise
  // (dropChange(), verdictStep()), ...
  for (uint8_t kind = 0; kind < ALERT_KINDS; ++kind) {
    const bool said = kind == 0 ? read.usualSunMin != 0 : (read.verdicts & VERDICT_OF_ALERT[kind]) != 0;
    if (said != (read.alertAt(kind) != 0)) {
      return false;
    }
  }
  // ... weak or too small only against a label, and never both (judge()), ...
  const uint8_t againstLabel = (uint8_t)(read.verdicts & (VERDICT_WEAK | VERDICT_SMALL));
  if (againstLabel != 0 && (read.labelW == 0 || againstLabel == (VERDICT_WEAK | VERDICT_SMALL))) {
    return false;
  }
  // ... and of the battery only what its figures can say (judgeBattery()): too big or on the big
  // side, never both, and only of a battery with a rate; the margin and the backup only of a
  // battery with rules, and the backup only with a capacity. The margin never goes with too small
  // or weak, which it gives way to: a margin held through days without a sunny day can meet weak.
  const Settings held = read.settings();
  const uint8_t big = (uint8_t)(read.verdicts & (VERDICT_BIG | VERDICT_BIG_NEAR));
  if (big != 0 && (big == (VERDICT_BIG | VERDICT_BIG_NEAR) || chargeRate(held) == 0)) {
    return false;
  }
  if ((read.verdicts & (VERDICT_MARGIN | VERDICT_BACKUP)) != 0 && !batteryRules(held)) {
    return false;
  }
  if (((read.verdicts & VERDICT_MARGIN) != 0 && (read.verdicts & (VERDICT_WEAK | VERDICT_SMALL)) != 0) ||
      ((read.verdicts & VERDICT_BACKUP) != 0 && held.batteryAh == 0)) {
    return false;
  }
  uint32_t before = 0;
  for (size_t i = head; i < size; i += perDay) {
    if (!in[i].is<uint32_t>() || !in[i + 1].is<uint16_t>() || !in[i + 2].is<uint16_t>() ||
        !in[i + 3].is<uint16_t>() || !in[i + 4].is<uint16_t>()) {
      return false;
    }
    DayMark m;
    memset(&m, 0, sizeof(m));
    m.end = in[i].as<uint32_t>();
    m.seenMin = in[i + 1].as<uint16_t>();
    m.sunMin = in[i + 2].as<uint16_t>();
    m.maxVTenths = in[i + 3].as<uint16_t>();
    m.bestWTenths = in[i + 4].as<uint16_t>();
    // The days are written the oldest first, each with an end of its own.
    if (m.end <= before || m.sunMin > m.seenMin || m.maxVTenths > (uint16_t)(VOLTS_MAX * 10.0f)) {
      return false;
    }
    if (!first) {
      if (!in[i + 5].is<uint16_t>() || !in[i + 6].is<uint16_t>() || !in[i + 7].is<const char *>() ||
          !in[i + 8].is<uint16_t>()) {
        return false;
      }
      m.useWh = in[i + 8].as<uint16_t>();
      const uint16_t peakWTenths = in[i + 5].as<uint16_t>();
      const uint16_t wattHours = in[i + 6].as<uint16_t>();
      const char *text = in[i + 7].as<const char *>();
      if (text[0] == '\0') {
        // A day without a profile has neither of its figures.
        if (peakWTenths != 0 || wattHours != 0) {
          return false;
        }
      } else if (!setProfile(&m, text, peakWTenths, wattHours)) {
        return false;
      }
    }
    before = m.end;
    read.strip.add(m);
  }
  // A rise in the rated power marks days that were held (verdictChange()).
  if (read.raisedAt > before) {
    return false;
  }
  *panel = read;
  return true;
}

// One line of the server's file of panel days: {"c": the client's id, "pd": writeClient()} and a
// newline. A line for each client, so that the file is read and written a client at a time and
// never has to fit in RAM as one document. 1655 characters at the most with the newline, for an id
// of up to CLIENT_ID_MAX characters (testClientLine()), and one more with a usual sun read from a
// file (writeClient()).
static const size_t CLIENT_ID_MAX = 47;
static const size_t CLIENT_LINE_MAX = 1664;

// The length written, the newline included. 0 when there is nothing to write (no id, an id too
// long, or a panel with nothing in it) or the line does not fit `size`.
inline size_t writeClientLine(const char *uid, const ClientPanel &panel, char *out, size_t size) {
  if (uid == nullptr || uid[0] == '\0' || strlen(uid) > CLIENT_ID_MAX || empty(panel) || size < 2) {
    return 0;
  }
  JsonDocument doc;
  JsonObject obj = doc.to<JsonObject>();
  obj["c"] = uid;
  writeClient(panel, obj["pd"].to<JsonArray>());
  if (doc.overflowed()) {
    return 0;  // out of memory: it would still serialize, without what did not fit
  }
  const size_t len = measureJson(doc);
  if (len + 2 > size) {  // the newline and the terminating zero
    return 0;
  }
  serializeJson(doc, out, size);
  out[len] = '\n';
  out[len + 1] = '\0';
  return len + 1;
}

// A line of writeClientLine() back: the client's id into `uid` (CLIENT_ID_MAX + 1 characters
// hold any) and its panel into *out. False, with both unchanged, for a line that is not one, and
// also when there was no memory to read the line with. `noMemory`, when given, tells the two
// apart: a line that could not be read for lack of memory may be a good one.
inline bool readClientLine(const char *line, char *uid, size_t uidSize, ClientPanel *out, bool *noMemory = nullptr) {
  if (noMemory != nullptr) {
    *noMemory = false;
  }
  if (line == nullptr) {
    return false;
  }
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, line);
  if (error != DeserializationError::Ok) {
    if (noMemory != nullptr) {
      *noMemory = error == DeserializationError::NoMemory;
    }
    return false;
  }
  JsonObjectConst obj = doc.as<JsonObjectConst>();
  const char *id = obj["c"].as<const char *>();
  if (id == nullptr || id[0] == '\0' || strlen(id) > CLIENT_ID_MAX || strlen(id) + 1 > uidSize ||
      !obj["pd"].is<JsonArrayConst>()) {
    return false;
  }
  ClientPanel panel;
  if (!readClient(obj["pd"].as<JsonArrayConst>(), &panel) || empty(panel)) {
    return false;
  }
  memcpy(uid, id, strlen(id) + 1);
  *out = panel;
  return true;
}

// The server's file of lines from writeClientLine(), read a line at a time from `fp` into `buf`
// (CLIENT_LINE_MAX + 1 characters hold the longest line with its newline): take(uid, panel) for
// each line that is one. A line longer than `buf` is passed over whole. The number of lines that
// were not one, empty lines aside.
//
// `whole`, when given, is false when the file was not read to its end (a read error), or when a
// line could not be read for lack of memory. Such a line is not counted as one that is not a
// line: it may be a good one. Whoever would write the file again from what was taken has to
// read it again first, or the lines that were not read are lost.
template <typename Take>
inline unsigned readClientLines(FILE *fp, char *buf, size_t bufSize, Take take, bool *whole = nullptr) {
  unsigned refused = 0;
  bool unread = bufSize <= 1;  // a line that there was no memory to read, or nothing read at all
  bool skipping = false;       // in the rest of a line longer than `buf`
  while (bufSize > 1 && fgets(buf, (int)bufSize, fp) != nullptr) {
    const size_t len = strlen(buf);
    const bool ends = len > 0 && buf[len - 1] == '\n';
    if (skipping || (!ends && len + 1 >= bufSize)) {
      if (!skipping) {
        ++refused;
      }
      skipping = !ends;
      continue;
    }
    char uid[CLIENT_ID_MAX + 1];
    ClientPanel panel;
    bool noMemory = false;
    if (readClientLine(buf, uid, sizeof(uid), &panel, &noMemory)) {
      take((const char *)uid, (const ClientPanel &)panel);
    } else if (noMemory) {
      unread = true;
    } else if (len > (ends ? 1u : 0u)) {
      ++refused;
    }
  }
  if (whole != nullptr) {
    *whole = !unread && ferror(fp) == 0;
  }
  return refused;
}

// ---------------------------------------------------------------------------------------------
// What arrives while the server's file is still to be read
// ---------------------------------------------------------------------------------------------

// What a note of a client brings of its panel when it arrives at the server: the day of a daily
// report with what the report says of the alarm, or what an alarm note says. And what the server
// itself does to a client's panel: it removes the client, with all it holds of it.
static const uint8_t ARRIVAL_DAY = 1;   // `day`, and `hours` without sun as its report says them
static const uint8_t ARRIVAL_SAID = 2;  // an alarm note of the time `day.end`: `hours` without sun
static const uint8_t ARRIVAL_GONE = 3;  // the client was removed: its panel goes from the table

struct Arrival {
  char uid[CLIENT_ID_MAX + 1];  // the client
  DayMark day;
  uint32_t report;  // of a day: the hash of the daily report that brought it (reportHash())
  uint16_t hours;   // 0: the alarm is off
  uint8_t kind;     // ARRIVAL_...
};

// Fills *arrival, with a `report` of 0: the server gives a day its report's hash. False, and
// nothing filled, for an id that is none or longer than CLIENT_ID_MAX.
inline bool arrivalOf(const char *uid, uint8_t kind, const DayMark &day, uint16_t hours, Arrival *arrival) {
  if (uid == nullptr || uid[0] == '\0' || strlen(uid) > CLIENT_ID_MAX) {
    return false;
  }
  memset(arrival, 0, sizeof(*arrival));
  memcpy(arrival->uid, uid, strlen(uid));
  arrival->day = day;
  arrival->hours = hours;
  arrival->kind = kind;
  return true;
}

// An arrival, into its client's panel: the day by addDay(), with its `changes` and against the
// client's settings as the server has them when the arrival is taken (`settings`, readSettings();
// none when not given), or what was said by say(). False when nothing of it is kept: a day older
// than all the days of a strip that is full, something said before what is held, or an arrival of
// no kind. A removal (ARRIVAL_GONE) is none for a panel: the server drops the client's entry when
// its turn comes.
inline bool takeArrival(const Arrival &arrival, ClientPanel *panel, uint16_t *changes,
                        const Settings &settings = Settings()) {
  *changes = 0;
  if (arrival.kind == ARRIVAL_DAY) {
    return panel->addDay(arrival.day, arrival.hours, changes, settings);
  }
  if (arrival.kind == ARRIVAL_SAID) {
    return panel->say(arrival.day.end, arrival.hours);
  }
  return false;
}

// The arrivals that wait for the server's file of panel days, in the order they arrived: for a
// start at which the file could not be read at once. What an arrival does depends on what the
// panel holds when it is taken. A day taken into a panel with nothing in it is the newest there;
// on top of the file's days the same day may be one that came late, which says nothing of the
// alarm, or one that is held already, which also begins or ends nothing. And what two arrivals do
// depends on their order: a dropping out is held against the usual figure of the days held when
// it begins, and of two alarm notes for the same minute the one that arrived last stands. Two
// panels put together afterwards cannot give that back. So until the file is read or given up
// nothing is taken: the arrivals wait here, and are then taken in their order (takeArrival()).
// Each then finds the panel as it would have found it at a server that had read the file at its
// start, and leaves it so. When the server tells what a day began is another matter, and its own.
//
// A client that the server removes meanwhile waits here as well, in its turn (ARRIVAL_GONE). What
// arrived of it before goes with its panel then, and what arrives after begins a panel anew.
// And in a table that is full, a day of a client without a panel has another client's panel
// give way when the server had not heard of that panel for more than two days before the day's
// end, and is not kept otherwise (givesWayTo()); an alarm note of such a client is not kept
// there. Which of the two a day does, and which panel gives way, depends on what was taken
// before it, removals too.
//
// ARRIVALS_MAX of them wait at the most. One more has the oldest day or alarm note give way: its
// day is then missing from its client's days, as that of a report lost on the way is, and what
// its alarm note said is said again by the client's next daily report that carries the panel's
// day, or else by its next alarm note. A removal gives way only when nothing but removals
// waits: nothing would say it again. Once any gave way (dropped()), the table that the rest is
// taken into lacks reports of its own panels until their clients report again. So the server
// then has no panel of a full table give way to a day that ends within FRESH_SEC of what it had
// heard by then: a day that waited, or one that arrives in the two days after.
//
// A day holds the hash of the report that brought it (`report`). While the day waits, a report
// sent again is known by it (holdsReport()) and brings no day; the server keeps the hash among
// the reports taken (ReportsTaken) only once it takes the day in its turn. A day that gives way
// here, or that its turn does not keep (no place for its client in a full table, say), takes the
// hash with it: its report is handled again when it comes again.
// Zeroed it is empty, and it has no constructor (see Strip).
static const uint8_t ARRIVALS_MAX = 40;

class Arrivals {
 public:
  void clear() {
    count_ = 0;
    dropped_ = 0;
  }
  uint8_t size() const { return count_; }
  const Arrival &at(uint8_t i) const { return held_[i]; }
  // How many gave way to a newer one since clear() (capped at 0xFFFF).
  uint16_t dropped() const { return dropped_; }

  // Puts an arrival last. True when one that waited had to give way to it: the oldest that is
  // not a removal, or the oldest when all are.
  bool add(const Arrival &arrival) {
    const bool full = count_ == ARRIVALS_MAX;
    if (full) {
      uint8_t out = 0;
      while (out < count_ && held_[out].kind == ARRIVAL_GONE) {
        ++out;
      }
      if (out == count_) {
        out = 0;
      }
      memmove(&held_[out], &held_[out + 1], (size_t)(count_ - 1 - out) * sizeof(Arrival));
      --count_;
      if (dropped_ < 0xFFFF) {
        ++dropped_;
      }
    }
    held_[count_++] = arrival;
    return full;
  }

  // True when a day that waits came with the daily report whose hash is `report` (reportHash()).
  bool holdsReport(uint32_t report) const {
    for (uint8_t i = 0; i < count_; ++i) {
      if (held_[i].kind == ARRIVAL_DAY && held_[i].report == report) {
        return true;
      }
    }
    return false;
  }

  // The kind of what waits last of the client, 0 when nothing of it waits. It tells what a
  // removal of the client that came now would find here: ARRIVAL_GONE, a removal of it waits
  // already and nothing of it arrived since; a day or an alarm note, something to take away.
  uint8_t lastOf(const char *uid) const {
    uint8_t kind = 0;
    if (uid != nullptr) {
      for (uint8_t i = 0; i < count_; ++i) {
        if (strcmp(held_[i].uid, uid) == 0) {
          kind = held_[i].kind;
        }
      }
    }
    return kind;
  }

 private:
  Arrival held_[ARRIVALS_MAX];
  uint16_t dropped_;
  uint8_t count_;
};

// The words for what is said of the panel and its battery (below, with the server's other
// words). A clause takes up to 173 characters, and all that can be said of a panel at once up to
// 531 (testBatteryTextSizes()).
inline void describeVerdicts(const ClientPanel &panel, uint8_t which, int offsetMin, char *out, size_t size);
static const size_t CLAUSE_TEXT_MAX = 176;
static const size_t VERDICTS_TEXT_MAX = 544;

// A client's panel for the server's site page, which makes a badge of it:
//   st     statusName()
//   at     when the server last heard of the panel: the end of the newest day, or what the
//          client last said of its alarm if that is later (UTC seconds)
//   h      hours without steady sun, while the client's alarm is on
//   day    the end of the newest day (UTC seconds). Once that day ended more than FRESH_SEC ago,
//          the page shows its status as old, and the alarm without its figures, however recent
//          `at` is (statusAt())
//   sun    minutes of sun in the newest day, per 24 hours covered (when the day is judged)
//   v, w   the newest day's highest panel voltage and best power
//   usual  the minutes of sun a day that are usual for this panel, once there are days enough
//   vd     what is said of it, as bits: 1 weak, 2 too small, 4 shaded part of the day, 8 a battery
//          too big for the panel, 16 a battery on the big side (a note), 32 a panel that barely
//          keeps up, 64 a battery of few days of backup
//   txt    ... in words (describeVerdicts()), the note too, with the shaded hours on a clock
//          `offsetMin` minutes ahead of UTC
//   pk     the best half hour's power of the days read (daysRead()), W, when a working day gave it
//          (Reading::bestWorking): otherwise a full battery may have set it, not the panel, or no
//          day held is read (weak is held through two weeks of those, judge()), and weak's words
//          give no figure of it either (describeWeak())
//   lbl    the label's power that the days were last judged against, W, when one is entered
//   bah    the battery's capacity that the days were last judged against, Ah, when one is entered
//          for a battery with rules (batteryRules())
//   use    the site's use, Wh a day, when it is measured (siteUse())
//   bk     the days of that use that the battery's usable charge lasts (backupOf()), with `use`
//          and `bah`, when the backup judges that use (backupUse()): so days under the backup's
//          line are never shown without its warning, nor days over it with the warning, while
//          days too short to judge hold it
// Nothing is written for a panel with nothing in it (false).
inline bool writeStatus(const ClientPanel &panel, JsonObject out, int offsetMin = 0) {
  if (empty(panel)) {
    return false;
  }
  out["st"] = statusName(panel.status());
  out["at"] = lastHeard(panel);
  if (panel.darkHours > 0) {
    out["h"] = panel.darkHours;
  }
  const DayMark *newest = panel.strip.newest();
  if (newest != nullptr) {
    out["day"] = newest->end;
    if (judged(*newest)) {
      out["sun"] = sunPerDay(*newest);
    }
    out["v"] = (double)newest->maxVTenths / 10.0;
    out["w"] = (double)newest->bestWTenths / 10.0;
  }
  const uint16_t usual = panel.usualSunMin > 0 ? panel.usualSunMin : panel.strip.usualSunMin();
  if (usual > 0) {
    out["usual"] = usual;
  }
  if (panel.verdicts != 0) {
    out["vd"] = panel.verdicts;
    char text[VERDICTS_TEXT_MAX];
    text[0] = '\0';  // describeVerdicts() adds to the text that is there
    describeVerdicts(panel, VERDICT_ALL, offsetMin, text, sizeof(text));
    out["txt"] = text;  // copied: `text` is a char array, not a string that stays
  }
  const Reading reading = readDays(panel.strip, panel.labelW);
  if (reading.bestWorking) {
    out["pk"] = (double)reading.bestWTenths / 10.0;
  }
  if (panel.labelW > 0) {
    out["lbl"] = panel.labelW;
  }
  const bool capacity = panel.batteryAh > 0 && batteryRules(panel.settings());
  if (capacity) {
    out["bah"] = panel.batteryAh;
  }
  const uint16_t use = siteUse(panel);
  if (use > 0) {
    out["use"] = use;
    if (capacity && backupUse(panel) > 0) {
      out["bk"] = (double)backupOf(panel) / 10.0;
    }
  }
  return true;
}

// ---------------------------------------------------------------------------------------------
// The server's words
// ---------------------------------------------------------------------------------------------

// A text message holds this many characters with its terminating zero (the server's buffer).
static const size_t SMS_TEXT_MAX = 160;
// Room for the longest texts of describeAttention() (581 characters) and describeDropAlert()
// (309), with their terminating zero, for a site name of up to 63 characters
// (testBatteryTextSizes(), testAttentionTexts()), ...
static const size_t ATTENTION_TEXT_MAX = 592;
static const size_t DROP_ALERT_TEXT_MAX = 320;
// ... of describeHours() (49, testDescribeHours()), and of the six alerts for what is said of the
// panel and its battery (744, testBatteryTextSizes()).
static const size_t HOURS_TEXT_MAX = 50;
static const size_t VERDICT_ALERT_TEXT_MAX = 752;
// A panel input that stays under this is taken to have nothing behind it.
static const float OPEN_INPUT_V = 3.0f;

// What a solar alarm note says of the panel (writeAlert()).
struct Alert {
  bool dark;          // "panel_dark"; false for "panel_ok"
  uint16_t hours;     // without steady sun
  float panelMaxV;    // the panel's highest voltage over the day before (dark only) ...
  bool voltsRead;     // ... which the note gave ("avMax"): a poll of that day read the panel's
                      // voltage. Without it panelMaxV is 0, and no reading.
  uint16_t sunMin;    // minutes of sun in that day, in short runs (dark only)
};

// True when `alert` (the note's "alert") is one of the panel's.
inline bool isPanelAlert(const char *alert) {
  return alert != nullptr && (strcmp(alert, ALERT_DARK) == 0 || strcmp(alert, ALERT_OK) == 0);
}

// False when the note is not a panel alarm this version reads.
inline bool readAlert(JsonObjectConst in, Alert *alert) {
  const char *name = in["alert"] | "";
  if (!isPanelAlert(name) || !in["h"].is<uint16_t>()) {
    return false;
  }
  memset(alert, 0, sizeof(*alert));
  alert->dark = strcmp(name, ALERT_DARK) == 0;
  alert->hours = in["h"].as<uint16_t>();
  if (alert->dark) {
    // The highest voltage is left out where no poll of that day read the panel's voltage.
    if (!in["avMax"].isNull()) {
      if (!plausibleVolts(in["avMax"])) {
        return false;
      }
      alert->panelMaxV = in["avMax"].as<float>();
      alert->voltsRead = true;
    }
    if (!in["sunM"].isNull()) {
      if (!in["sunM"].is<uint16_t>()) {
        return false;
      }
      alert->sunMin = in["sunM"].as<uint16_t>();
    }
  }
  return true;
}

// What the weather forecast says of the time that an alarm without steady sun is about, for its
// text (describeAlert()). The server fills it in from the forecasts it keeps for the site
// (TankAlarm_PanelWeather.h). Zeroed, it says nothing. Snow is what was forecast for the time
// since the last sun and could still be there.
static const uint8_t WEATHER_NOT_KNOWN = 0;  // no forecast, or none that says if there was snow
static const uint8_t WEATHER_NO_SNOW = 1;    // none was forecast
static const uint8_t WEATHER_SNOW = 2;       // some was, the first of it for the day after the last sun
static const uint8_t WEATHER_LATE_SNOW = 3;  // some was, all of it for later: not why the sun was lost
struct AlertWeather {
  uint8_t snow;         // one of the four above
  uint16_t snowTenths;  // with snow: how much was forecast, in tenths of an inch
  char snowDays[17];    // with snow: for when: "Dec 19", "Dec 19 to 21", "Dec 31 to Jan 2"
  const char *sky;      // WEATHER_NO_SNOW: "mostly cloudy"; a null pointer where it is not known
};

// Whether snprintf() wrote all of its text into a buffer of `size`.
inline bool fits(int written, size_t size) { return written >= 0 && (size_t)written < size; }

// How much snow, for a text: "0.3 in", and whole inches from one on: "4 in".
inline void describeSnow(uint16_t tenths, char *out, size_t size) {
  if (tenths < 10) {
    snprintf(out, size, "0.%u in", (unsigned)tenths);
  } else {
    snprintf(out, size, "%u in", ((unsigned)tenths + 5U) / 10U);
  }
}

// describeAlert()'s text for an alarm of a time in which no poll showed sun: the reading, what the
// forecast says and where to look, in the longest of its wordings that fits `out`. Returns what
// snprintf() did for the last one it tried, which does not fit when none of them does.
inline int writeNoSun(const Alert &alert, const char *site, float batteryVolts, const AlertWeather *weather, char *out,
                      size_t size) {
  char reading[64] = "";
  // What stands before the forecast's words and after them, and the latter in fewer words.
  const char *before = "";
  const char *after = "";
  const char *brief = "";
  if (!alert.voltsRead) {
    before = " Its voltage was not read, only its charge current.";
  } else {
    if (!fits(snprintf(reading, sizeof(reading), ": it read %.1fV at most", (double)alert.panelMaxV),
              sizeof(reading))) {
      reading[0] = '\0';
    }
    if (alert.panelMaxV < OPEN_INPUT_V) {
      after = " Check its fuse, breaker and cable.";
      brief = " Check its fuse and cable.";
    } else {
      after = " Check the panel and its connections.";
      brief = " Check the panel and its wiring.";
    }
  }
  // The forecast's words, the longest first. An empty one is passed over, but the last.
  char words[4][96] = {"", "", "", ""};
  const char *closing[4] = {after, after, brief, after};
  if (weather != nullptr && weather->snow == WEATHER_NO_SNOW) {
    if (weather->sky != nullptr) {
      snprintf(words[0], sizeof(words[0]), " Forecast there: %s, no snow.", weather->sky);
    }
    snprintf(words[1], sizeof(words[1]), " No snow was forecast there.");
    snprintf(words[2], sizeof(words[2]), " No snow forecast.");
  } else if (weather != nullptr && weather->snow == WEATHER_SNOW) {
    char much[12];
    describeSnow(weather->snowTenths, much, sizeof(much));
    snprintf(words[0], sizeof(words[0]), " %s of snow was forecast there for %s: check for snow first.", much,
             weather->snowDays);
    snprintf(words[1], sizeof(words[1]), " Snow was forecast for %s: check for snow first.", weather->snowDays);
    snprintf(words[2], sizeof(words[2]), " Snow was forecast there: check for snow first.");
    closing[0] = closing[1] = closing[2] = "";  // the words say where to look
  } else if (weather != nullptr && weather->snow == WEATHER_LATE_SNOW) {
    // Told as it was forecast: where to look stays what the reading says. Its day is what
    // shows that it came late, so it is not told without.
    char much[12];
    describeSnow(weather->snowTenths, much, sizeof(much));
    snprintf(words[0], sizeof(words[0]), " %s of snow was forecast for %s.", much, weather->snowDays);
    snprintf(words[1], sizeof(words[1]), " %s of snow was forecast for %s.", much, weather->snowDays);
    snprintf(words[2], sizeof(words[2]), " Snow was forecast for %s.", weather->snowDays);
    closing[1] = brief;
  }
  int written = -1;
  for (int i = 0; i < 4; ++i) {
    if (words[i][0] == '\0' && i < 3) {
      continue;
    }
    written = snprintf(out, size, "%s: no sun on the solar panel for %u h%s (battery %.1fV).%s%s%s", site,
                       (unsigned)alert.hours, reading, (double)batteryVolts, before, words[i], closing[i]);
    if (fits(written, size)) {
      break;
    }
  }
  return written;
}

// describeAlert()'s text for an alarm of a time with sun in bursts: how little sun there was, what
// snow the forecast had and where to look, in the longest of its wordings that fits `out`. Returns
// what snprintf() did for the last one it tried, which does not fit when none of them does.
//
// Snow is told as it was forecast, with its day, whenever it came (WEATHER_SNOW as
// WEATHER_LATE_SNOW): snow on a panel does not come and go by the minute, so where to look stays
// what the bursts say, in fewer words to make room. Of a forecast without snow the text says
// nothing, and without one it is the text that there was before there were forecasts.
inline int writeBursts(const Alert &alert, const char *site, float batteryVolts, const AlertWeather *weather,
                       char *out, size_t size) {
  const unsigned hours = alert.hours;
  const unsigned minutes = alert.sunMin;
  int written = -1;
  if (weather != nullptr && (weather->snow == WEATHER_SNOW || weather->snow == WEATHER_LATE_SNOW)) {
    char much[12];
    describeSnow(weather->snowTenths, much, sizeof(much));
    written = snprintf(out, size,
                       "%s: no steady sun on the solar panel for %u h, only %u min in bursts (battery %.1fV). "
                       "%s of snow was forecast for %s. Look for a loose connection.",
                       site, hours, minutes, (double)batteryVolts, much, weather->snowDays);
    if (fits(written, size)) {
      return written;
    }
    // Without how much.
    written = snprintf(out, size,
                       "%s: no steady sun on the solar panel for %u h, only %u min in bursts (battery %.1fV). "
                       "Snow was forecast for %s. Look for a loose connection.",
                       site, hours, minutes, (double)batteryVolts, weather->snowDays);
    if (fits(written, size)) {
      return written;
    }
  }
  written = snprintf(out, size,
                     "%s: no steady sun on the solar panel for %u h, only %u min in bursts (battery %.1fV). "
                     "Look for a loose or corroded connection.",
                     site, hours, minutes, (double)batteryVolts);
  if (!fits(written, size)) {
    // Without the advice. It still says that there was sun, and how little.
    written = snprintf(out, size,
                       "%s: no steady sun on the solar panel for %u h, only %u min in bursts (battery %.1fV)", site,
                       hours, minutes, (double)batteryVolts);
  }
  return written;
}

// The text message and email for a panel alarm, with the battery and panel voltage the note
// carries ("bv", "av"). `panelVolts` is not a number for a note without "av", and the text then
// goes without it. With SMS_TEXT_MAX characters it has room for its advice for a site name
// of up to 31 characters (the longest there is), up to 999 hours and voltages under 100 V;
// beyond that the longer wording gives way to a shorter one, so that it always fits. (The
// server gives the client's id for a site without a name, which may be longer: the advice is
// then the first to go.) A shorter wording says less, and nothing else: an alarm that tells of
// sun in bursts says "no steady sun" in every one of its wordings, the bursts' minutes in all
// but the last, and "no sun" is said only of an alarm without any. (The last wording has 26
// characters at the most, 27 bytes with the zero that ends it: a buffer smaller than that cuts
// it short, as it would any text.) An alarm without sun whose note has no highest voltage (no
// poll of its day read the panel's voltage, Alert::voltsRead) names none, nor what a voltage
// would tell of the panel's input: it says that only the charge current was read, and its
// shorter wording goes without a voltage. In plain ASCII, so that a text message holds all 160
// of them.
//
// `weather` is what the forecast says of the alarm's time, or a null pointer. Snow is named only
// where it was forecast, with how much and for when. Where some of it was forecast for the day
// after the last sun, it can be why the sun was lost, and the text says to look for it first
// (WEATHER_SNOW). Snow that was all forecast for later than that came to a panel that had been
// without sun for a day: it is told as it was forecast, and where to look stays what the
// reading says (WEATHER_LATE_SNOW). Where none was forecast the text says so, with the clouds
// that were. An alarm with sun in bursts tells of snow of either kind as it was forecast, and
// keeps its own advice, as snow does not come and go by the minute; of a forecast without snow
// it says nothing (writeBursts()). Where there is no room for all of it, what the forecast says
// is put more briefly, and goes before the advice does.
inline void describeAlert(const Alert &alert, const char *site, float batteryVolts, float panelVolts, char *out,
                          size_t size, const AlertWeather *weather = nullptr) {
  if (size == 0) {
    return;
  }
  const unsigned hours = alert.hours;
  int written = -1;
  if (!alert.dark) {
    if (isfinite(panelVolts)) {
      written = snprintf(out, size, "%s: sun on the solar panel again after %u h (panel %.1fV, battery %.1fV).",
                         site, hours, (double)panelVolts, (double)batteryVolts);
    } else {
      written = snprintf(out, size, "%s: sun on the solar panel again after %u h (battery %.1fV).", site, hours,
                         (double)batteryVolts);
    }
    if (!fits(written, size)) {
      written = snprintf(out, size, "%s: sun on the solar panel again", site);
    }
  } else if (alert.sunMin > 0) {
    written = writeBursts(alert, site, batteryVolts, weather, out, size);
  } else {
    written = writeNoSun(alert, site, batteryVolts, weather, out, size);
  }
  if (alert.dark && alert.sunMin == 0 && !fits(written, size)) {
    if (alert.voltsRead) {
      written = snprintf(out, size, "%s: no sun on the solar panel for %u h (%.1fV at most, battery %.1fV)", site,
                         hours, (double)alert.panelMaxV, (double)batteryVolts);
    } else {
      written = snprintf(out, size, "%s: no sun on the solar panel for %u h (battery %.1fV)", site, hours,
                         (double)batteryVolts);
    }
  }
  if (!fits(written, size)) {
    snprintf(out, size, "Solar panel: %s",
             !alert.dark ? "sun again" : (alert.sunMin > 0 ? "no steady sun" : "no sun"));
  }
}

// Hours with one decimal, from minutes: 266 gives 4 and 4 (4.4 h).
inline unsigned hoursTenths(uint16_t minutes) { return ((unsigned)minutes * 10U + 30U) / 60U; }

// Adds `text` to the text in `out`, which holds `size` characters with its terminating zero.
// What does not fit is cut.
inline void appendText(char *out, size_t size, const char *text) {
  const size_t used = strlen(out);
  if (used + 1 < size) {
    snprintf(out + used, size - used, "%s", text);
  }
}

// The half hours of `slots` (bit k: the UTC half hour k of the day) as times of day on a clock
// that is `offsetMin` minutes ahead of UTC: "10:30 to 12:00", two stretches as "10:30 to 12:00
// and 14:00 to 14:30", and of more than two the first two of the clock's day and "and other
// times". An empty text when no bit is set, and "all day" when all are.
inline void describeHours(uint64_t slots, int offsetMin, char *out, size_t size) {
  if (size == 0) {
    return;
  }
  out[0] = '\0';
  const uint64_t all = (1ULL << SLOTS) - 1ULL;
  slots &= all;
  if (slots == 0) {
    return;
  }
  if (slots == all) {
    snprintf(out, size, "all day");
    return;
  }
  // The clock at 00:00 UTC, in minutes of its day, and the first UTC half hour that begins in
  // the clock's first half hour: the stretches are told in the order of the clock's day.
  const unsigned base = (unsigned)(((offsetMin % 1440) + 1440) % 1440);
  const unsigned firstSlot = ((1440U - base + 29U) / 30U) % SLOTS;
  unsigned told = 0;
  for (unsigned step = 0; step < SLOTS; ++step) {
    const unsigned slot = (firstSlot + step) % SLOTS;
    if (((slots >> slot) & 1ULL) == 0 || ((slots >> ((slot + SLOTS - 1U) % SLOTS)) & 1ULL) != 0) {
      continue;  // not the first half hour of a stretch
    }
    if (told == 2) {
      appendText(out, size, " and other times");
      return;
    }
    unsigned length = 1;
    while (((slots >> ((slot + length) % SLOTS)) & 1ULL) != 0) {
      ++length;
    }
    const unsigned from = (base + 30U * slot) % 1440U;
    const unsigned to = (base + 30U * (slot + length)) % 1440U;
    char stretch[24];
    snprintf(stretch, sizeof(stretch), "%s%02u:%02u to %02u:%02u", told > 0 ? " and " : "", from / 60U, from % 60U,
             to / 60U, to % 60U);
    appendText(out, size, stretch);
    ++told;
  }
}

// The half hours to name as shaded while that is said of a panel: those its days show
// (shadeSlotsToTell() of the strip), and beside them those kept of other shadows, which hold it as
// well (shadeSlotsApart(), ClientPanel::verdictChange()); while no day shows any (the hold of
// judge()), all those kept (ClientPanel::shadeKept()).
inline uint64_t shadeSlotsToTell(const ClientPanel &panel) {
  const uint64_t seen = shadeSlotsToTell(panel.strip);
  return seen | shadeSlotsApart(panel.shadeKept(), seen);
}

// Whether a day read gives one of the half hours named as shaded (shadeSlotsToTell()) lit
// (shadeSlotsLit()), against the shoulder kept with its shadow. Only a shadow that the days still
// show at up to NOTCH_HOLD_PERCENT while none bears shade out can have one, kept with the
// shoulder it had before a brighter day came: ClientPanel::verdictChange() takes back any other
// shadow that a day shows gone. A half hour named and not kept has none: it is a notch in the
// envelope of the days read, which no day read fills to three quarters of its shoulder.
inline bool shadeNamedLit(const ClientPanel &panel) {
  const uint64_t named = shadeSlotsToTell(panel);
  uint64_t runs[SHADE_SHOULDERS];
  const uint8_t count = shadeRuns(panel.shadeKept(), runs);
  for (uint8_t k = 0; k < count; ++k) {
    if ((runs[k] & named) != 0 && shadeSlotsLit(panel.strip, runs[k] & named, panel.shadeShoulders[k]) != 0) {
      return true;
    }
  }
  return false;
}

// The figure of a held shade's words, in tenths of a watt: a day read with that much or more
// before and after a half hour named as shaded (shadeSlotsToTell()), that gave it three quarters
// of the lower of the two, would have shown its shadow gone (shadeSlotsLit()) or filled a dip that
// the days show past NOTCH_HOLD_PERCENT, so the words can say that none has. It is the highest of
// the shoulders kept with the shadows named, and of the envelope's shoulders at the named half
// hours that the days still show (shadeShoulderPower()), rounded up. A day with less can still
// show a shadow gone: this is a bar the words can stand by, not the rule. 0 when nothing is named,
// as in a file written by hand.
inline uint16_t shadeBarOf(const ClientPanel &panel) {
  const uint64_t named = shadeSlotsToTell(panel);
  // At most 19 x 65535 twentieths of a tenth of a watt: 62259 tenths, rounded up.
  uint32_t bar = (shadeShoulderPower(panel.strip, shadeSlotsToTell(panel.strip)) + 19U) / 20U;
  uint64_t runs[SHADE_SHOULDERS];
  const uint8_t count = shadeRuns(panel.shadeKept(), runs);
  for (uint8_t k = 0; k < count; ++k) {
    if ((runs[k] & named) != 0 && panel.shadeShoulders[k] > bar) {
      bar = panel.shadeShoulders[k];
    }
  }
  return (uint16_t)bar;
}

// What the clock of describeHours() is called in a text: "UTC" for no offset, and otherwise the
// server's, whose time zone setting the offset is.
inline const char *clockName(int offsetMin) { return offsetMin == 0 ? "UTC" : "server time"; }

// The words for the battery's size against its panel (VERDICT_BIG or VERDICT_BIG_NEAR, of the
// settings `s`), for describeVerdicts().
inline void describeSize(const Settings &s, uint8_t verdict, char *out, size_t size) {
  const uint32_t rate = chargeRate(s);
  const uint32_t noon = noonTenths(s);
  if (rate == 0) {
    // Said with settings that give no rate (a file written by hand): no figures.
    snprintf(out, size, "the battery looks %s for the solar panel",
             verdict == VERDICT_BIG ? "too big" : "on the big side");
  } else if (verdict == VERDICT_BIG) {
    snprintf(out, size,
             "the battery (%u Ah) is too big for the solar panel (rated %u W): about %u.%u A at a clear noon, C/%u, "
             "under the C/%u a lead-acid battery needs to fill",
             (unsigned)s.batteryAh, (unsigned)s.labelW, (unsigned)(noon / 10U), (unsigned)(noon % 10U), (unsigned)rate,
             (unsigned)LEAST_RATE);
  } else {
    const uint8_t good = goodRate(s);
    const uint32_t current = rateTenths(s.batteryAh, good);
    snprintf(out, size,
             "the battery (%u Ah) is on the big side for the solar panel (rated %u W): about %u.%u A at a clear noon, "
             "C/%u; %s fills well with C/%u (%u.%u A) or more",
             (unsigned)s.batteryAh, (unsigned)s.labelW, (unsigned)(noon / 10U), (unsigned)(noon % 10U), (unsigned)rate,
             s.batteryType == BATTERY_TYPE_FLOODED ? "a flooded battery" : "a lead-acid battery", (unsigned)good,
             (unsigned)(current / 10U), (unsigned)(current % 10U));
  }
}

// Weak's words after "looks weak: ", the same in every place: the site page, the daily email's
// line, the email and the server's serial line when weak begins. With days read they name what the
// rule reads, the best half hour of those days, and its share of the rated power: under half
// (WEAK_PERCENT), about half up to WEAK_END_PERCENT, where the days hold weak (judge()), and over
// half only in a file written by hand. They give its figure only where a working day gave it
// (Reading::bestWorking): otherwise a full battery may have set it, and not the panel. The site
// page shows the newest day's best poll beside them, which can be higher, at half the rated power
// or more: a poll is not a half hour, and the rule does not judge polls while days are read. With
// no day read (weak held through two weeks without a profile or under snow, judge()), the days
// that gave the last best half hour are no longer held, and its figure is not known: the words say
// that it was under WEAK_END_PERCENT of a rated power no higher than now, and that no day since has
// shown half of it, as none is read and none gave half at a poll, which would end weak.
inline void describeWeak(const ClientPanel &panel, const Reading &reading, char *out, size_t size) {
  if (size == 0) {
    return;
  }
  static_assert(WEAK_PERCENT == 50 && WEAK_END_PERCENT <= 60,
                "the words call weak's line half, and the band up to the line that ends it about half");
  if (reading.profiledDays == 0) {
    snprintf(out, size,
             "its best half hour was about half its rated %u W or less when last seen, and no day since has shown "
             "half of it",
             (unsigned)panel.labelW);
    return;
  }
  const uint32_t best = (uint32_t)reading.bestWTenths * 100UL;
  const uint32_t rated = (uint32_t)panel.labelW * 10UL;
  const char *share = best < rated * WEAK_PERCENT       ? "under half"
                      : best < rated * WEAK_END_PERCENT ? "about half"
                                                        : "over half";
  const char *days = reading.profiledDays == 1 ? "" : "s";
  if (reading.bestWorking) {
    snprintf(out, size, "its best half hour in %u day%s gave %u.%u W, %s its rated %u W",
             (unsigned)reading.profiledDays, days, (unsigned)(reading.bestWTenths / 10U),
             (unsigned)(reading.bestWTenths % 10U), share, (unsigned)panel.labelW);
  } else {
    snprintf(out, size, "its best half hour in %u day%s gave %s its rated %u W", (unsigned)reading.profiledDays, days,
             share, (unsigned)panel.labelW);
  }
}

// What is said of the panel and its battery, in words: a clause for each of `which`
// (VERDICT_...) that is said, added to the text in `out` after a "; " when there is text already.
// A clause of the panel then begins with "it" and not with "the solar panel"; one of the battery
// or of the site's use names what it tells of, whatever comes before it. For the daily email, the
// site page and, with a single verdict, as the start of that verdict's alert.
inline void describeVerdicts(const ClientPanel &panel, uint8_t which, int offsetMin, char *out, size_t size) {
  if (size == 0) {
    return;
  }
  const uint8_t said = (uint8_t)(panel.verdicts & which);
  const Reading reading = readDays(panel.strip, panel.labelW);
  const Settings settings = panel.settings();
  char clause[CLAUSE_TEXT_MAX];
  for (uint8_t verdict = VERDICT_WEAK; verdict <= VERDICT_BACKUP; verdict = (uint8_t)(verdict << 1)) {
    if ((said & verdict) == 0) {
      continue;
    }
    const bool first = out[0] == '\0';
    const char *it = first ? "the solar panel" : "it";
    if (verdict == VERDICT_WEAK) {
      const int head = snprintf(clause, sizeof(clause), "%s looks weak: ", it);
      if (fits(head, sizeof(clause))) {
        describeWeak(panel, reading, clause + head, sizeof(clause) - (size_t)head);
      }
    } else if (verdict == VERDICT_SMALL) {
      if (reading.smallDays > SMALL_END_DAYS) {
        snprintf(clause, sizeof(clause),
                 "%s looks too small for this site: the battery took all it gave on %u day%s of the last week", it,
                 (unsigned)reading.smallDays, reading.smallDays == 1 ? "" : "s");
      } else {
        // Kept said because too few days of the last week showed the battery filling (judge()). A
        // count of the days on which it took all, two or fewer, would not say why.
        snprintf(clause, sizeof(clause),
                 "%s looks too small for this site: the battery took all it gave on most days of a week, and too "
                 "few days since have shown it filling",
                 it);
      }
    } else if (verdict == VERDICT_SHADE) {
      char hours[HOURS_TEXT_MAX];
      describeHours(shadeSlotsToTell(panel), offsetMin, hours, sizeof(hours));
      if (hours[0] != '\0') {
        snprintf(clause, sizeof(clause), "%s looks shaded from %s (%s)", it, hours, clockName(offsetMin));
      } else {
        snprintf(clause, sizeof(clause), "%s looks shaded for part of the day", it);
      }
    } else if (verdict == VERDICT_BIG || verdict == VERDICT_BIG_NEAR) {
      describeSize(settings, verdict, clause, sizeof(clause));
    } else if (verdict == VERDICT_MARGIN) {
      const uint16_t harvest = panelHarvest(panel, reading);
      const uint16_t use = marginUse(panel);
      if (harvest > 0 && use > 0) {
        const uint32_t days = daysTenths(harvest, use);
        snprintf(clause, sizeof(clause),
                 "the panel's best sunny day of the last two weeks on which the battery took all it gave covered only "
                 "%u.%u days of the site's use: %u Wh, against %u Wh a day",
                 (unsigned)(days / 10U), (unsigned)(days % 10U), (unsigned)harvest, (unsigned)use);
      } else {
        // Held through days that show nothing of the harvest (judgeBattery()), held by days too
        // short to judge, whose figure it does not judge (marginUse()), or said of days that no
        // longer give the figures (a file written by hand): no figure, which would be 0.0 days or
        // could say the opposite.
        snprintf(clause, sizeof(clause), "the solar panel barely keeps up with the site's use");
      }
    } else {
      const uint32_t usable = usableWh(settings);
      const uint16_t use = backupUse(panel);
      if (usable > 0 && use > 0) {
        const uint32_t days = daysTenths(usable, use);
        char share[24];
        if (lithiumBattery(settings)) {
          snprintf(share, sizeof(share), "%u%% of its charge", (unsigned)USABLE_PERCENT_LITHIUM);
        } else {
          static_assert(USABLE_PERCENT == 50, "the words call the usable share half the charge");
          snprintf(share, sizeof(share), "half its charge");
        }
        snprintf(clause, sizeof(clause),
                 "the battery (%u Ah) lasts only %u.%u days of the site's use (%u Wh a day) on %s",
                 (unsigned)settings.batteryAh, (unsigned)(days / 10U), (unsigned)(days % 10U), (unsigned)use, share);
      } else {
        // Held by days too short to judge (backupUse()), or said of days that no longer give the
        // figures (a file written by hand): no figure.
        snprintf(clause, sizeof(clause), "the battery holds few days of the site's use");
      }
    }
    if (!first) {
      appendText(out, size, "; ");
    }
    appendText(out, size, clause);
  }
}

// What the panel's days say that needs a look, for the daily email: the alarm, a day without
// sun, or the dropping out and what is said of the panel and its battery (describeVerdicts(),
// with the shaded hours on a clock `offsetMin` minutes ahead of UTC), but for the quiet note of a
// battery on the big side, which is for the site page only (VERDICT_TOLD). False, and an empty
// text, when nothing does: a panel with the note alone is OK. (The site page makes its badge of
// writeStatus(): in words of its own, but for what is said of the panel and battery, which it has
// from there as a text.)
// The client's alarm is "no steady sun" here: the server keeps the alarm's hours, and not whether
// the panel showed sun in bursts meanwhile, so "no sun" could be false of it.
inline bool describeAttention(const ClientPanel &panel, char *out, size_t size, int offsetMin = 0) {
  if (size == 0) {
    return false;
  }
  out[0] = '\0';
  const DayMark *newest = panel.strip.newest();
  switch (panel.status()) {
    case STATUS_NO_SUN:
      snprintf(out, size, "no steady sun on the solar panel for %u h", (unsigned)panel.darkHours);
      return true;
    case STATUS_DARK_DAY: {
      // Under half an hour of sun (DARK_DAY_SUN_MIN), per 24 hours covered: the minutes, when
      // there were any. Such a day can count toward a dropping out, whose email alert gives its
      // sun as a figure ("0.3 h in the last day", for 20 minutes): "no sun" here would not go
      // with that. (The alert rounds to tenths of an hour, so one or two minutes are its 0.0 h.)
      // The site page's badge gives the minutes as well (panelBadge() in the server's page).
      const unsigned sun = sunPerDay(*newest);
      if (sun > 0) {
        snprintf(out, size, "only %u min of sun on the solar panel in the last day (it read %u.%u V at most)", sun,
                 (unsigned)(newest->maxVTenths / 10U), (unsigned)(newest->maxVTenths % 10U));
      } else {
        snprintf(out, size, "no sun on the solar panel in the last day (it read %u.%u V at most)",
                 (unsigned)(newest->maxVTenths / 10U), (unsigned)(newest->maxVTenths % 10U));
      }
      return true;
    }
    case STATUS_DROPPING: {
      const unsigned usual = hoursTenths(panel.usualSunMin);
      if (judged(*newest)) {
        const unsigned last = hoursTenths(sunPerDay(*newest));
        snprintf(out, size, "the solar panel drops out: sun on it for %u.%u h in the last day, %u.%u h is usual",
                 last / 10U, last % 10U, usual / 10U, usual % 10U);
      } else {
        snprintf(out, size, "the solar panel drops out: %u.%u h of sun a day is usual", usual / 10U, usual % 10U);
      }
      describeVerdicts(panel, VERDICT_TOLD, offsetMin, out, size);
      return true;
    }
    case STATUS_WEAK:
    case STATUS_SMALL:
    case STATUS_SHADE:
    case STATUS_BACKUP:
    case STATUS_MARGIN:
    case STATUS_BIG:
      describeVerdicts(panel, VERDICT_TOLD, offsetMin, out, size);
      return true;
    default:
      return false;
  }
}

// The email alert when a panel begins to drop out (CHANGE_DROP_BEGAN, owed as OWED_DROP). It
// gives the newest day's sun only when that day was judged, as describeAttention() does: the
// newest day need not be one of the short ones. A day that the client's polls covered too little
// of can be the newest when the dropping out begins (with a short day that arrived late), and one
// can arrive while the alert is still owed. The alert is told when it can be sent, which may be
// days after the dropping out began, and later days may have been good or not judged: it says
// that 2 of the last 3 days were short only while lastDays() still finds them, against the usual
// figure the dropping out is held against (days on which the sun cannot have been steady count,
// as they had less sun than that), and else tells of the earlier days that began it.
inline void describeDropAlert(const ClientPanel &panel, const char *site, char *out, size_t size) {
  if (size == 0) {
    return;
  }
  const unsigned usual = hoursTenths(panel.usualSunMin);
  const DayMark *newest = panel.strip.newest();
  char lastDay[32];  // 25 characters at most
  lastDay[0] = '\0';
  if (newest != nullptr && judged(*newest)) {
    const unsigned last = hoursTenths(sunPerDay(*newest));
    snprintf(lastDay, sizeof(lastDay), " (%u.%u h in the last day)", last / 10U, last % 10U);
  }
  uint8_t shortDays = 0;
  uint8_t alarmDays = 0;
  uint8_t goodDays = 0;
  panel.strip.lastDays(panel.usualSunMin, &shortDays, &alarmDays, &goodDays);
  char when[32];  // 27 characters at most
  if (shortDays >= DROP_DAYS) {
    snprintf(when, sizeof(when), "On %u of the last %u days it", (unsigned)DROP_DAYS, (unsigned)DROP_OF_DAYS);
  } else {
    snprintf(when, sizeof(when), "Earlier, on %u of %u days, it", (unsigned)DROP_DAYS, (unsigned)DROP_OF_DAYS);
  }
  const int written = snprintf(out, size,
                               "%s: the solar panel is dropping out. %s showed sun for less than %u%% of the usual "
                               "%u.%u h a day%s. Cloud alone should not do this: look for a loose or corroded "
                               "connection, a failing panel or new shade.",
                               site, when, (unsigned)DROP_PERCENT, usual / 10U, usual % 10U, lastDay);
  if (!fits(written, size)) {
    snprintf(out, size, "%s: the solar panel is dropping out", site);
  }
}

// The email alert when `verdict` begins to be said of a panel or its battery (one of VERDICT_TOLD;
// the CHANGE_..._BEGAN of each, owed as OWED_WEAK, OWED_SMALL, OWED_SHADE, OWED_BIG, OWED_MARGIN
// and OWED_BACKUP): what describeVerdicts() says of it, how it was read, and what to look for. The
// shaded hours are on a clock `offsetMin` minutes ahead of UTC. An empty text when `verdict` is
// not said, or is not a single one of VERDICT_TOLD: the quiet note has no alert. While days too
// short to judge hold the margin or the backup alone, its clause has no figure (marginUse(),
// backupUse()), and the rest is said as it is with one: how the use is read, the line and what to
// do. Where the figures of what is said cannot be had (a margin held through days that show
// nothing of the harvest, a file written by hand), the site and the clause alone.
inline void describeVerdictAlert(const ClientPanel &panel, uint8_t verdict, const char *site, int offsetMin, char *out,
                                 size_t size) {
  if (size == 0) {
    return;
  }
  out[0] = '\0';
  if ((panel.verdicts & verdict) == 0 || (verdict & VERDICT_TOLD) != verdict || (verdict & (verdict - 1U)) != 0) {
    return;
  }
  const Reading reading = readDays(panel.strip, panel.labelW);
  const Settings settings = panel.settings();
  char said[CLAUSE_TEXT_MAX];
  said[0] = '\0';
  describeVerdicts(panel, verdict, offsetMin, said, sizeof(said));
  int written = -1;
  if (verdict == VERDICT_WEAK) {
    // With the figure, the days on which the panel set it: the words give one only where a working
    // day gave the best, and say that it is a half hour's (describeWeak()).
    char work[144];
    work[0] = '\0';
    if (reading.bestWorking && reading.workDays > 0) {
      snprintf(work, sizeof(work),
               " On %u of those days the battery took all the panel gave through the middle of the day, so the panel "
               "set that figure and not the battery.",
               (unsigned)reading.workDays);
    }
    written = snprintf(out, size,
                       "%s: %s.%s Look for dirt or damage on the panel, a failed bypass diode or a poor connection, "
                       "and check the label figures in the client's settings.",
                       site, said, work);
  } else if (verdict == VERDICT_SMALL) {
    // Days without their start (SHAPE_CUT) show only that the client's polls did not cover the
    // sunrise: a client with no power then (its battery flat overnight, its load cut at the low
    // voltage disconnect) and one that had power and could not read the charger (its link down)
    // send the same profile. So the words say what the readings show, and name the battery only as
    // what may be at fault if the client had no power.
    char cut[144];  // 141 characters at the most
    cut[0] = '\0';
    if (reading.cutDays > 0) {
      snprintf(cut, sizeof(cut),
               " On %u of those days the client's readings missed the sunrise: if it had no power then, the battery "
               "may also no longer hold a night's worth.",
               (unsigned)reading.cutDays);
    }
    // The panel's best half hour, while a day read gives one, named as weak's words name it
    // (describeWeak()). Too small is held through days that show nothing of the battery (judge()),
    // and after two weeks of them, or days back without a profile after a client was away for
    // longer, no day is read while the email may still be owed.
    char best[104];  // 100 characters at the most
    best[0] = '\0';
    if (reading.profiledDays > 0) {
      snprintf(best, sizeof(best),
               " The panel itself is not the weak part: its best half hour gave %u.%u W, against its rated %u W.",
               (unsigned)(reading.bestWTenths / 10U), (unsigned)(reading.bestWTenths % 10U), (unsigned)panel.labelW);
    }
    written = snprintf(out, size,
                       "%s: %s. It took everything from morning to evening, so it did not fill.%s The site uses more "
                       "than the panel puts back: a bigger panel or a smaller load.%s",
                       site, said, best, cut);
  } else if (verdict == VERDICT_SHADE) {
    const uint64_t seen = shadeSlotsToTell(panel.strip);
    if (seen != 0 && shadeSlotsToTell(panel) == seen) {
      // As many days as the half hours that are told have: see shadeSlotsToTell().
      const unsigned days = shadeSlots(panel.strip, WITNESS_DAYS) != 0 ? WITNESS_DAYS : SHADE_END_DAYS;
      written = snprintf(out, size,
                         "%s: %s. At that time it gave half or less of what it gave before and after, on at least %u "
                         "of the last %u days. Cloud does not keep to the clock: look for a pole, a tank, a tree or a "
                         "building in the sun's path.",
                         site, said, days, (unsigned)reading.profiledDays);
    } else {
      // Held through days that could not show it (judge()), with the alert still owed: the days
      // that showed it may have left the two weeks, and no count of them would be true. So too
      // where a shadow held so is named beside one that the days show. The words say what holds
      // it: no day since, with a figure (shadeBarOf()) or more before and after that time, has
      // given that time three quarters of what it gave before and after it. The figure is the
      // shoulder kept or more, not what the days that showed the dip gave beside it: days that did
      // not show it can set the shoulder higher, and a day as bright as those that did need not
      // end the hold. A shadow that the days still show may have had a day lit against a lower
      // shoulder kept: it is taken back only once they no longer show it
      // (ClientPanel::verdictChange()), and the words then leave that out (shadeNamedLit()).
      static_assert(NEAR_PERCENT == 75, "the words call it three quarters");
      const uint16_t bar = shadeBarOf(panel);
      char since[184];  // 181 characters at the most
      since[0] = '\0';
      if (bar > 0 && !shadeNamedLit(panel)) {
        snprintf(since, sizeof(since),
                 " No day since on which the battery took all the panel gave, with %u.%u W or more before and after "
                 "that time, has given that time three quarters of what it gave before and after it.",
                 (unsigned)(bar / 10U), (unsigned)(bar % 10U));
      }
      written = snprintf(out, size,
                         "%s: %s. At that time it gave half or less of what it gave before and after on days with "
                         "sun.%s Cloud does not keep to the clock: look for a pole, a tank, a tree or a building in "
                         "the sun's path.",
                         site, said, since);
    }
  } else if (verdict == VERDICT_BIG) {
    if (chargeRate(settings) > 0) {
      static_assert(LEAST_RATE == 20, "the words call the least rate a twentieth of the capacity");
      const uint32_t least = rateTenths(settings.batteryAh, LEAST_RATE);
      const uint8_t good = goodRate(settings);
      written = snprintf(out, size,
                         "%s: %s. A lead-acid battery that gets less than C/%u (a twentieth of its capacity in amps: "
                         "%u.%u A here) never quite fills, and sulfates: it loses capacity year by year, and goes flat "
                         "sooner in winter. About %u W of panel would give C/%u, and %u W C/%u; a smaller battery also "
                         "helps where the site's backup allows. First check the battery's capacity and the panel's "
                         "rated power in the client's settings.",
                         site, said, (unsigned)LEAST_RATE, (unsigned)(least / 10U), (unsigned)(least % 10U),
                         (unsigned)rateWatts(settings, LEAST_RATE), (unsigned)LEAST_RATE,
                         (unsigned)rateWatts(settings, good), (unsigned)good);
    }
  } else if (verdict == VERDICT_MARGIN) {
    // The use as the margin judges it (marginUse()), or as days too short to judge give it.
    if (panelHarvest(panel, reading) > 0 && siteUse(panel) > 0) {
      const char *gives = lithiumBattery(settings) ? "A lithium battery gives back about 95% of the charge it takes"
                          : settings.batteryType == BATTERY_TYPE_CUSTOM
                              ? "Judged as lead-acid, the battery gives back about 80% of the charge it takes"
                              : "A lead-acid battery gives back about 80% of the charge it takes";
      const unsigned worth = marginTenthsOf(settings);
      // Once the margin is said, a single harvest day is read (harvestOf()).
      char took[32];  // 26 characters at the most, of the STRIP_DAYS days held
      if (reading.harvestDays > 1) {
        snprintf(took, sizeof(took), "On %u of the %u sunny days", (unsigned)reading.harvestDays,
                 (unsigned)reading.sunnyDays);
      } else if (reading.sunnyDays > 1) {
        snprintf(took, sizeof(took), "On 1 of the %u sunny days", (unsigned)reading.sunnyDays);
      } else {
        snprintf(took, sizeof(took), "On the only sunny day");
      }
      written = snprintf(out, size,
                         "%s: %s. %s of the two weeks the battery took all the panel gave from morning to evening, "
                         "so %s is what the panel can do. The use is what the charger's LOAD output gave, typical "
                         "of the last week, with %u Wh a day for the charger itself. %s, so a sunny day should put "
                         "in about %u.%u days' worth, to cover that day and a cloudy one after it. Fit a bigger "
                         "panel or cut the load, and look for shade or dirt on the panel.",
                         site, said, took, reading.harvestDays > 1 ? "the best of them" : "that day",
                         (unsigned)chargerOwnWh(settings), gives, worth / 10U, worth % 10U);
    }
  } else {
    const uint32_t usable = usableWh(settings);
    // The use as the backup judges it (backupUse()), or as days too short to judge give it.
    if (usable > 0 && siteUse(panel) > 0) {
      const unsigned whole = (unsigned)settings.batteryAh * settings.nominalV;
      char holds[144];  // 128 characters at the most
      if (lithiumBattery(settings)) {
        snprintf(holds, sizeof(holds),
                 "A %u V battery of %u Ah holds about %u Wh, and a lithium battery can give about %u%% of it (%u Wh).",
                 (unsigned)settings.nominalV, (unsigned)settings.batteryAh, whole, (unsigned)USABLE_PERCENT_LITHIUM,
                 (unsigned)usable);
      } else if (settings.batteryType == BATTERY_TYPE_CUSTOM) {
        snprintf(holds, sizeof(holds),
                 "A %u V battery of %u Ah holds about %u Wh, and half of it (%u Wh) is taken as usable, as for "
                 "lead-acid.",
                 (unsigned)settings.nominalV, (unsigned)settings.batteryAh, whole, (unsigned)usable);
      } else {
        snprintf(holds, sizeof(holds),
                 "A %u V battery of %u Ah holds about %u Wh, and a lead-acid battery should give no more than half "
                 "of it (%u Wh) to last.",
                 (unsigned)settings.nominalV, (unsigned)settings.batteryAh, whole, (unsigned)usable);
      }
      static_assert(BACKUP_TENTHS % 10U == 0, "the words give the backup's line in whole days");
      written = snprintf(out, size,
                         "%s: %s. %s The use is what the charger's LOAD output gave, typical of the last week, with %u "
                         "Wh a day for the charger itself. With under %u days, a run of dark days or a failed panel "
                         "can flatten the battery before anyone gets there. Fit a bigger battery, with panel enough "
                         "to fill it, or cut the load, and check the battery's capacity in the client's settings.",
                         site, said, holds, (unsigned)chargerOwnWh(settings), (unsigned)(BACKUP_TENTHS / 10U));
    }
  }
  if (!fits(written, size)) {
    snprintf(out, size, "%s: %s", site, said);
  }
}

// ---------------------------------------------------------------------------------------------
// Estimates of a panel's figures where none are entered
// ---------------------------------------------------------------------------------------------
//
// Where a client's settings enter no rated power or no Voc for its panel, the site page gives
// what the days held measured in their place, and says that it is an estimate and what it rests
// on: the best half hour that went into the battery on a harvest day (a clear day on which the
// battery took all the panel gave from morning to evening), the current into the battery at that
// power, and the highest panel voltage of a fill day (a day on which the charger held the panel
// back), for its Voc. A fill day whose polls read no panel voltage has none to give, and is not
// counted: one under OPEN_INPUT_V, as a panel input with nothing behind it reads, is taken as
// none. A harvest day's best half hour is always measured (the day is read), so the power is
// shown from a tenth of a watt: under half a watt at best on the days counted, the page says about
// 0 W, as for a panel that has failed, or one whose days counted were all dim (a clear day is
// clear beside the other days of its strip, so days under snow can be such days). The power is
// what reached the battery, not the panel's rated power: it is below that by what the charger and
// the wires lose, and by the heat and the sun's angle. A site whose battery fills before the
// panel's best hours has no harvest day, and the page then says so in place of the power.
//
// The server keeps a record of each client (Estimate) and folds each day of its strip into it
// once (foldPanel()). The record holds two calendar half-years, so that the figures of the best
// season outlast the dull one after it, and it is kept in a file of its own (writeEstimateHead(),
// writeEstimateLine()). Nothing that judges the panel or the battery reads it, nor does anything
// that tells of them (a status, a text, an email or a line of the daily email) or the file of
// panel days, and it never enters a client's settings.

// The kinds of day that a record counts (estimateKinds()), as bits: a harvest day, as readDays()
// counts its harvestDays; a whole day that shows the battery filling, as it counts fullDays; and a
// sunny day that fell from its best, as it counts filledDays. A harvest day gives the power, and
// the other two are fill days, which give the Voc where their polls read a panel voltage
// (foldPanel()). No day is both a harvest day and a fill day: a harvest day is of the shape of one
// that the battery took all of from morning to evening (DayShape::allDay), and a fill day is not.
static const uint8_t ESTIMATE_HARVEST = 1;
static const uint8_t ESTIMATE_FULL = 2;
static const uint8_t ESTIMATE_FILLED = 4;
// The figures of the panel that a client's settings enter, as bits (estimateInputsOf()): its
// "watts" and its "voc", each where it is a number above 0. An entered figure hides its estimate
// at once: the watts hide the power and the current, and the Voc hides the Voc.
static const uint8_t ENTERED_WATTS = 1;
static const uint8_t ENTERED_VOC = 2;
// The power and the current are shown once the two half-years hold this many harvest days
// between them, with a best half hour above 0, and the Voc once they hold this many fill days,
// with a Voc of ESTIMATE_LEAST_VOC_TENTHS (below) or more (writeEstimateStatus()).
static const uint8_t ESTIMATE_PANEL_DAYS = 3;
// A fill day's polls read the panel's voltage where its highest is this many tenths of a volt or
// more: OPEN_INPUT_V, under which a panel input is taken to have nothing behind it. A fill day
// under it gives no Voc and is not counted (foldPanel()), and the page is given no Voc under it.
// The power has no such edge: a harvest day is read (daysRead()), so its best half hour was
// measured, and the page is given it from a tenth of a watt.
static const uint16_t ESTIMATE_LEAST_VOC_TENTHS = 30;
// Until the power is shown the page gives its reason: the battery fills before the panel's best
// hours, where the fill days are ESTIMATE_PANEL_DAYS or more and at least this many times the
// harvest days, and otherwise that there are not enough days yet. The fill days are those that
// the record counts, whose polls read a panel voltage (foldPanel()).
static const uint8_t ESTIMATE_FILLS_PER_HARVEST = 2;

// A client's estimate, which the server keeps beside its panel in its table, and not in the
// ClientPanel, so that nothing that reads a ClientPanel sees it. [0] is the half-year of lastEnd
// (halfOf()) and [1] the half-year before it: each holds what the days folded in it gave.
struct Estimate {
  uint32_t lastEnd;        // the end of the newest day folded, UTC seconds; 0 before any. A save of
                           // the settings that enters another count of panels moves it on: to a
                           // day past the end of the save's half hour (the half hour that the
                           // save falls in by a clock CLOCK_AHEAD_SEC ahead of the server's, as a
                           // client's can be) where the server's clock is set, or to the strip's
                           // newest day where that is later, as while the clock is not set
                           // (notePanelEstimateConfig()). A fill day past it gives its Voc only
                           // where the strip's day before that one ended no more than a day
                           // before lastEnd (foldPanel())
  uint16_t pkTenths[2];    // the best half hour of a harvest day (DayMark::peakWTenths), tenths of a watt
  uint16_t vocTenths[2];   // the highest panel voltage of a fill day (DayMark::maxVTenths), tenths of a volt
  uint8_t harvestDays[2];  // the harvest days counted, 255 at the most
  uint8_t fillDays[2];     // the fill days counted, those whose polls read a panel voltage, 255 at the most
  uint8_t count;           // the last count of panels that the settings entered, 1 to PANELS_MAX: 0 until
                           // one is entered, and kept when it is taken away (noteEstimateInputs())
  uint8_t entered;         // ENTERED_WATTS and ENTERED_VOC, as the settings were last read
  uint8_t volts;           // the battery's nominal voltage as the settings were last read: 12, 24 or 0
  uint8_t known;           // in RAM only, never in the file: 1 once the settings were read since the start
                           // or the last restore
};
static_assert(sizeof(Estimate) == 20, "a panel estimate takes 20 bytes of each PanelClient");

// What a client's settings give its estimate (estimateInputsOf(), noteEstimateInputs()).
struct EstimateInputs {
  uint8_t count;    // 1 to PANELS_MAX, or 0 when none is entered
  uint8_t entered;  // ENTERED_WATTS and ENTERED_VOC
  uint8_t volts;    // readSettings()'s nominalV: 12, 24 or 0
};

// The calendar half-year of a time in UTC seconds: (year - 2020) x 2, and 1 more from 1 July on.
// 0 for a time that is not one (isTime()), and 1 to 153 for one that is.
inline uint8_t halfOf(uint32_t t) {
  if (!isTime((double)t)) {
    return 0;
  }
  // The date by the Gregorian calendar, counted in eras of 400 years that begin on 1 March (the
  // civil_from_days() of Howard Hinnant's date algorithms): a year there runs from March to
  // February, so that a leap day is the last day of its year, and January and February then go
  // back to the year that they are named by.
  const int32_t z = (int32_t)(t / 86400UL) + 719468;
  const int32_t era = z / 146097;
  const uint32_t doe = (uint32_t)(z - era * 146097);
  const uint32_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
  const uint32_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
  const uint32_t mp = (5 * doy + 2) / 153;
  const uint32_t month = mp < 10 ? mp + 3 : mp - 9;
  const int32_t year = (int32_t)yoe + era * 400 + (month <= 2 ? 1 : 0);
  return (uint8_t)((year - 2020) * 2 + (month >= 7 ? 1 : 0));
}

// The best half hour of the days read (`read`, daysRead()), in tenths of a watt, as readDays()
// takes it (Reading::bestWTenths). 0 without a day read.
inline uint16_t bestReadTenths(const Strip &strip, uint16_t read) {
  uint16_t best = 0;
  for (uint8_t i = 0; i < strip.size(); ++i) {
    if (isRead(read, i) && strip.at(i).peakWTenths > best) {
      best = strip.at(i).peakWTenths;
    }
  }
  return best;
}

// The kinds of day i of the strip (ESTIMATE_HARVEST, ESTIMATE_FULL, ESTIMATE_FILLED) by
// readDays()'s tests, against the strip as it is now, but without its test against the rated
// power: an estimate must not rest on the figure that it may stand in for. `read`, `bestTenths`
// and `envelope` are the strip's daysRead(), bestReadTenths() and powerEnvelope(). 0 for a day
// that is not read, and for an i past the strip's end.
inline uint8_t estimateKindsOf(const Strip &strip, uint8_t i, uint16_t read, uint16_t bestTenths,
                               const uint32_t *envelope) {
  if (i >= strip.size() || !isRead(read, i)) {
    return 0;
  }
  const DayMark &m = strip.at(i);
  const uint32_t newestEnd = strip.newest()->end;
  const DayShape shape = shapeOf(m);
  uint8_t kinds = 0;
  // The day shows the battery filling, as readDays() counts its fullDays, whatever its level.
  if (newestEnd - m.end <= SMALL_WINDOW_SEC && shape.kind == SHAPE_WHOLE && !shape.allDay &&
      fillShown(m, envelope)) {
    kinds = (uint8_t)(kinds | ESTIMATE_FULL);
  }
  // The day is a sunny day, as readDays() counts its sunny days: a harvest day, or one that fell
  // from its best (filledDays).
  if (newestEnd - m.end <= USUAL_WINDOW_SEC && judged(m) && shape.kind == SHAPE_WHOLE &&
      (uint32_t)m.peakWTenths * 100UL >= (uint32_t)bestTenths * SUNNY_PERCENT) {
    if (shape.allDay) {
      kinds = (uint8_t)(kinds | ESTIMATE_HARVEST);
    } else if (fellFromBest(m)) {
      kinds = (uint8_t)(kinds | ESTIMATE_FILLED);
    }
  }
  return kinds;
}

// estimateKindsOf() of day i, with what it needs read from the strip.
inline uint8_t estimateKinds(const Strip &strip, uint8_t i) {
  const uint16_t read = daysRead(strip);
  uint32_t envelope[SLOTS];
  powerEnvelope(strip, read, envelope);
  return estimateKindsOf(strip, i, read, bestReadTenths(strip, read), envelope);
}

// Moves the record's half-years on to `half` (halfOf()): to the next one, [0] goes into [1] and
// [0] is cleared, and further on both are cleared, as a half-year skipped has nothing to give.
// Nothing changes for a `half` that is not later than lastEnd's, nor for a record without a day.
// lastEnd stays where it is: whoever moves the halves on moves it.
inline void rollHalves(Estimate *est, uint8_t half) {
  const uint8_t cur = halfOf(est->lastEnd);
  if (cur == 0 || half <= cur) {
    return;
  }
  const bool next = half == cur + 1;
  est->pkTenths[1] = next ? est->pkTenths[0] : (uint16_t)0;
  est->vocTenths[1] = next ? est->vocTenths[0] : (uint16_t)0;
  est->harvestDays[1] = next ? est->harvestDays[0] : (uint8_t)0;
  est->fillDays[1] = next ? est->fillDays[0] : (uint8_t)0;
  est->pkTenths[0] = 0;
  est->vocTenths[0] = 0;
  est->harvestDays[0] = 0;
  est->fillDays[0] = 0;
}

// Folds into the record each day of the strip that ended after its lastEnd, the oldest first, and
// moves lastEnd to it. So a day is folded once: one that takes the place of a day with the same
// end is not folded again, and a day that arrives late, older than lastEnd, is never folded. A
// harvest day can raise the power of its half-year and is counted there, and a fill day does the
// same for the Voc where its polls read a panel voltage (maxVTenths ESTIMATE_LEAST_VOC_TENTHS or
// more: under OPEN_INPUT_V the input has nothing behind it). A fill day that read none still shows
// the battery filling, as readDays() counts it, but it has no voltage to give, and the Voc's words
// say how many days it rests on: it is folded as a day of no kind. So the battery is said to fill
// before the panel's best hours (writeEstimateStatus()) by the fill days with a voltage alone: a
// count of all fill days beside theirs would make the record longer than its 20 bytes, and the
// file at its widest longer than a restore takes (testEstimateFileBound()). The power needs no
// such test: a harvest day is read (daysRead()), and so has a best half hour above 0. Each day is
// classed against the strip as it is at the fold (estimateKindsOf()), as readDays() would count it
// then. A day that ended less than PROFILE_APART_SEC after lastEnd, the end of the day folded
// before it, raises the figures but is not counted. Of two such days with a profile readDays()
// reads only the newer, and the record counts the pair once, or not at all where the older one is
// not counted (it is of no kind, or a fill day without a voltage). A day without a profile is not
// read, and readDays() counts a day that ended close after it, where the record does not. Either
// way the record has a day less, and never one twice: the day at lastEnd is taken as it was
// folded, whatever the strip holds of it now, as a report handled again can take a day's profile
// away after the day was counted. lastEnd can also be a day past the end of the save's half hour
// after a save of another count of panels (Estimate::lastEnd): a day that ends less than
// PROFILE_APART_SEC after it raises the figures and is not counted either. A day's profile,
// and so its best half hour, holds the SLOTS whole half hours before the one its report went out
// in (heldHalf()), but its highest panel voltage is of all its polls since the report before it,
// and a day can be longer than its profile: one held over to the next report (its figures did not
// fit into the one before), or one whose report went out late. The first day that ends past such
// a lastEnd can so hold hours before the save in its voltage, the old panels', though not in its
// profile. So a fill day gives the Voc only where the day before it in the strip ended no more
// than a day before lastEnd, at or after the end of the save's half hour, and one that gives none
// is not counted, as one without a voltage is not. That holds of every day after a lastEnd that
// is the end of a day folded, as the day before it ended at lastEnd or later, and of a record's
// first day (lastEnd 0); a day with none before it in the strip (the strip was lost, or the
// record waited for more days than the strip holds) gives none. True when lastEnd moved.
inline bool foldPanel(const Strip &strip, Estimate *est) {
  const uint32_t was = est->lastEnd;
  // The classes read the strip once: each day is classed against the strip as it is now, also
  // when a restart has several days to catch up on.
  const uint16_t read = daysRead(strip);
  const uint16_t best = bestReadTenths(strip, read);
  uint32_t envelope[SLOTS];
  powerEnvelope(strip, read, envelope);
  for (uint8_t i = 0; i < strip.size(); ++i) {
    const DayMark &m = strip.at(i);
    if (!isTime((double)m.end) || m.end <= est->lastEnd) {
      continue;
    }
    rollHalves(est, halfOf(m.end));
    // Of a pair of close days the newer one is not counted (see above): a day less where the
    // older one was not counted, and never one twice.
    const bool counted = est->lastEnd == 0 || m.end - est->lastEnd >= PROFILE_APART_SEC;
    const uint8_t kinds = estimateKindsOf(strip, i, read, best, envelope);
    if ((kinds & ESTIMATE_HARVEST) != 0) {
      if (m.peakWTenths > est->pkTenths[0]) {
        est->pkTenths[0] = m.peakWTenths;
      }
      if (counted && est->harvestDays[0] < 255) {
        ++est->harvestDays[0];
      }
    }
    // A fill day's highest voltage is of all its polls since the report before it (see above),
    // and is taken only where the day before it ended no more than a day before lastEnd. (No
    // wrap: that day ended no later than this one, a time.)
    const bool ownVolts = est->lastEnd == 0 ||
                          (i > 0 && strip.at(i - 1).end + (uint32_t)SLOTS * SLOT_SEC >= est->lastEnd);
    if ((kinds & (ESTIMATE_FULL | ESTIMATE_FILLED)) != 0 && m.maxVTenths >= ESTIMATE_LEAST_VOC_TENTHS && ownVolts) {
      if (m.maxVTenths > est->vocTenths[0]) {
        est->vocTenths[0] = m.maxVTenths;
      }
      if (counted && est->fillDays[0] < 255) {
        ++est->fillDays[0];
      }
    }
    est->lastEnd = m.end;
  }
  return est->lastEnd != was;
}

// What a client's config, as the server keeps it, gives its estimate: which of the panel's
// figures are entered ("solarPanel"'s "watts" and "voc", each where it is a number above 0,
// whatever labelWatts() makes of the watts), the count of panels ("count", a whole number from 1
// to PANELS_MAX; 0 for none or any other) and the battery's nominal voltage (readSettings()).
inline EstimateInputs estimateInputsOf(JsonVariantConst config) {
  EstimateInputs in;
  memset(&in, 0, sizeof(in));
  JsonVariantConst panel = config["solarPanel"];
  JsonVariantConst watts = panel["watts"];
  if (watts.is<float>() && watts.as<float>() > 0.0f) {
    in.entered = (uint8_t)(in.entered | ENTERED_WATTS);
  }
  JsonVariantConst voc = panel["voc"];
  if (voc.is<float>() && voc.as<float>() > 0.0f) {
    in.entered = (uint8_t)(in.entered | ENTERED_VOC);
  }
  JsonVariantConst count = panel["count"];
  if (count.is<uint8_t>() && count.as<uint8_t>() >= 1 && count.as<uint8_t>() <= PANELS_MAX) {
    in.count = count.as<uint8_t>();
  }
  in.volts = readSettings(config).nominalV;
  return in;
}

// Whether the settings read now enter another count of panels than the record's: both counts
// entered (not 0), and not the same. The record's figures are then of other panels, and
// noteEstimateInputs() clears them. A count of 0 (none entered) is never another count, and nor
// is a first count entered: it is of the panels that gave the figures. The server asks it before
// it takes the settings, to have the clear written: at once at a save of the settings, where it
// also moves lastEnd on (Estimate::lastEnd), and soon where it reads them at a start or after a
// restore.
inline bool estimateOtherPanels(const Estimate &est, const EstimateInputs &in) {
  return in.count != 0 && est.count != 0 && in.count != est.count;
}

// Takes the settings read now into the record. Another count of panels (estimateOtherPanels())
// clears both half-years, as their figures are of other panels, and lastEnd stays (at a save of
// the settings the server has moved it on first), so that the next day is folded into a clean
// record. A count of 0 (none entered) never clears the record and never takes the place of one,
// and a first count entered clears nothing. Sets `known`. True when anything but `known` changed.
inline bool noteEstimateInputs(Estimate *est, const EstimateInputs &in) {
  bool changed = false;
  if (estimateOtherPanels(*est, in)) {
    memset(est->pkTenths, 0, sizeof(est->pkTenths));
    memset(est->vocTenths, 0, sizeof(est->vocTenths));
    memset(est->harvestDays, 0, sizeof(est->harvestDays));
    memset(est->fillDays, 0, sizeof(est->fillDays));
    changed = true;
  }
  if (in.count != 0 && in.count != est->count) {
    est->count = in.count;
    changed = true;
  }
  if (in.entered != est->entered) {
    est->entered = in.entered;
    changed = true;
  }
  if (in.volts != est->volts) {
    est->volts = in.volts;
    changed = true;
  }
  est->known = 1;
  return changed;
}

// Whether the record has anything for the page: the settings were read since the start or the
// last restore, it has a lastEnd (a day was folded, or a save of another count of panels moved it
// on), and not both the rated power and the Voc are entered.
inline bool estimateSays(const Estimate &est) {
  return est.known != 0 && est.lastEnd != 0 &&
         (est.entered & (ENTERED_WATTS | ENTERED_VOC)) != (ENTERED_WATTS | ENTERED_VOC);
}

// The current into the battery at a power of `pkTenths` (tenths of a watt), in tenths of an amp,
// rounded down: the power over 13.2 V for each 12 V of the battery's nominal voltage. 0 without a
// nominal voltage of 12 or 24.
inline uint16_t estimateAmpsTenths(uint16_t pkTenths, uint8_t volts) {
  if (volts != 12 && volts != 24) {
    return 0;
  }
  return (uint16_t)((uint32_t)pkTenths * 120UL / (132UL * volts));
}

// The record as the site page reads it (the server's "pe" of a client):
//   "p"   the best half hour of the two half-years in tenths of a watt, its current into the
//         battery in tenths of an amp (estimateAmpsTenths()) and the harvest days of both, once
//         they are ESTIMATE_PANEL_DAYS or more and that half hour is above 0 (a tenth of a watt
//         or more);
//   "wp"  without "p": "f" where the battery fills before the panel's best hours (fill days
//         ESTIMATE_PANEL_DAYS or more, and at least ESTIMATE_FILLS_PER_HARVEST times the harvest
//         days; the fill days counted, whose polls read a panel voltage), and "n" where there
//         are not enough days yet;
//   "o"   the highest fill-day panel voltage of the two in tenths of a volt and the fill days of
//         both, once they are ESTIMATE_PANEL_DAYS or more and that voltage is
//         ESTIMATE_LEAST_VOC_TENTHS or more;
//   "wo"  "n" without "o".
// The power is shown from a tenth of a watt: a harvest day is read (daysRead()), so its best half
// hour was measured. Under half a watt at best on the days counted the page shows about 0 W: a
// panel that has failed gives that, and so does one whose days counted were all dim, as a clear
// day is clear beside the other days of its strip. No fold makes a record with the harvest days
// and a power of 0, or with the fill days and a Voc under ESTIMATE_LEAST_VOC_TENTHS (foldPanel()),
// but one read from a file that was edited by hand or damaged can be one. The page is not given
// such a figure but the reason, as with too few days: so the reason is given only where too few
// days are counted, or for such a record. (A line with a Voc over VOLTS_MAX is not read at all:
// readEstimateLine().) A client whose polls never read the panel's voltage (its charger does not
// give it) has no fill day counted, and "wo" stays "n" for good: the page says that the Voc is not
// estimated yet. Neither "p" nor "wp" where watts are entered, and neither "o" nor "wo" where the
// Voc is. The server writes it only for a record of which estimateSays() holds.
inline void writeEstimateStatus(const Estimate &est, JsonObject out) {
  const unsigned harvest = (unsigned)est.harvestDays[0] + est.harvestDays[1];
  const unsigned fill = (unsigned)est.fillDays[0] + est.fillDays[1];
  const uint16_t pk = est.pkTenths[0] > est.pkTenths[1] ? est.pkTenths[0] : est.pkTenths[1];
  const uint16_t voc = est.vocTenths[0] > est.vocTenths[1] ? est.vocTenths[0] : est.vocTenths[1];
  if ((est.entered & ENTERED_WATTS) == 0) {
    if (harvest >= ESTIMATE_PANEL_DAYS && pk > 0) {
      JsonArray p = out["p"].to<JsonArray>();
      p.add(pk);
      p.add(estimateAmpsTenths(pk, est.volts));
      p.add(harvest);
    } else {
      out["wp"] = (fill >= ESTIMATE_PANEL_DAYS && fill >= ESTIMATE_FILLS_PER_HARVEST * harvest) ? "f" : "n";
    }
  }
  if ((est.entered & ENTERED_VOC) == 0) {
    if (fill >= ESTIMATE_PANEL_DAYS && voc >= ESTIMATE_LEAST_VOC_TENTHS) {
      JsonArray o = out["o"].to<JsonArray>();
      o.add(voc);
      o.add(fill);
    } else {
      out["wo"] = "n";
    }
  }
}

// The server's file of estimates: a head, then a line for each client whose record has a lastEnd
// (a day folded, or a save of another count of panels that moved it on), in the order of the
// server's table, each with a newline:
//   {"v":1,"t":<the time of the save>}
//   {"c":"<the client's id>","e":[lastEnd,count,entered,volts],"p":[pk0,pk1,harvest0,harvest1,
//    fill0,fill1,voc0,voc1]}   (one line)
// with [0] and [1] the half-years of the record (Estimate), times in UTC seconds, powers in
// tenths of a watt and voltages in tenths of a volt. "t" is 0 when the clock was not set and no
// earlier time was known. Both are written with snprintf(), and so of a width known to the byte:
// ESTIMATE_HEAD_MAX for the widest head, and ESTIMATE_LINE_FIXED and the id for the widest line,
// each with its newline (testEstimateSizes()). A later version may add keys, and elements at the
// end of "e" and "p", which this one passes over and does not write back. It changes "v" only for
// a change that this version would misread, and a file of another version is not read.
static const uint8_t ESTIMATE_VERSION = 1;
static const size_t ESTIMATE_HEAD_MAX = 23;
static const size_t ESTIMATE_LINE_FIXED = 81;
// The longest line that is read, with its newline: room for what a later version adds.
static const size_t ESTIMATE_LINE_MAX = 320;
static_assert(ESTIMATE_LINE_MAX >= ESTIMATE_LINE_FIXED + CLIENT_ID_MAX,
              "a line of the longest id at the widest figures is read");
// The file is saved at most this often, by the time in its head (estimateSaveDue()).
static const uint32_t ESTIMATE_SAVE_SEC = 86400UL;

// Whether a client's id can go into a line of the file as it is, with nothing to escape: 1 to
// CLIENT_ID_MAX characters, each a letter, a digit or one of ":_-.".
inline bool plainClientId(const char *id) {
  if (id == nullptr || id[0] == '\0' || strlen(id) > CLIENT_ID_MAX) {
    return false;
  }
  for (const char *c = id; *c != '\0'; ++c) {
    if (!(isalnum((unsigned char)*c) || *c == ':' || *c == '_' || *c == '-' || *c == '.')) {
      return false;
    }
  }
  return true;
}

// The head of the file, its newline included, into `out`: the length written, or 0 when it does
// not fit `size`.
inline size_t writeEstimateHead(uint32_t savedAt, char *out, size_t size) {
  if (out == nullptr) {
    return 0;
  }
  const int written =
      snprintf(out, size, "{\"v\":%u,\"t\":%lu}\n", (unsigned)ESTIMATE_VERSION, (unsigned long)savedAt);
  return fits(written, size) ? (size_t)written : 0;
}

// A head of writeEstimateHead() back: true for a JSON object whose "v" is a whole number equal to
// ESTIMATE_VERSION, and *savedAt is then its "t" where that is a time (isTime()) and 0 where it
// is not. Other keys are passed over. False for any other line, and also when there was no memory
// to read the line with: `noMemory`, when given, tells the two apart, as in readClientLine().
inline bool readEstimateHead(const char *line, uint32_t *savedAt, bool *noMemory = nullptr) {
  if (noMemory != nullptr) {
    *noMemory = false;
  }
  if (line == nullptr) {
    return false;
  }
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, line);
  if (error != DeserializationError::Ok) {
    if (noMemory != nullptr) {
      *noMemory = error == DeserializationError::NoMemory;
    }
    return false;
  }
  JsonObjectConst obj = doc.as<JsonObjectConst>();
  if (!obj["v"].is<uint8_t>() || obj["v"].as<uint8_t>() != ESTIMATE_VERSION) {
    return false;
  }
  JsonVariantConst t = obj["t"];
  if (savedAt != nullptr) {
    *savedAt = (t.is<uint32_t>() && isTime((double)t.as<uint32_t>())) ? t.as<uint32_t>() : 0UL;
  }
  return true;
}

// A client's line, its newline included, into `out`: the length written. 0 when there is nothing
// to write (an id that plainClientId() refuses, or a record whose lastEnd is not a time) or the
// line does not fit `size`. Of `entered` only ENTERED_WATTS and ENTERED_VOC are written, and
// `known` is not.
inline size_t writeEstimateLine(const char *uid, const Estimate &est, char *out, size_t size) {
  if (!plainClientId(uid) || !isTime((double)est.lastEnd) || out == nullptr) {
    return 0;
  }
  const int written = snprintf(out, size, "{\"c\":\"%s\",\"e\":[%lu,%u,%u,%u],\"p\":[%u,%u,%u,%u,%u,%u,%u,%u]}\n", uid,
                               (unsigned long)est.lastEnd, (unsigned)est.count,
                               (unsigned)(est.entered & (ENTERED_WATTS | ENTERED_VOC)), (unsigned)est.volts,
                               (unsigned)est.pkTenths[0], (unsigned)est.pkTenths[1], (unsigned)est.harvestDays[0],
                               (unsigned)est.harvestDays[1], (unsigned)est.fillDays[0], (unsigned)est.fillDays[1],
                               (unsigned)est.vocTenths[0], (unsigned)est.vocTenths[1]);
  return fits(written, size) ? (size_t)written : 0;
}

// A line of writeEstimateLine() back: the client's id into `uid` (CLIENT_ID_MAX + 1 characters
// hold any) and its record into *out, with `known` 0. False, with both unchanged, for a line that
// is not one, and also when there was no memory to read the line with: `noMemory`, when given,
// tells the two apart, as in readClientLine(). A line is one when it is a JSON object with an id
// ("c") that plainClientId() takes, whole (with no NUL in it), and that fits `uidSize`, an "e" of
// four elements or more and a "p" of eight or more, and each of those elements a whole number in
// its field's range: lastEnd a time, the count at most PANELS_MAX, `entered` at most 255 (of
// which only ENTERED_WATTS and ENTERED_VOC are kept), the volts 0, 12 or 24, the powers at most
// 65535, the voltages at most VOLTS_MAX, as readClient() takes a day's panel voltage, and the day
// counts at most 255. Other keys, and elements past those, are passed over: a later version may
// add them.
inline bool readEstimateLine(const char *line, char *uid, size_t uidSize, Estimate *out,
                             bool *noMemory = nullptr) {
  if (noMemory != nullptr) {
    *noMemory = false;
  }
  if (line == nullptr) {
    return false;
  }
  JsonDocument doc;
  const DeserializationError error = deserializeJson(doc, line);
  if (error != DeserializationError::Ok) {
    if (noMemory != nullptr) {
      *noMemory = error == DeserializationError::NoMemory;
    }
    return false;
  }
  JsonObjectConst obj = doc.as<JsonObjectConst>();
  // The id with the length that it was read with: an escaped NUL ("\u0000") in it ends it early as
  // a C string, and what comes before that could be another client's id.
  const JsonString c = obj["c"].as<JsonString>();
  const char *id = c.c_str();
  if (!plainClientId(id) || strlen(id) != c.size() || strlen(id) + 1 > uidSize || !obj["e"].is<JsonArrayConst>() ||
      !obj["p"].is<JsonArrayConst>()) {
    return false;
  }
  JsonArrayConst e = obj["e"].as<JsonArrayConst>();
  JsonArrayConst p = obj["p"].as<JsonArrayConst>();
  if (e.size() < 4 || p.size() < 8) {
    return false;
  }
  if (!e[0].is<uint32_t>() || !isTime((double)e[0].as<uint32_t>()) || !e[1].is<uint8_t>() ||
      e[1].as<uint8_t>() > PANELS_MAX || !e[2].is<uint8_t>() || !e[3].is<uint8_t>()) {
    return false;
  }
  const uint8_t volts = e[3].as<uint8_t>();
  if (volts != 0 && volts != 12 && volts != 24) {
    return false;
  }
  if (!p[0].is<uint16_t>() || !p[1].is<uint16_t>() || !p[2].is<uint8_t>() || !p[3].is<uint8_t>() ||
      !p[4].is<uint8_t>() || !p[5].is<uint8_t>() || !p[6].is<uint16_t>() || !p[7].is<uint16_t>()) {
    return false;
  }
  const uint16_t vocMost = (uint16_t)(VOLTS_MAX * 10.0f);
  if (p[6].as<uint16_t>() > vocMost || p[7].as<uint16_t>() > vocMost) {
    return false;
  }
  Estimate est;
  memset(&est, 0, sizeof(est));
  est.lastEnd = e[0].as<uint32_t>();
  est.count = e[1].as<uint8_t>();
  est.entered = (uint8_t)(e[2].as<uint8_t>() & (ENTERED_WATTS | ENTERED_VOC));
  est.volts = volts;
  est.pkTenths[0] = p[0].as<uint16_t>();
  est.pkTenths[1] = p[1].as<uint16_t>();
  est.harvestDays[0] = p[2].as<uint8_t>();
  est.harvestDays[1] = p[3].as<uint8_t>();
  est.fillDays[0] = p[4].as<uint8_t>();
  est.fillDays[1] = p[5].as<uint8_t>();
  est.vocTenths[0] = p[6].as<uint16_t>();
  est.vocTenths[1] = p[7].as<uint16_t>();
  memcpy(uid, id, strlen(id) + 1);
  *out = est;
  return true;
}

// The server's file of estimates, read a line at a time from `fp` into `buf` (ESTIMATE_LINE_MAX
// + 1 characters hold the longest line that is read, with its newline), as readClientLines()
// reads the file of panel days. Its first line is the head (readEstimateHead()), which gives
// *savedAt (0 until a head is read, and for a head without a time), and take(uid, est) is called
// for each line after it that is one (readEstimateLine()). A file whose first line is not a head
// of ESTIMATE_VERSION (one of another version, or no head) gives nothing, and each of its lines
// that is not empty is counted, the first one too. A line longer than `buf` is passed over whole.
// The number of lines that were not one, empty lines aside.
//
// `whole`, when given, is false when the file was not read to its end (a read error), or when a
// line could not be read for lack of memory; a head that could not be read so stops the reading
// there. As with readClientLines(), whoever would write the file again from what was taken has to
// read it again first.
template <typename Take>
inline unsigned readEstimateLines(FILE *fp, char *buf, size_t bufSize, Take take, uint32_t *savedAt,
                                  bool *whole = nullptr) {
  if (savedAt != nullptr) {
    *savedAt = 0;
  }
  unsigned refused = 0;
  bool unread = bufSize <= 1;  // a line that there was no memory to read, or nothing read at all
  bool skipping = false;       // in the rest of a line longer than `buf`
  bool head = true;            // the next line is the head
  bool ours = false;           // the head was one of ESTIMATE_VERSION
  while (bufSize > 1 && fgets(buf, (int)bufSize, fp) != nullptr) {
    const size_t len = strlen(buf);
    const bool ends = len > 0 && buf[len - 1] == '\n';
    if (skipping || (!ends && len + 1 >= bufSize)) {
      if (!skipping) {
        ++refused;
        head = false;
      }
      skipping = !ends;
      continue;
    }
    bool noMemory = false;
    if (head) {
      head = false;
      uint32_t at = 0;
      if (readEstimateHead(buf, &at, &noMemory)) {
        ours = true;
        if (savedAt != nullptr) {
          *savedAt = at;
        }
      } else if (noMemory) {
        // Without the head no line can be taken, and a line read later would not tell.
        unread = true;
        break;
      } else if (len > (ends ? 1u : 0u)) {
        ++refused;
      }
      continue;
    }
    char uid[CLIENT_ID_MAX + 1];
    Estimate est;
    if (ours && readEstimateLine(buf, uid, sizeof(uid), &est, &noMemory)) {
      take((const char *)uid, (const Estimate &)est);
    } else if (noMemory) {
      unread = true;
    } else if (len > (ends ? 1u : 0u)) {
      ++refused;
    }
  }
  if (whole != nullptr) {
    *whole = !unread && ferror(fp) == 0;
  }
  return refused;
}

// Takes a record read from the file (`kept`) into RAM's record of the same client (`held`). A
// record whose lastEnd is not a time changes nothing. With no record in RAM (lastEnd 0) it takes
// the file's. When both were made with a count of panels entered and the two counts differ, the
// newer one (by lastEnd, and RAM's at an equal one) stays whole. Otherwise both describe the same
// panels: they are put on the newer one's half-years (rollHalves()), and each half-year takes the
// higher best power and Voc and the larger of each count of days, so that a restore keeps both
// the backup's longer history and RAM's newer days. (A count of days is then the least that the
// two hold together: neither says which days the other has.) lastEnd becomes the later one, the
// count of panels is RAM's, or the file's while RAM has none, and `entered` and `volts` stay
// RAM's (they are read again after a restore). `known` is never changed. True when `held`
// changed.
inline bool mergeEstimate(Estimate *held, const Estimate &kept) {
  if (!isTime((double)kept.lastEnd)) {
    return false;
  }
  const uint8_t known = held->known;
  const bool otherPanels = kept.count != 0 && held->count != 0 && kept.count != held->count;
  if (held->lastEnd == 0 || (otherPanels && kept.lastEnd > held->lastEnd)) {
    *held = kept;
    held->known = known;
    return true;
  }
  if (otherPanels) {
    return false;
  }
  Estimate merged = *held;
  Estimate other = kept;
  const uint8_t heldHalf = halfOf(merged.lastEnd);
  const uint8_t keptHalf = halfOf(other.lastEnd);
  if (heldHalf < keptHalf) {
    rollHalves(&merged, keptHalf);
  } else if (keptHalf < heldHalf) {
    rollHalves(&other, heldHalf);
  }
  for (uint8_t k = 0; k < 2; ++k) {
    if (other.pkTenths[k] > merged.pkTenths[k]) {
      merged.pkTenths[k] = other.pkTenths[k];
    }
    if (other.vocTenths[k] > merged.vocTenths[k]) {
      merged.vocTenths[k] = other.vocTenths[k];
    }
    if (other.harvestDays[k] > merged.harvestDays[k]) {
      merged.harvestDays[k] = other.harvestDays[k];
    }
    if (other.fillDays[k] > merged.fillDays[k]) {
      merged.fillDays[k] = other.fillDays[k];
    }
  }
  if (other.lastEnd > merged.lastEnd) {
    merged.lastEnd = other.lastEnd;
  }
  if (merged.count == 0) {
    merged.count = other.count;
  }
  if (memcmp(&merged, held, sizeof(merged)) == 0) {
    return false;
  }
  *held = merged;
  return true;
}

// Whether the file of estimates is due to be saved at `now` (UTC seconds) by the time in its head
// (`savedAt`, readEstimateHead()): never while the clock is not set (isTime()), and otherwise when
// the file has no time, when its time is later than now (the clock was set back), or when it is
// ESTIMATE_SAVE_SEC or more before now.
inline bool estimateSaveDue(uint32_t savedAt, double now) {
  return isTime(now) &&
         (savedAt == 0 || (double)savedAt > now || now - (double)savedAt >= (double)ESTIMATE_SAVE_SEC);
}

}  // namespace panelday

#endif  // TANKALARM_PANEL_DAY_H
