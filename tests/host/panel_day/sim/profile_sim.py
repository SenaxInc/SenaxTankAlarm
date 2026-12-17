"""Half-hour charging profiles of simulated days, as the client reports them
(panelday::writeProfile()), to try the server's rules on.

It uses the panel and controller stand-ins of day_sim.py (a 70 W panel on a 75 Ah battery behind a
buck MPPT controller), with a load on the battery posts, an obstruction that can be set, the
controller's low-voltage disconnect, and a client that is off for a time. The controller's output
is solved with the battery's voltage (day_sim.charge_all()), so the charge watts are never more
than the panel gives after the converter's losses. A sanity check of the rules against textbook
behaviour, not field data.

    python3 profile_sim.py          # single days: the profile and what is read from its shape
"""
import math, os, sys
import numpy as np
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import day_sim as ds

STEP_S = 60


def simulate(g_peak, cloud, t_min, t_max, soc0, sunrise, sunset, load_a=0.10, derate=1.0, shade=None,
             shade_left=0.15, absorb_v=14.4, float_v=13.7, absorb_min=120, cap_ah=75.0, seed=7, gusty=0.0,
             offset_h=0.0, tilt_exp=1.3, lvd_soc=None, lvr_gain=0.04, on0=True, off=None):
    """One day, minute by minute. Returns lists of (hour, sun flag, charge watts, client on) and the
    end state (the battery's charge, and whether the client is on).
    shade: (from hour, to hour) with the panel in an obstruction's shadow, which leaves it
    shade_left of its light. gusty: how much passing cloud moves the light, minute to minute.
    offset_h: hours to add to the clock (the profile is by UTC half hours).
    lvd_soc: the controller cuts the load (the client with it) when the battery is down to this
    charge, and gives it back once the battery has gained lvr_gain: the client then polls nothing.
    off: (from hour, to hour) with the client off for another reason (it still draws its load)."""
    rng = np.random.default_rng(seed)
    soc = soc0
    on = on0
    state = "night"
    absorb_left = absorb_min * 60
    out = []
    cloud_now = 1.0
    for step in range(24 * 3600 // STEP_S):
        hour = step * STEP_S / 3600.0
        if sunrise < hour < sunset:
            g = g_peak * math.sin(math.pi * (hour - sunrise) / (sunset - sunrise)) ** tilt_exp
            if gusty > 0.0:
                # clouds that come and go: a slow random walk between clear and covered
                cloud_now = min(1.0, max(0.15, cloud_now + gusty * rng.standard_normal()))
                g *= cloud_now
            g *= cloud * derate
            if shade is not None and shade[0] <= hour < shade[1]:
                g *= shade_left
            g = max(g, 0.0)
        else:
            g = 0.0
        if lvd_soc is not None:
            if on and soc <= lvd_soc:
                on = False
            elif not on and soc >= lvd_soc + lvr_gain:
                on = True
        day_load = load_a
        load_a = day_load if on else 0.0
        amb = t_min + (t_max - t_min) * 0.5 * (1.0 + math.sin(math.pi * (hour - 9.0) / 12.0))
        tcell = amb + 0.03 * g
        v, i = ds.iv(g, tcell)
        voc = float(v[-1]) if len(v) > 1 else 0.0
        vb_rest = ds.ocv(soc) - load_a * ds.R_DISCHARGE
        tcomp = -0.030 * (amb - 25.0)
        v_abs = min(15.0, absorb_v + tcomp)
        v_flt = float_v + tcomp
        ic, va, vb = 0.0, voc, vb_rest
        if voc >= vb_rest + ds.START_MARGIN:
            if state == "night":
                state = "bulk"
                absorb_left = absorb_min * 60
            ic_all, va_all, vb_all, _ = ds.charge_all(v, i, soc, load_a)
            if state == "bulk" and vb_all >= v_abs:
                state = "absorb"
            if state == "bulk":
                ic, va, vb = ic_all, va_all, vb_all
            else:
                target = v_abs if state == "absorb" else v_flt
                i_need = max(0.0, (target - ds.ocv(soc)) / ds.r_charge(soc) + load_a)
                if i_need >= ic_all:
                    ic, va, vb = ic_all, va_all, vb_all   # the panel cannot hold the target
                else:
                    # from the panel's best point above the battery at rest towards its open-circuit
                    # voltage, to the first point that gives no more than the battery takes
                    ok = v >= vb_rest + ds.PASS_DROP
                    p = v[ok] * i[ok] * ds.EFF
                    k = int(np.argmax(p))
                    need_w = i_need * target / ds.EFF
                    right = v[ok] >= v[ok][k]
                    pw = v[ok][right] * i[ok][right]
                    idx = np.where(pw <= need_w)[0]
                    va = float(v[ok][right][idx[0]]) if len(idx) else float(v[ok][k])
                    ic, vb = i_need, target
                if state == "absorb":
                    absorb_left -= STEP_S
                    if absorb_left <= 0:
                        state = "float"
        else:
            state = "night"
        soc = max(0.0, min(1.0, soc + (ic - load_a) * STEP_S / 3600.0 / cap_ah))
        load_a = day_load
        sun = va >= vb + 1.0 or ic >= 0.2
        polled = on and not (off is not None and off[0] <= hour < off[1])
        out.append(((hour + offset_h) % 24.0, sun, ic * vb, polled))
    return out, soc, on


SLOT_MIN_SEC = 300     # a half hour is known with this much of it covered by polls, and has sun
                       # with this much sun
SLOT_SEC = 1800


def profile(polls):
    """What the client reports of the last 24 hours (panelday::writeProfile()): the best half hour's
    mean power, the energy, and 48 characters by UTC half hour: '-' not known, '.' no sun, '0' to
    '9' sun, the half hour's mean power in tenths of the best half hour's. The energy is counted as
    panelday::profileOf() counts it: a half hour with sun whole, at its polls' mean power, so that
    polls that missed part of it (a client that was off, or cut off by the low-voltage disconnect)
    take nothing from the day; any other half hour as its polls with sun read it."""
    energy = [0.0] * 48
    seen = [0] * 48
    sun = [0] * 48
    for hour, s, w, polled in polls:
        if not polled:
            continue
        b = int(hour * 2) % 48
        energy[b] += w * STEP_S if s else 0.0   # a poll without sun gives no energy
        seen[b] += STEP_S
        sun[b] += STEP_S if s else 0
    known = [seen[b] >= SLOT_MIN_SEC for b in range(48)]
    sunny = [known[b] and sun[b] >= SLOT_MIN_SEC for b in range(48)]
    mean = [energy[b] / seen[b] if sunny[b] else 0.0 for b in range(48)]
    best = max(mean)
    chars = []
    for b in range(48):
        if not known[b]:
            chars.append('-')
        elif not sunny[b]:
            chars.append('.')
        else:
            chars.append(str(min(9, int(10.0 * mean[b] / best)) if best > 0 else 0))
    wh = sum(mean[b] * SLOT_SEC if sunny[b] else energy[b] for b in range(48)) / 3600.0
    return best, wh, ''.join(chars)


if __name__ == '__main__':
    W = dict(sunrise=7.0, sunset=17.5)      # a winter day
    S = dict(sunrise=5.5, sunset=20.5)      # a summer day
    days = [
        ('winter clear, battery at 50% (takes all)', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.50, **W)),
        ('winter clear, battery at 80%', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.80, **W)),
        ('winter clear, battery full, load 0.1 A', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.97, **W)),
        ('winter clear, battery full, load 0.6 A', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.97, load_a=0.6, **W)),
        ('winter clear, battery full, load 1.5 A', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.97, load_a=1.5, **W)),
        ('summer clear hot, battery at 50%', dict(g_peak=1000, cloud=1.0, t_min=22, t_max=36, soc0=0.50, **S)),
        ('summer clear hot, battery full, load 0.1 A', dict(g_peak=1000, cloud=1.0, t_min=22, t_max=36, soc0=0.97, **S)),
        ('summer clear hot, battery full, load 0.6 A', dict(g_peak=1000, cloud=1.0, t_min=22, t_max=36, soc0=0.97, load_a=0.6, **S)),
        ('summer clear hot, battery at 90%', dict(g_peak=1000, cloud=1.0, t_min=22, t_max=36, soc0=0.90, **S)),
        ('winter overcast (10%), battery at 50%', dict(g_peak=900, cloud=0.10, t_min=6, t_max=12, soc0=0.50, **W)),
        ('winter haze (60%), battery at 50%', dict(g_peak=900, cloud=0.60, t_min=6, t_max=12, soc0=0.50, **W)),
        ('winter passing cloud, battery at 50%', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.50, gusty=0.10, **W)),
        ('winter passing cloud, battery full', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.97, gusty=0.10, **W)),
        ('summer passing cloud, battery at 50%', dict(g_peak=1000, cloud=1.0, t_min=22, t_max=36, soc0=0.50, gusty=0.10, seed=11, **S)),
        ('winter clear, panel down to 30%, battery at 50%', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.50, derate=0.3, **W)),
        ('winter clear, panel down to 30%, battery full', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.97, derate=0.3, **W)),
        ('winter clear, shade 10:30 to 11:45, battery at 50%', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.50, shade=(10.5, 11.75), **W)),
        ('winter clear, shade 10:30 to 11:45, battery full', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.97, shade=(10.5, 11.75), **W)),
        ('winter clear, shade 13:00 to 15:30, battery at 50%', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.50, shade=(13.0, 15.5), **W)),
        ('winter clear, shade 10:10 to 10:50, battery at 50%', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.50, shade=(10 + 1 / 6, 10 + 5 / 6), **W)),
        ('summer clear, shade 9:00 to 10:30, battery at 70%', dict(g_peak=1000, cloud=1.0, t_min=22, t_max=36, soc0=0.70, shade=(9.0, 10.5), **S)),
        ('winter clear, battery at 50%, the day by UTC (+6 h)', dict(g_peak=900, cloud=1.0, t_min=5, t_max=18, soc0=0.50, offset_h=6.0, **W)),
        ('summer clear, battery at 50%, the day by UTC (+5 h)', dict(g_peak=1000, cloud=1.0, t_min=22, t_max=36, soc0=0.50, offset_h=5.0, **S)),
    ]
    import rules_sim as rs
    for name, kw in days:
        polls, soc, _ = simulate(**kw)
        best, wh, prof = profile(polls)
        kind, working, allday, why = rs.shape(prof)
        print('%-52s best %5.1f W  %5.0f Wh  soc %3.0f%%' % (name, best, wh, soc * 100))
        print('   %s' % prof)
        print('   %s%s%s (%s)' % (('none', 'whole', 'cut')[kind], ', working' if working else '',
                                  ', all day' if allday else '', why))
