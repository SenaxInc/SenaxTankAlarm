"""One-day simulations of a SunSaver-like MPPT controller on the KC70 model, to try the
panel rules on. A sanity check of the rules against textbook panel behaviour, not field data.

Controller model (buck MPPT): at night the array input reads the panel's open-circuit voltage
(0 without light). It charges when the panel's open-circuit voltage is at least START_MARGIN
above the battery. In bulk it holds the array at the voltage of most power that is at least
PASS_DROP above the battery. At absorption and float it takes only what the battery accepts,
which moves the array towards its open-circuit voltage, or all the panel gives when that is less.
All the panel gives is solved with the battery's voltage (charge_all()): the current times the
battery's voltage is the panel's power after EFF, that voltage rises with the current, and the
array stays PASS_DROP above it.
"""
import math
import numpy as np
import pv_model as pv

N, RS, RSH = 1.00, 0.47, 5000.0   # the fit of pv_model.py
START_MARGIN = 1.0
PASS_DROP = 0.3
EFF = 0.95
LOAD_A = 0.10                      # the TankAlarm's draw, on the battery posts
R_DISCHARGE = 0.03                 # the battery's resistance while the load takes more than the charge
CAP_AH = 75.0
STEP_S = 60


def iv(g, tcell, cells=36, extra_rs=0.0, rsh=None):
    """Arrays V, I of the panel's curve at this sun and cell temperature."""
    if g <= 0.01:
        return np.array([0.0]), np.array([0.0])
    iph_ref, i0_ref, _ = pv.params_ref(N, RS, RSH)
    t = tcell + 273.15
    frac = cells / pv.NS
    a = N * cells * pv.K * t / pv.Q
    iph = iph_ref * (g / 1000.0) * (1.0 + pv.ALPHA_ISC * (t - pv.TREF))
    i0 = i0_ref * (t / pv.TREF) ** 3 * np.exp((pv.EG * pv.Q / (N * pv.K)) * (1.0 / pv.TREF - 1.0 / t))
    rs = RS * frac + extra_rs
    rsh_eff = (RSH if rsh is None else rsh) * frac
    vd_max = a * np.log(iph / i0 + 1.0) * 1.01 + 0.2
    vd = np.linspace(0.0, vd_max, 1500)
    i = iph - i0 * np.expm1(vd / a) - vd / rsh_eff
    v = vd - i * rs
    keep = (i >= 0.0) & (v >= 0.0)
    if not keep.any():
        return np.array([0.0]), np.array([0.0])
    return v[keep], i[keep]


def ocv(soc):
    return 11.8 + 1.0 * max(0.0, min(1.0, soc))


def r_charge(soc):
    # the battery's resistance to charge: small until 80% full, then steep. At 90% it takes
    # about 2.5 A at 14.4 V, at 97% about 0.5 A, full about 0.3 A.
    return 0.03 + 5.3 * (max(0.0, min(1.0, soc) - 0.8) / 0.2) ** 3


def charge_all(v, i, soc, load, ocv_of=ocv, r_of=r_charge, r_dis=R_DISCHARGE):
    """What the controller gives the battery when it passes on all the panel can give: (ic, va,
    vb, p), its output current, the array's voltage, the battery's voltage and the power, with
    ic * vb = p. v, i: the panel's curve (iv()); load: the current drawn on the battery posts.
    The battery's voltage rises with the current, so the two are solved together: at each point
    of the curve the battery takes the point's power after EFF, p, at vb = ocv + (ic - load) * r,
    with r the resistance to charge (r_of) while ic >= load and r_dis below it, so that ic is the
    positive root of r * ic^2 + (ocv - load * r) * ic - p = 0. The controller works at the point
    of most power that is at least PASS_DROP above the battery's voltage which that point's own
    power makes: where finding the power above the battery's voltage and that voltage from the
    power, in turn, would settle (with a full battery's high resistance such rounds can swing
    without settling)."""
    ocv_v = ocv_of(soc)
    p = v * i * EFF
    r = np.where(p >= load * ocv_v, r_of(soc), r_dis)
    b = ocv_v - load * r
    root = np.sqrt(b * b + 4.0 * r * p)
    with np.errstate(divide="ignore", invalid="ignore"):     # each form where it does not cancel
        ic = np.where(b > 0.0, 2.0 * p / (b + root), (root - b) / (2.0 * r))
    vb = ocv_v + (ic - load) * r
    ok = v >= vb + PASS_DROP
    if not ok.any():
        return 0.0, float(v[-1]), ocv_v - load * r_dis, 0.0
    k = int(np.argmax(np.where(ok, p, -1.0)))
    assert ic[k] * vb[k] <= p[k] * (1.0 + 1e-9), "more into the battery than the panel gives"
    return float(ic[k]), float(v[k]), float(vb[k]), float(p[k])


def run_day(name, g_peak, cloud, t_min, t_max, soc0, sunrise=6.0, sunset=20.0, cells=36, extra_rs=0.0,
            open_from=None, open_to=None, derate=1.0, dead=False, absorb_v=14.4, float_v=13.7, absorb_min=120):
    soc = soc0
    state = "night"
    absorb_left = absorb_min * 60
    old_dl = new_sun = bulk = absb = flt = 0
    av_max = p_max = 0.0
    ah_in = 0.0
    bv_min, bv_max = 99.0, 0.0
    rng = np.random.default_rng(7)
    for step in range(24 * 3600 // STEP_S):
        hour = step * STEP_S / 3600.0
        # sun on the panel
        if sunrise < hour < sunset:
            g = g_peak * math.sin(math.pi * (hour - sunrise) / (sunset - sunrise)) ** 1.3
            g *= cloud * (1.0 + 0.15 * rng.standard_normal() * (cloud < 0.9)) * derate
            g = max(g, 0.0)
        else:
            g = 0.0
        amb = t_min + (t_max - t_min) * 0.5 * (1.0 + math.sin(math.pi * (hour - 9.0) / 12.0))
        tcell = amb + 0.03 * g
        if dead or (open_from is not None and open_from <= hour < open_to):
            v, i = np.array([0.0]), np.array([0.0])
        else:
            v, i = iv(g, tcell, cells=cells, extra_rs=extra_rs)
        voc = float(v[-1]) if len(v) > 1 else 0.0
        vb_rest = ocv(soc) - LOAD_A * R_DISCHARGE
        tcomp = -0.030 * (amb - 25.0)          # the controller's temperature compensation, lead-acid
        v_abs = min(15.0, absorb_v + tcomp)
        v_flt = float_v + tcomp
        ic = 0.0
        va = voc
        vb = vb_rest
        if voc >= vb_rest + START_MARGIN:
            if state == "night":
                state = "bulk"
                absorb_left = absorb_min * 60
            # the most the panel can put into the battery, and the battery's voltage with it
            ic_all, va_all, vb_all, _ = charge_all(v, i, soc, LOAD_A)
            if state == "bulk" and vb_all >= v_abs:
                state = "absorb"
            if state == "bulk":
                ic, va, vb = ic_all, va_all, vb_all
            else:
                target = v_abs if state == "absorb" else v_flt
                i_need = max(0.0, (target - ocv(soc)) / r_charge(soc) + LOAD_A)
                if i_need >= ic_all:
                    ic, va, vb = ic_all, va_all, vb_all   # the panel cannot hold the target
                else:
                    # from the panel's best point above the battery at rest towards its open-circuit
                    # voltage, to the first point that gives no more than the battery takes
                    ok = v >= vb_rest + PASS_DROP
                    p = v[ok] * i[ok] * EFF
                    k = int(np.argmax(p))
                    need_w = i_need * target / EFF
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
        soc = max(0.0, min(1.0, soc + (ic - LOAD_A) * STEP_S / 3600.0 / CAP_AH))
        # what a 60 s poll would tally
        minutes = STEP_S / 60.0
        if va > vb + 3.0:
            old_dl += minutes
        if va >= vb + 1.0 or ic >= 0.2:
            new_sun += minutes
        if state == "bulk":
            bulk += minutes
        elif state == "absorb":
            absb += minutes
        elif state == "float":
            flt += minutes
        av_max = max(av_max, va)
        p_max = max(p_max, ic * vb)
        ah_in += max(0.0, ic - LOAD_A) * STEP_S / 3600.0
        bv_min, bv_max = min(bv_min, vb), max(bv_max, vb)
    return dict(name=name, old_dl=old_dl, sun=new_sun, bulk=bulk, absb=absb, flt=flt, av_max=av_max, p_max=p_max,
                ah_in=ah_in, bv_min=bv_min, bv_max=bv_max, soc_end=soc)


def verdict(d, daylight):
    """The day tracker's verdict (TankAlarm_ChargeDay.h judge(), no cold limit), with a given daylight."""
    if daylight < 30:
        return "dark"
    if d["flt"] >= 10:
        return "full"
    if d["absb"] >= 10:
        return "topped_up"
    if d["ah_in"] >= 0.5:
        return "short"
    return "no_charge"


if __name__ == "__main__":
    days = [
        run_day("healthy, clear hot day, battery full", 1000, 1.0, 22, 36, 0.97),
        run_day("healthy, clear hot day, battery at 50%", 1000, 1.0, 22, 36, 0.50),
        run_day("healthy, clear mild day, battery at 50%", 900, 1.0, 8, 20, 0.50, sunrise=7.0, sunset=18.0),
        run_day("healthy, clear cold day, battery full", 800, 1.0, -8, 4, 0.97, sunrise=7.5, sunset=17.5),
        run_day("healthy, heavy overcast, battery full", 900, 0.10, 6, 12, 0.97, sunrise=7.0, sunset=18.0),
        run_day("healthy, heavy overcast, battery at 50%", 900, 0.10, 6, 12, 0.50, sunrise=7.0, sunset=18.0),
        run_day("panel circuit open, clear day", 900, 1.0, 5, 18, 0.80, sunrise=7.0, sunset=17.5, dead=True),
        run_day("half the cells lost, clear mild day", 900, 1.0, 5, 18, 0.80, sunrise=7.0, sunset=17.5, cells=18),
        run_day("half the cells lost, clear very cold day, battery low", 800, 1.0, -20, -8, 0.10, sunrise=7.5, sunset=17.5, cells=18),
        run_day("joint gone to 50 ohm, clear day, battery at 50%", 900, 1.0, 5, 18, 0.50, sunrise=7.0, sunset=17.5, extra_rs=50.0),
        run_day("joint gone to 4 ohm, clear day, battery at 50%", 900, 1.0, 5, 18, 0.50, sunrise=7.0, sunset=17.5, extra_rs=4.0),
        run_day("drops out 10:30 to 16:30, clear day, battery full", 900, 1.0, 5, 18, 0.97, sunrise=7.0, sunset=17.5, open_from=10.5, open_to=16.5),
        run_day("panel down to 30%, clear day, battery at 50%", 900, 1.0, 5, 18, 0.50, sunrise=7.0, sunset=17.5, derate=0.3),
        run_day("panel down to 30%, clear day, battery full", 900, 1.0, 5, 18, 0.97, sunrise=7.0, sunset=17.5, derate=0.3),
    ]
    hdr = "%-52s %7s %7s %6s %6s %5s %5s %5s %6s %6s %6s  %-10s %-10s"
    print(hdr % ("day", "old dl", "new sun", "avMax", "pMax", "bulk", "abs", "flt", "Ah in", "bvMin", "bvMax", "old", "new"))
    for d in days:
        print("%-52s %7.0f %7.0f %6.1f %6.1f %5.0f %5.0f %5.0f %6.1f %6.2f %6.2f  %-10s %-10s" % (
            d["name"], d["old_dl"], d["sun"], d["av_max"], d["p_max"], d["bulk"], d["absb"], d["flt"], d["ah_in"],
            d["bv_min"], d["bv_max"], verdict(d, d["old_dl"]), verdict(d, d["sun"])))
