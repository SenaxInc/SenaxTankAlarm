"""Single-diode model of a 36-cell module fitted to the Kyocera KC70 label:
Voc 21.5 V, Isc 4.35 A, Vmp 16.9 V, Imp 4.14 A at 1000 W/m2 and 25 C cell temperature.
Used to check the detection rules, not to predict the field to a tenth of a volt.

The curve is traced by the diode voltage Vd = V + I*Rs, which gives V and I without solving:
  I = Iph - I0*(exp(Vd/a) - 1) - Vd/Rsh,   V = Vd - I*Rs
"""
import numpy as np

K = 1.380649e-23
Q = 1.602176634e-19
EG = 1.12  # eV, silicon
TREF = 298.15
VOC, ISC, VMP, IMP = 21.5, 4.35, 16.9, 4.14
NS = 36
ALPHA_ISC = 0.0005  # per C, typical crystalline silicon


def curve(iph, i0, a, rs, rsh, points=4000):
    vd_max = a * np.log(iph / i0 + 1.0) * 1.02 + 0.5
    vd = np.linspace(0.0, vd_max, points)
    i = iph - i0 * np.expm1(vd / a) - vd / rsh
    v = vd - i * rs
    keep = (i >= 0.0) & (v >= 0.0)
    return v[keep], i[keep], vd, iph - i0 * np.expm1(vd / a) - vd / rsh


def summary(iph, i0, a, rs, rsh):
    v, i, vd, i_all = curve(iph, i0, a, rs, rsh)
    if len(v) == 0:
        return {"voc": 0.0, "isc": 0.0, "vmp": 0.0, "imp": 0.0, "pmax": 0.0}
    p = v * i
    k = int(np.argmax(p))
    # Voc: where the current crosses zero (V = Vd there)
    sign = np.where(i_all < 0)[0]
    if len(sign) and sign[0] > 0:
        j = sign[0]
        voc = vd[j - 1] + (vd[j] - vd[j - 1]) * i_all[j - 1] / (i_all[j - 1] - i_all[j])
    else:
        voc = vd[-1]
    # Isc: the current at V = 0, by interpolation over the kept points and those before
    v_all = vd - i_all * rs
    isc = float(np.interp(0.0, v_all, i_all)) if v_all[0] < 0 else float(i_all[0])
    return {"voc": float(voc), "isc": isc, "vmp": float(v[k]), "imp": float(i[k]), "pmax": float(p[k])}


def params_ref(n, rs, rsh):
    a = n * NS * K * TREF / Q
    e_oc = np.expm1(VOC / a)
    e_sc = np.expm1(ISC * rs / a)
    i0 = (ISC + ISC * rs / rsh - VOC / rsh) / (e_oc - e_sc)
    iph = i0 * e_oc + VOC / rsh
    return iph, i0, a


def fit():
    best = None
    for n in np.arange(1.00, 1.61, 0.02):
        for rs in np.arange(0.0, 0.801, 0.01):
            for rsh in (50, 80, 120, 200, 400, 1000, 5000):
                iph, i0, a = params_ref(n, rs, rsh)
                if not (i0 > 0):
                    continue
                s = summary(iph, i0, a, rs, rsh)
                err = ((s["vmp"] - VMP) / VMP) ** 2 + ((s["imp"] - IMP) / IMP) ** 2
                if best is None or err < best[0]:
                    best = (err, float(n), float(rs), float(rsh), s)
    return best


def at(n, rs, rsh, g, tcell_c, cells=NS, extra_rs=0.0):
    """Model at irradiance g (W/m2) and cell temperature; cells < 36 for a lost string."""
    iph_ref, i0_ref, _ = params_ref(n, rs, rsh)
    t = tcell_c + 273.15
    frac = cells / NS
    a = n * cells * K * t / Q
    iph = iph_ref * (g / 1000.0) * (1.0 + ALPHA_ISC * (t - TREF))
    i0 = i0_ref * (t / TREF) ** 3 * np.exp((EG * Q / (n * K)) * (1.0 / TREF - 1.0 / t))
    return summary(iph, i0, a, rs * frac + extra_rs, rsh * frac)


if __name__ == "__main__":
    err, n, rs, rsh, s = fit()
    print("fit: n=%.2f Rs=%.3f ohm Rsh=%g ohm -> Vmp %.2f Imp %.2f P %.1f (err %.2e)" % (n, rs, rsh, s["vmp"], s["imp"], s["pmax"], err))
    ref = at(n, rs, rsh, 1000, 25)
    print("at STC: Voc %.2f Isc %.2f Vmp %.2f Imp %.2f Pmax %.1f" % (ref["voc"], ref["isc"], ref["vmp"], ref["imp"], ref["pmax"]))
    d = at(n, rs, rsh, 1000, 35)
    print("Voc tempco %.4f V/C, Vmp tempco %.4f V/C, P tempco %.3f %%/C" % (
        (d["voc"] - ref["voc"]) / 10, (d["vmp"] - ref["vmp"]) / 10, 100 * (d["pmax"] - ref["pmax"]) / 10 / ref["pmax"]))
    print()
    print("Healthy panel: Voc / Vmp / Pmax by sun and cell temperature")
    print("%8s %6s | %6s %6s %6s %6s" % ("W/m2", "cell C", "Voc", "Vmp", "Imp", "Pmax"))
    for g in (1000, 800, 500, 200, 100, 50, 20, 5):
        for tc in (-10, 10, 25, 45, 65):
            r = at(n, rs, rsh, g, tc)
            print("%8d %6d | %6.2f %6.2f %6.2f %6.1f" % (g, tc, r["voc"], r["vmp"], r["imp"], r["pmax"]))
    print()
    print("Half the cells (one string lost or a bypass diode shorted): Voc / Vmp")
    for g in (1000, 200, 50):
        for tc in (-20, -10, 10, 25, 45, 65):
            r = at(n, rs, rsh, g, tc, cells=18)
            print("%8d %6d | %6.2f %6.2f" % (g, tc, r["voc"], r["vmp"]))
    print()
    print("Added series resistance (a corroded joint), full sun, 45 C cell")
    for extra in (0.0, 0.25, 0.5, 1.0, 2.0, 4.0, 10.0, 50.0):
        r = at(n, rs, rsh, 1000, 45, extra_rs=extra)
        print("  +%5.2f ohm | Voc %6.2f Vmp %6.2f Imp %5.2f Pmax %5.1f  Vmp/Voc %.2f" % (
            extra, r["voc"], r["vmp"], r["imp"], r["pmax"], r["vmp"] / r["voc"]))
    print("  ... and at 200 W/m2, 25 C cell")
    for extra in (0.0, 0.5, 1.0, 2.0, 4.0, 10.0, 50.0):
        r = at(n, rs, rsh, 200, 25, extra_rs=extra)
        print("  +%5.2f ohm | Voc %6.2f Vmp %6.2f Imp %5.2f Pmax %5.1f  Vmp/Voc %.2f" % (
            extra, r["voc"], r["vmp"], r["imp"], r["pmax"], r["vmp"] / r["voc"]))
