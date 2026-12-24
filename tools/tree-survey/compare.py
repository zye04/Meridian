# /// script
# dependencies = ["numpy", "scipy"]
# ///
"""Is the forest that grew like the real one? compare.py CAUSES SURVEY.trees SPECIES=KIND... --grown GROWN.trees... --squares 0 1

GROWN: from `meridian-cook --trees PLACE ASSETS GROWN`. Prints the marks of docs/designs/forest-rule.md for each of the survey's
squares that is named, and says which are not met. Several forests of one rule (other layer numbers) tell the rule from its
luck: numbers are the middle one of theirs. A square that a rule was not taught on is looked at once, at the end.
"""
import argparse
import numpy as np
from teach import Square, bands, closeness, read_causes, read_survey

FACTOR = {"number": 1.25, "by height": (1.4, 1.9), "middle": 1.35, "tallest": 1.15, "patches": 1.34}


def neighbours(t):
    from scipy.spatial import cKDTree
    p, e = np.c_[t["x"], t["z"]], (0.5, 1.5, 2.5, 3.5, 5, 7, 10)
    n = np.diff(cKDTree(p).count_neighbors(cKDTree(p), e)) / max(len(p), 1)
    return n / (np.pi * np.diff(np.square(e))) * 1e4


def off(a, b):
    return float(np.exp(abs(np.log(max(a, 1e-6) / max(b, 1e-6)))))


if __name__ == "__main__":
    a = argparse.ArgumentParser()
    a.add_argument("causes"), a.add_argument("--grown", nargs="+", required=True), a.add_argument("survey"), a.add_argument("species", nargs="+"), a.add_argument("--squares", type=int, nargs="+", required=True)
    a = a.parse_args()
    spacing, causes = read_causes(a.causes)
    forests = [read_survey(f) for f in a.grown]
    box, names, real = read_survey(a.survey)
    pairs = [s.split("=") for s in a.species]  # the first two are held to the marks of spruce and of aspen
    missed = 0

    def mark(name, value, most):
        global missed
        missed += value > most
        return f"{name} {value:.2f} (at most {most}){'' if value <= most else '  <-- NOT MET'}"

    for q in a.squares:
        R = Square(box[q], causes, spacing, real, [names.index(k) for _, k in pairs])
        A = [Square(box[q], causes, spacing, t, [ids.index(s) for s, _ in pairs]) for _, ids, t in forests]
        middle = lambda f: np.median([f(O) for O in A], 0)
        print(f"\nsquare {q} ({box[q][0]:.0f}, {box[q][1]:.0f}), {len(A)} forests")

        def table(S, k):
            h, over, t = S.at("height", S.trees[k]), S.c["height"], S.trees[k]
            rows = []
            for low in range(-825, 300, 75):
                ha = ((over >= low) & (over < low + 75)).sum() * spacing**2 / 1e4
                u = t["h"][(h >= low) & (h < low + 75)] / 100
                rows.append([len(u) / ha if ha > 4 else np.nan] + [np.percentile(u, p) if len(u) > 25 else np.nan for p in (50, 95)])
            return np.array(rows)

        for k, (name, _) in enumerate(pairs):
            tr, to = table(R, k), np.array([table(O, k) for O in A])
            numbers = middle(lambda O: len(O.trees[k]))
            print(f" {name}: {len(R.trees[k])} real, {numbers:.0f} ours over 3 m ({', '.join(str(len(O.trees[k])) for O in A)}); crowns cover {R.cover[..., k].mean():.3f}, {middle(lambda O: O.cover[..., k].mean()):.3f}")
            with np.errstate(all="ignore"):
                import warnings
                warnings.simplefilter("ignore")
                mid = np.nanmedian(to, 0)
                some = np.fmax(tr[:, 0], mid[:, 0]) >= 20
                for low, r, o in zip(range(-825, 300, 75), tr, mid):
                    if max(r[0], o[0]) >= 20:
                        print("   %5d m: %4.0f %4.0f a hectare   middle %4.1f %4.1f m   tallest twentieth %4.1f %4.1f m" % (low, r[0], o[0], r[1], o[1], r[2], o[2]))
                typical = lambda c: float(np.median([np.nanmedian(np.exp(np.abs(np.log(np.maximum(o[some, c], 1e-3) / np.maximum(tr[some, c], 1e-3))))) for o in to]))
            br, bo = bands(R.cover[..., k]), middle(lambda O: bands(O.cover[..., k]))
            print("  ", mark("number", off(len(R.trees[k]), numbers), FACTOR["number"]))
            print("  ", mark("by height, typical", typical(0), FACTOR["by height"][min(k, 1)]))
            print("  ", mark("middle height", typical(1), FACTOR["middle"]), "|", mark("tallest", typical(2), FACTOR["tallest"]))
            print("  ", mark("patches, the worst size", max(off(x, y) for x, y in zip(br, bo)), FACTOR["patches"]), br.round(3), bo.round(3))
            for label, f in (("under 7 m", lambda t: t[t["h"] < 700]), ("over 12 m", lambda t: t[t["h"] > 1200])):
                print(f"   {label}: others a hectare at 1 2 3 4 6 8.5 m", neighbours(f(R.trees[k])).round(0), middle(lambda O: neighbours(f(O.trees[k]))).round(0))
        cr, co = closeness(R.cover.sum(-1)), middle(lambda O: closeness(O.cover.sum(-1)))
        print(" both:", mark("treeless, points", 100 * abs(cr[0] - co[0]), 5), "|", mark("closed", off(cr[3], co[3]), 1.34), cr.round(2), co.round(2))
    print(f"\n{missed} marks not met")
