"""What the server reads from the profiles of the days it holds, on simulated fortnights: "weak
panel", "panel too small" and "shaded part of the day". TankAlarm_PanelDay.h has the rules in C++,
and this file keeps to its integer arithmetic so that the two can be compared day by day:
`python3 rules_sim.py --dump` writes every day and what is said after it, which make_fortnights.py
turns into ../fortnights.inc for the suite (testFortnights()).

Each day is simulated minute by minute with profile_sim.simulate() (a 70 W panel on a 75 Ah battery
behind a buck MPPT controller, a load on the battery posts, weather and an obstruction that can be
set); the battery's charge carries over from day to day, and so does a client that the controller's
low-voltage disconnect has cut off. A sanity check against textbook behaviour, not field data.

The rules are modelled in part. What a day's shape says (shape(), with the days the charger held)
and what the days read say (read(): those of the two weeks up to the newest, days_read()) follow
the header; of what holds a verdict once said (judge()), weak is held while the best is under
WEAK_END_PERCENT of the rated power or no day is read (not
its ends, in the header, on a poll at half the rated power or on a lower rated power, nor the days
before a higher rated power, which begin no weak there, as the days here carry no poll figure and
a fortnight has one rated power), and too small, never said while weak is, while a day is read
and more than SMALL_END_DAYS of the last 7 show the battery taking all (the header holds it
longer: until more than SMALL_END_DAYS also show the battery filling, fillShown(), and through
days with nothing read). Shade is held as the header holds it: while a half hour has SHADE_END_DAYS
witnesses with the envelope there up to NOTCH_HOLD_PERCENT of its shoulder, and then while the half
hours that last bore out each shadow at NOTCH_PERCENT hold one that no working day read has shown
gone against that shadow's own shoulder (held_slots(), apart_slots()); two fortnights reach that
hold, one of them with what shaded the panel taken away. The battery's rules are not here.
testFortnights() compares the two only on what its fortnights reach.

    python3 rules_sim.py            # the fortnights and what is said of each
    python3 rules_sim.py -v         # with every day's profile
    python3 rules_sim.py --dump     # every day, for make_fortnights.py
"""
import os, sys
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import profile_sim as ps

UNKNOWN, NOSUN = -2, -1
SLOTS = 48

# ------------------------------------------------------------------------------------------
# One day's shape
# ------------------------------------------------------------------------------------------
WINDOW_MIN = 12         # half hours from the first sun to the last
WORK_LEVEL = 7          # "at the day's best": this many tenths of the best half hour
TABLE_LEVEL = 8         # more than TABLE_PERCENT of the window at this level or above is a table,
TABLE_PERCENT = 60      # not a hill: the battery, not the sun, set the power
ALLDAY_PERCENT = 80     # the later half against the earlier half
EDGE_LEVEL = 1          # a first or last half hour of sun at this level or under is dawn or dusk
PLATEAU_LEVEL = 3       # after the day's best, a stretch within one level, at this level or above,
PLATEAU_COURSE_PERCENT = 50  # over which the sun's course fell to this share: the charger held it
STEP_LEVEL = 6               # a stretch that steps between this level and the one above it, over
STEP_COURSE_PERCENT = 62     # which the course fell to this share: held as well
FLOAT_COURSE_PERCENT = 67    # right after the best's half hours at TABLE_LEVEL or above, at one level

SHAPE_NONE, SHAPE_WHOLE, SHAPE_CUT = 0, 1, 2


def parse(prof):
    return [UNKNOWN if c == '-' else NOSUN if c == '.' else int(c) for c in prof]


def sun_span(sun):
    """sun: 48 booleans. The half hours from the end of the longest stretch without sun (the night),
    around the clock, to its start: the first with sun to the last with sun. [] without any, or
    with sun all around the clock. Of two stretches of the same length, the first from half hour 0."""
    if not any(sun) or all(sun):
        return []
    best_len, best_start = 0, 0
    for start in range(SLOTS):
        if sun[start] or not sun[(start - 1) % SLOTS]:
            continue                       # a stretch without sun starts where the one before had sun
        n = 0
        while not sun[(start + n) % SLOTS]:
            n += 1
        if n > best_len:
            best_len, best_start = n, start
    first = (best_start + best_len) % SLOTS
    return [(first + k) % SLOTS for k in range(SLOTS - best_len)]


def sun_course(k, n):
    """The sun's course over a sun's time of n half hours, at half hour k: a parabola from dawn
    to dusk, n * n at the middle."""
    return (2 * k + 1) * (2 * n - 2 * k - 1)


def charger_held(w):
    """w: the levels of the sun's time. After the day's first half hour at 9 tenths, a stretch of
    half hours within one level of each other, all at PLATEAU_LEVEL or above, over which the sun's
    course fell to PLATEAU_COURSE_PERCENT of what it was where the stretch began: the battery was
    full, and its charger, not the panel, set the power. A power that followed the sun would have
    fallen as far, and within one level from 3 tenths on it falls to no less than three fifths.
    A stretch that steps between STEP_LEVEL and the level above it is held once the course fell
    to STEP_COURSE_PERCENT: there such a power falls to no less than three quarters.
    Or the float after the absorption: right after the half hours at TABLE_LEVEL or above from
    the best on, a stretch at one level, at PLATEAU_LEVEL or above, over which the course fell to
    FLOAT_COURSE_PERCENT; at one level such a power falls to no less than three quarters
    (chargerHeld() in TankAlarm_PanelDay.h)."""
    n = len(w)
    best = next((k for k in range(n) if w[k] == 9), n)
    for a in range(best + 1, n):
        lo = hi = w[a]
        for b in range(a, n):
            lo, hi = min(lo, w[b]), max(hi, w[b])
            if hi - lo > 1 or lo < PLATEAU_LEVEL:
                break
            bar = STEP_COURSE_PERCENT if (lo, hi) == (STEP_LEVEL, STEP_LEVEL + 1) else PLATEAU_COURSE_PERCENT
            if sun_course(b, n) * 100 <= sun_course(a, n) * bar:
                return True
    a = best
    while a < n and w[a] >= TABLE_LEVEL:
        a += 1
    if a < n and w[a] >= PLATEAU_LEVEL:
        for b in range(a + 1, n):
            if w[b] != w[a]:
                break
            if sun_course(b, n) * 100 <= sun_course(a, n) * FLOAT_COURSE_PERCENT:
                return True
    return False


def shape(prof):
    """(kind, working, allday, why).
    SHAPE_WHOLE: the sun's whole time on the panel is in the profile, from dawn to dusk.
    SHAPE_CUT: its end is, its start is not: the client had no polls when the sun came up.
    SHAPE_NONE: neither, and nothing is read from the day's shape."""
    lv = parse(prof)
    span = sun_span([x >= 0 for x in lv])
    n = len(span)
    if n < WINDOW_MIN:
        return SHAPE_NONE, False, False, 'window %d' % n
    if any(lv[s] == UNKNOWN for s in span):
        return SHAPE_NONE, False, False, 'a gap in the window'
    w = [max(0, lv[s]) for s in span]
    start_seen = lv[(span[0] - 1) % SLOTS] == NOSUN or w[0] <= EDGE_LEVEL
    end_seen = lv[(span[-1] + 1) % SLOTS] == NOSUN or w[-1] <= EDGE_LEVEL
    if not end_seen:
        return SHAPE_NONE, False, False, 'no end'
    kind = SHAPE_WHOLE if start_seen else SHAPE_CUT
    third = n // 3
    mid = w[third:n - third]
    at_best = sum(1 for x in mid if x >= WORK_LEVEL)
    top = sum(1 for x in w if x >= TABLE_LEVEL)
    held = charger_held(w)
    working = at_best * 2 >= len(mid) and top * 100 <= n * TABLE_PERCENT and not held
    half = n // 2
    s1, s2 = sum(w[:half]), sum(w[n - half:])
    allday = kind == SHAPE_WHOLE and working and s2 * 100 >= s1 * ALLDAY_PERCENT
    return kind, working, allday, '%s n %d midday %d/%d top %d halves %d/%d%s' % (
        'whole' if kind == SHAPE_WHOLE else 'cut', n, at_best, len(mid), top, s2, s1, ' held' if held else '')


# ------------------------------------------------------------------------------------------
# The days read
# ------------------------------------------------------------------------------------------
WEAK_PERCENT = 50       # of the label
WEAK_END_PERCENT = 55   # weak stays said while the best is under this share of the rated power
NEAR_PERCENT = 75       # of the best power of the days read, and ...
NEAR_WH_PERCENT = 85    # ... of the most energy of any day read: a day "at the panel's level"
WEAK_DAYS = 3
SMALL_DAYS = 5          # of the days that ended within SMALL_WINDOW_SEC of the newest (the last 7)
SMALL_END_DAYS = 2      # "too small" stays said until no more than this many of them are left
SMALL_WINDOW_SEC = 156 * 3600
USUAL_WINDOW_SEC = 14 * 86400   # the days read: those that ended within this of the newest held
NOTCH_PERCENT = 50      # of the lower shoulder
NOTCH_HOLD_PERCENT = 70  # ... while "shade" is said: the envelope's notch, not the witnesses'
BRIGHT_PERCENT = 30     # a shoulder, of the envelope's top
WITNESS_DAYS = 4
SHADE_END_DAYS = 2      # "shade" stays said while a half hour has this many witness days
WITNESS_PERCENT = 50    # a witness day's shoulders, of the envelope's
SHADE_SHOULDERS = 3     # shadows held each with a shoulder of its own; from the third on they share one

VERDICT_WEAK, VERDICT_SMALL, VERDICT_SHADE = 1, 2, 4


def profiled(day):
    return day['pk'] > 0 and any(c != '-' for c in day['prof'])


def days_read(days):
    """The days read: those with a profile that ended within USUAL_WINDOW_SEC of the newest held
    (daysRead(), which also reads only the newer of two that ended less than 20 hours apart: the
    fortnights here hold none)."""
    newest_end = days[-1]['end'] if days else 0
    return [d for d in days if profiled(d) and newest_end - d['end'] <= USUAL_WINDOW_SEC]


def power(day):
    """Per half hour: the mean power in units of 1/200 of the day's best tenth of a watt (the
    middle of the level's band), None when not known."""
    lv = parse(day['prof'])
    return [None if x == UNKNOWN else 0 if x == NOSUN else (2 * x + 1) * day['pk'] for x in lv]


def envelope(days):
    """The best that any day read gave at each half hour, and the sun's time in it."""
    per = [power(d) for d in days_read(days)]
    env = [max([p[k] for p in per if p[k] is not None], default=0) for k in range(SLOTS)]
    return per, env, sun_span([e > 0 for e in env])


def shade_slots(days, min_days, notch_percent=NOTCH_PERCENT):
    """The half hours with a notch in the best that any day read gave at each half hour (at most
    notch_percent of its lower shoulder), seen on at least min_days of the days (each at most
    NOTCH_PERCENT of its own)."""
    per, env, span = envelope(days)
    top = max(env) if env else 0
    notch = []
    for i in range(1, len(span) - 1):
        k = span[i]
        left = max(env[s] for s in span[:i])
        right = max(env[s] for s in span[i + 1:])
        shoulder = min(left, right)
        if shoulder * 100 < top * BRIGHT_PERCENT or env[k] * 100 > shoulder * notch_percent:
            continue
        witnesses = 0
        for p in per:
            if p[k] is None:
                continue
            l = max([p[s] or 0 for s in span[:i]])
            r = max([p[s] or 0 for s in span[i + 1:]])
            if l * 100 >= left * WITNESS_PERCENT and r * 100 >= right * WITNESS_PERCENT and \
                    p[k] * 100 <= min(l, r) * NOTCH_PERCENT:
                witnesses += 1
        if witnesses >= min_days:
            notch.append(k)
    return notch


def shade_to_tell(days):
    """The half hours to name while shade is said, as the days show them: with WITNESS_DAYS
    witnesses, or else those that keep it said; [] when none does (shadeSlotsToTell())."""
    return shade_slots(days, WITNESS_DAYS) or shade_slots(days, SHADE_END_DAYS, NOTCH_HOLD_PERCENT)


def shade_to_keep(days):
    """The half hours kept to hold shade once said, as the days show them: with WITNESS_DAYS
    witnesses, or else with SHADE_END_DAYS at NOTCH_PERCENT, as shade begins (shadeSlotsToKeep())."""
    return shade_slots(days, WITNESS_DAYS) or shade_slots(days, SHADE_END_DAYS)


def shade_shoulder(days, kept):
    """The envelope's lower shoulder at the half hours `kept` (a mask), the highest of them, in
    tenths of a watt and 1 at the least; 0 when none is inside the sun's time (shadeShoulderOf())."""
    _, env, span = envelope(days)
    highest = 0
    for i in range(1, len(span) - 1):
        if not (kept >> span[i]) & 1:
            continue
        highest = max(highest, min(max(env[s] for s in span[:i]), max(env[s] for s in span[i + 1:])))
    return 0 if highest == 0 else max(1, (highest + 10) // 20)


def lit_slots(days, kept, shoulder):
    """The half hours of `kept` (a mask) that a working day gives lit where it could have shown the
    dip: its own shoulders at least WITNESS_PERCENT of `shoulder` (tenths of a watt), and the half
    hour at least NEAR_PERCENT of the lower of them and of `shoulder` (shadeSlotsLit())."""
    _, _, span = envelope(days)
    lit = 0
    for d in days_read(days):
        if not shape(d['prof'])[1]:
            continue
        p = power(d)
        for i in range(1, len(span) - 1):
            k = span[i]
            if not (kept >> k) & 1 or p[k] is None:
                continue
            l = max([p[s] or 0 for s in span[:i]])
            r = max([p[s] or 0 for s in span[i + 1:]])
            if min(l, r) * 100 >= shoulder * 20 * WITNESS_PERCENT and p[k] * 100 >= min(l, r) * NEAR_PERCENT \
                    and p[k] * 100 >= shoulder * 20 * NEAR_PERCENT:
                lit |= 1 << k
    return lit


def gone_slots(days, kept, shoulder):
    """The half hours of `kept` whose shadow a day shows gone: each run of them side by side, around
    the clock, with a half hour lit (lit_slots(); shadeSlotsGone())."""
    gone = lit_slots(days, kept, shoulder)
    while True:
        grown = (gone | gone << 1 | gone >> (SLOTS - 1) | gone >> 1 | gone << (SLOTS - 1)) & kept
        if grown == gone:
            return gone
        gone = grown


def apart_slots(kept, halves):
    """The half hours of `kept` (a mask) in runs side by side, around the clock, that neither hold
    nor touch any of `halves`: other shadows' (shadeSlotsApart())."""
    same = halves
    while True:
        grown = (same << 1 | same >> (SLOTS - 1) | same >> 1 | same << (SLOTS - 1)) & kept
        if not grown & ~same:
            return kept & ~same
        same |= grown


def shade_runs(halves):
    """The shadows of `halves` (a mask): its runs side by side, around the clock, in the order in which
    they begin from half hour 0, those from the SHADE_SHOULDERS-th on in the last (shadeRuns())."""
    full = (1 << SLOTS) - 1
    halves &= full
    if halves == full:
        return [full]
    runs = []
    for k in range(SLOTS):
        if not (halves >> k) & 1 or (halves >> ((k - 1) % SLOTS)) & 1:
            continue
        run, j = 0, k
        while (halves >> (j % SLOTS)) & 1:
            run |= 1 << (j % SLOTS)
            j += 1
        if len(runs) < SHADE_SHOULDERS:
            runs.append(run)
        else:
            runs[-1] |= run
    return runs


def held_slots(days, kept, shoulders):
    """The half hours of `kept` that still hold shade: those of each shadow that no day shows gone
    against its own shoulder, shoulders[k] (shadeSlotsHeld())."""
    held = 0
    for k, run in enumerate(shade_runs(kept)):
        if shoulders[k]:
            held |= run & ~gone_slots(days, run, shoulders[k])
    return held


def read(days, label_w):
    """days: oldest first, each {'end': s, 'pk': tenths of W, 'wh': Wh, 'prof': 48 chars}.
    label_w 0: no label. What the days say, before what was said before is taken into account."""
    out = dict(best=0, below=False, work_days=0, weak=False, small_days=0, small=False, cut_days=0)
    held = days_read(days)
    if not held:
        return out
    best = max(d['pk'] for d in held)
    most = max(d['wh'] for d in held)
    out['best'] = best
    newest_end = days[-1]['end']

    def near(d, kind):
        if d['pk'] * 100 < best * NEAR_PERCENT:
            return False
        return kind == SHAPE_CUT or d['wh'] * 100 >= most * NEAR_WH_PERCENT

    for d in held:
        kind, working, allday, _ = shape(d['prof'])
        if kind == SHAPE_NONE or not near(d, kind):
            continue
        if working:
            out['work_days'] += 1
        if newest_end - d['end'] <= SMALL_WINDOW_SEC and (allday or (kind == SHAPE_CUT and working)):
            out['small_days'] += 1
            if kind == SHAPE_CUT:
                out['cut_days'] += 1
    if label_w > 0:
        out['below'] = best * 100 < label_w * 10 * WEAK_PERCENT
        out['weak'] = out['below'] and out['work_days'] >= WEAK_DAYS
        out['small'] = not out['below'] and out['small_days'] >= SMALL_DAYS
    return out


def judge(said, days, label_w, kept=0, shoulders=(0,) * SHADE_SHOULDERS):
    """What is said after the newest day, given what was said before it (VERDICT_... bits), and
    the half hours that last bore shade out (a mask) with a shoulder for each shadow."""
    r = read(days, label_w)
    now = 0
    held_below = r['best'] > 0 and r['best'] * 100 < label_w * 10 * WEAK_END_PERCENT
    if r['weak'] or (said & VERDICT_WEAK and label_w > 0 and (held_below or not days_read(days))):
        now |= VERDICT_WEAK
    if not (now & VERDICT_WEAK) and (r['small'] or (said & VERDICT_SMALL and label_w > 0 and r['best'] > 0
                                                    and not r['below'] and r['small_days'] > SMALL_END_DAYS)):
        now |= VERDICT_SMALL
    shade_said = bool(said & VERDICT_SHADE)
    if shade_slots(days, SHADE_END_DAYS if shade_said else WITNESS_DAYS,
                   NOTCH_HOLD_PERCENT if shade_said else NOTCH_PERCENT) or \
            (shade_said and held_slots(days, kept, shoulders)):
        now |= VERDICT_SHADE
    return now, r


# ------------------------------------------------------------------------------------------
# Fortnights
# ------------------------------------------------------------------------------------------
W = dict(sunrise=7.0, sunset=17.5, g_peak=900, t_min=5, t_max=18)       # winter days
S = dict(sunrise=5.5, sunset=20.5, g_peak=1000, t_min=22, t_max=36)     # summer days

CLEAR = dict(cloud=1.0)
HAZE = dict(cloud=0.7)
GREY = dict(cloud=0.25)
DIM = dict(cloud=0.14)
DARK = dict(cloud=0.10)
BROKEN = dict(cloud=1.0, gusty=0.10)
PATCHY = dict(cloud=0.8, gusty=0.05)

DAY0 = 1796000000 - 1796000000 % 86400 + 5 * 3600      # a daily report at 05:00 UTC


def fortnight(season, weather, soc0=0.6, days=14, seed=1, off_days=None, change=None, **kw):
    """weather: a string of c (clear) h (haze) g (grey) o (dim overcast) d (dark overcast) b (broken)
    p (patchy). off_days: {day number: (from hour, to hour)} with the client off for a reason of its
    own. change: {day number: arguments} that hold from that day on (shade=None: what shaded the
    panel taken away)."""
    kinds = dict(c=CLEAR, h=HAZE, g=GREY, o=DIM, d=DARK, b=BROKEN, p=PATCHY)
    soc = soc0
    on = True
    out = []
    for n in range(days):
        sky = dict(kinds[weather[n % len(weather)]])
        args = dict(season)
        args.update(sky)
        args.update(kw)
        for since, what in sorted((change or {}).items()):
            if n >= since:
                args.update(what)
        if off_days and n in off_days:
            args['off'] = off_days[n]
        polls, soc, on = ps.simulate(soc0=soc, seed=seed * 100 + n, on0=on, **args)
        best, wh, prof = ps.profile(polls)
        out.append(dict(end=DAY0 + n * 86400, pk=int(best * 10 + 0.5), wh=int(wh + 0.5), prof=prof, soc=soc))
    return out


LVD = dict(lvd_soc=0.05)

SCENES = [
    # name, label W, expected (weak, small, shade?), fortnight arguments
    ('healthy, light load, clear winter', 70, (False, False, False), dict(season=W, weather='c', soc0=0.9)),
    ('healthy, light load, mixed winter', 70, (False, False, False), dict(season=W, weather='cbgcdhbcpgcbdc', soc0=0.9)),
    ('healthy, light load, clear summer', 70, (False, False, False), dict(season=S, weather='c', soc0=0.9)),
    ('healthy, light load, mixed summer', 70, (False, False, False), dict(season=S, weather='cbpchbcgbcpcbh', soc0=0.9)),
    ('healthy, after a flat battery, clear winter', 70, (False, False, False), dict(season=W, weather='c', soc0=0.15)),
    ('healthy, grey fortnight, hungry battery', 70, (False, False, False), dict(season=W, weather='gdgdggdgdgggdg', soc0=0.4)),
    ('healthy, grey fortnight with haze days, hungry', 70, (False, False, False), dict(season=W, weather='gdhgdgghdgdgdh', soc0=0.4, load_a=1.0)),
    ('panel too small: load 2 A, clear winter', 70, (False, True, False), dict(season=W, weather='c', soc0=0.5, load_a=2.0)),
    ('panel too small: load 2 A, mixed winter', 70, (False, None, False), dict(season=W, weather='ccbcchccgccbcc', soc0=0.5, load_a=2.0)),
    ('panel too small: load 3 A, clear summer', 70, (False, True, False), dict(season=S, weather='c', soc0=0.5, load_a=3.0)),
    ('weak panel (30%), load 0.5 A, clear winter', 70, (True, False, False), dict(season=W, weather='c', soc0=0.5, load_a=0.5, derate=0.3)),
    ('weak panel (30%), load 0.5 A, mixed winter', 70, (True, False, False), dict(season=W, weather='cbgcchbcpgcbdc', soc0=0.5, load_a=0.5, derate=0.3)),
    ('weak panel (30%), light load, clear summer', 70, (None, False, False), dict(season=S, weather='c', soc0=0.9, derate=0.3)),
    ('weak panel (20%), light load, clear winter', 70, (True, False, False), dict(season=W, weather='c', soc0=0.6, derate=0.2)),
    ('two panels, one dead (label 140 W), load 1 A', 140, (None, None, False), dict(season=W, weather='c', soc0=0.5, load_a=1.0)),
    ('shade 10:30 to 11:45, hungry, clear winter', 70, (False, None, True), dict(season=W, weather='c', soc0=0.3, load_a=1.5, shade=(10.5, 11.75))),
    ('shade 10:30 to 11:45, hungry, mixed winter', 70, (False, None, True), dict(season=W, weather='cbcchcbcgccbcc', soc0=0.3, load_a=1.5, shade=(10.5, 11.75))),
    ('shade 13:00 to 15:30, hungry, mixed winter', 70, (False, None, True), dict(season=W, weather='ccbchccbcgcccb', soc0=0.3, load_a=1.5, shade=(13.0, 15.5))),
    ('shade 9:00 to 10:30, hungry, mixed summer', 70, (False, None, True), dict(season=S, weather='cbcchcbcpccbcc', soc0=0.3, load_a=2.5, shade=(9.0, 10.5))),
    ('shade 10:30 to 11:45, light load (battery full)', 70, (False, False, None), dict(season=W, weather='c', soc0=0.95, shade=(10.5, 11.75))),
    ('no shade, broken cloud every day, hungry', 70, (False, None, False), dict(season=W, weather='b', soc0=0.3, load_a=1.5)),
    ('no shade, patchy and broken, hungry, summer', 70, (False, None, False), dict(season=S, weather='pbbpbpbbpbpbbp', soc0=0.3, load_a=2.5)),
    ('no label set: weak panel, shade 13:00 to 15:30', 0, (False, False, True), dict(season=W, weather='c', soc0=0.3, load_a=1.0, derate=0.3, shade=(13.0, 15.5))),
    # with the controller's low-voltage disconnect: the client is off from a flat battery until
    # the sun has put some charge back
    ('too small, cut off each night: load 2 A, clear winter', 70, (False, True, False), dict(season=W, weather='c', soc0=0.3, load_a=2.0, **LVD)),
    ('too small, cut off each night: load 2 A, mixed winter', 70, (False, None, False), dict(season=W, weather='ccbcchccgccbcc', soc0=0.3, load_a=2.0, **LVD)),
    ('too small, cut off each night: load 3 A, clear summer', 70, (False, True, False), dict(season=S, weather='c', soc0=0.3, load_a=3.0, **LVD)),
    ('weak panel (30%), cut off each night: load 0.7 A, clear', 70, (True, False, False), dict(season=W, weather='c', soc0=0.3, load_a=0.7, derate=0.3, **LVD)),
    ('worn battery (6 Ah left), cut off each night, clear', 70, (False, False, False), dict(season=W, weather='c', soc0=0.5, load_a=0.5, cap_ah=6.0, **LVD)),
    ('worn battery (15 Ah left), load 1 A, cut off, clear', 70, (False, None, False), dict(season=W, weather='c', soc0=0.5, load_a=1.0, cap_ah=15.0, **LVD)),
    ('healthy, cut off twice after grey days, then clear', 70, (False, False, False), dict(season=W, weather='ddddcccccccccc', soc0=0.25, load_a=0.6, **LVD)),
    ('healthy, client restarted at 10:00 on five days', 70, (False, False, False), dict(season=W, weather='c', soc0=0.9, off_days={9: (0, 10), 10: (0, 10), 11: (0, 10), 12: (0, 10), 13: (0, 10)})),
    ('hungry (1.5 A), client off 0:00 to 10:00 every day', 70, (False, None, False), dict(season=W, weather='c', soc0=0.5, load_a=1.5, off_days={n: (0, 10) for n in range(14)})),
    ('shade 13:00 to 15:30, cut off each night, clear', 70, (False, None, True), dict(season=W, weather='c', soc0=0.3, load_a=2.0, shade=(13.0, 15.5), **LVD)),
    ('healthy, full battery, client off until 10:00 daily', 70, (False, False, False), dict(season=W, weather='c', soc0=0.95, off_days={n: (0, 10) for n in range(14)})),
    ('healthy, load 0.6 A, client off until 10:00 daily', 70, (False, False, False), dict(season=W, weather='c', soc0=0.9, load_a=0.6, off_days={n: (0, 10) for n in range(14)})),
    ('healthy, load 0.6 A, client off until 9:00, summer', 70, (False, False, False), dict(season=S, weather='c', soc0=0.9, load_a=0.6, off_days={n: (0, 9) for n in range(14)})),
    ('healthy, load 1 A, client off until 11:00 daily', 70, (False, False, False), dict(season=W, weather='c', soc0=0.9, load_a=1.0, off_days={n: (0, 11) for n in range(14)})),
    # The grey days that show the dip witness it no more once a clear day has set the shoulders four
    # times as high: the half hours kept hold shade. Without a label, so that only shade is judged.
    ('shade 10:30 to 11:45 in grey days, then one clear day', 0, (False, False, True), dict(season=W, weather='gggggc' + 'g' * 8, soc0=0.3, load_a=1.5, shade=(10.5, 11.75))),
    # Held from the clear day on; what shaded the panel taken away the day after, which is dim and
    # gives its half hours under three quarters of the shoulder kept; the next clear day ends it.
    ('shade 10:30 to 11:45 taken away: dim day, then clear', 0, (False, False, False), dict(season=W, weather='ggggcoc' + 'c' * 7, soc0=0.3, load_a=1.5, shade=(10.5, 11.75), change={5: dict(shade=None)})),
]


def mask(slots):
    return sum(1 << k for k in slots)


def run(scene):
    """The days, what is said after each, the last day's reading, and after each day what the
    C++ is checked against: the reading and the shaded half hours at both counts of days (with 2,
    at the bar that holds shade)."""
    name, label, expect, kw = scene
    days = fortnight(**kw)
    said = 0
    kept, shoulders = 0, [0] * SHADE_SHOULDERS
    trail = []
    held = []
    r = None
    detail = []
    for d in days:
        held = (held + [d])[-14:]
        said, r = judge(said, held, label, kept, shoulders)
        if not said & VERDICT_SHADE:
            kept, shoulders = 0, [0] * SHADE_SHOULDERS
        else:
            # ClientPanel::verdictChange(): the half hours that bear shade out, with their own
            # shoulder, and beside them the other shadows kept that no day shows gone; while none
            # bears it out, those of a shadow whose dip the days still show as they were.
            bearing = mask(shade_to_keep(held))
            if bearing:
                now = bearing | (apart_slots(kept, bearing) & held_slots(held, kept, shoulders))
            else:
                apart = apart_slots(kept, mask(shade_slots(held, SHADE_END_DAYS, NOTCH_HOLD_PERCENT)))
                now = (kept & ~apart) | (apart & held_slots(held, kept, shoulders))
            was = shade_runs(kept)
            mine = []
            for run in shade_runs(now):
                shown = run & bearing
                s = shade_shoulder(held, shown) if shown else 0
                for j, old in enumerate(was):
                    if old & run & ~bearing:
                        s = max(s, shoulders[j])
                mine.append(s)
            kept, shoulders = now, mine + [0] * (SHADE_SHOULDERS - len(mine))
        trail.append(said)
        detail.append((r['best'], int(r['below']), r['work_days'], r['small_days'], r['cut_days'],
                       mask(shade_slots(held, WITNESS_DAYS)),
                       mask(shade_slots(held, SHADE_END_DAYS, NOTCH_HOLD_PERCENT))))
    return days, trail, r, detail


if __name__ == '__main__':
    verbose = '-v' in sys.argv
    dump = '--dump' in sys.argv
    wrong = 0
    for scene in SCENES:
        name, label, expect, kw = scene
        days, trail, r, detail = run(scene)
        said = trail[-1]
        got = (bool(said & VERDICT_WEAK), bool(said & VERDICT_SMALL), bool(said & VERDICT_SHADE))
        marks = []
        for e, g in zip(expect, got):
            marks.append('?' if e is None else ('ok' if e == g else 'WRONG'))
        wrong += marks.count('WRONG')
        if dump:
            print('# %s' % name)
            for d, t, x in zip(days, trail, detail):
                kind, working, allday, _ = shape(d['prof'])
                print('%d %d %d %d %s %d %d %d %d %d %d %x %x %d %d %d' % (
                    (label, d['end'], d['pk'], d['wh'], d['prof'], t) + x + (kind, int(working), int(allday))))
            continue
        slots = shade_slots(days, WITNESS_DAYS)
        print('%-56s weak %-5s small %-5s shade %-22s [%s]' % (
            name, got[0], got[1], [s / 2 for s in slots], ' '.join(marks)))
        print('     best %.1f W of %d W, %d working days at that level, %d of the last 7 took all (%d of them cut); battery %d%% to %d%%; said day by day %s' % (
            r['best'] / 10.0, label, r['work_days'], r['small_days'], r['cut_days'], kw.get('soc0', 0.6) * 100,
            days[-1]['soc'] * 100, ''.join(str(t) for t in trail)))
        if verbose:
            for d in days:
                kind, w, a, why = shape(d['prof'])
                print('     %s %5.1f W %4d Wh  %s%s  %s' % (d['prof'], d['pk'] / 10.0, d['wh'],
                                                           'W' if w else '-', 'A' if a else '-', why))
    if not dump:
        print('%d verdicts differ from what was expected' % wrong)
