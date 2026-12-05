"""Offline HiGHS support functions for the FAA recommendation polytope."""

import argparse
import csv
import json
import re
from pathlib import Path
import numpy as np
from scipy.optimize import linprog, minimize
import matplotlib

matplotlib.use("Agg")
import matplotlib.pyplot as plt
from fit import HERE, rgb, low, high, mid, ratios, white, original, matrix

K = 1 / 550
E = np.kron(np.eye(3), np.ones(3))
UNIT = np.ones(9)
BASE = matrix(original)
# XYZ vectors at the three BT.2020 chromaticities (each sums to one).
WIDE = np.array([[0.708, 0.170, 0.131], [0.292, 0.797, 0.046], [0, 0.033, 0.823]])
XYZ_SRGB = np.array(
    [
        [0.4124564, 0.3575761, 0.1804375],
        [0.2126729, 0.7151522, 0.072175],
        [0.0193339, 0.119192, 0.9503041],
    ]
)
DISPLAY = np.linalg.inv(XYZ_SRGB) / np.linalg.solve(XYZ_SRGB, white).max()


def encode(v):
    v = np.clip(v, 0, 1)
    return np.where(v <= 0.0031308, 12.92 * v, 1.055 * v ** (1 / 2.4) - 0.055)


def axes(drive):
    return np.kron(np.eye(3), drive)


class Region:
    def __init__(self, gamma):
        self.gamma = gamma
        self.drive = K + (1 - K) * rgb**gamma
        self.y = np.array([axes(d)[1] for d in self.drive])
        a = []
        for d, lo, hi in zip(self.drive, low, high):
            xyz = axes(d)
            total = xyz.sum(axis=0)
            for i in range(2):
                a.extend([lo[i] * total - xyz[i], xyz[i] - hi[i] * total])
        self.a = np.array(a)

    def solve(self, c, den=None, extra=()):
        # Charnes-Cooper: u=M*t, denominator.u=1, E.u=W*t.
        eq = np.vstack((E, np.asarray(extra).reshape(-1, 9)))
        rhs = np.r_[white, np.zeros(len(extra))]
        if den is None:
            res = linprog(
                c,
                A_ub=self.a,
                b_ub=np.zeros(len(self.a)),
                A_eq=eq,
                b_eq=rhs,
                method="highs",
            )
        else:
            res = linprog(
                np.r_[c, 0],
                A_ub=np.column_stack((self.a, np.zeros(len(self.a)))),
                b_ub=np.zeros(len(self.a)),
                A_eq=np.vstack((np.column_stack((eq, -rhs)), np.r_[den, 0])),
                b_eq=np.r_[np.zeros(len(rhs)), 1],
                method="highs",
            )
        if res.status == 2:
            return None
        if not res.success:
            raise RuntimeError(res.message)
        return res

    def bounds(self, c, den=None):
        return [self.solve(c, den).fun, -self.solve(-c, den).fun]

    def attainable(self, all_ratios=False):
        eq = self.y[3:] - ratios[1:, None] * self.y[2]
        return self.solve(UNIT, extra=eq if all_ratios else eq[-1:]) is not None

    def summary(self):
        if self.solve(UNIT) is None:
            return {}
        out = {}
        for name, d in zip("RGB", np.eye(3)):
            xyz = axes(d)
            for i, k in enumerate("xy"):
                out[name + k] = self.bounds(xyz[i], xyz.sum(axis=0))
            out[name + "Y"] = self.bounds(xyz[1])
        for i, k in enumerate(["H2", "H3", "H4", "H5", "TPA"], 3):
            out[k] = self.bounds(self.y[i], self.y[2])
        out["joint"] = self.attainable(True)
        return out


def write_csv(path, rows):
    with path.open("w") as f:
        writer = csv.DictWriter(f, fieldnames=rows[0], lineterminator="\n")
        writer.writeheader()
        writer.writerows(rows)


def main(out):
    out.mkdir(parents=True, exist_ok=True)
    gammas = np.unique(np.r_[np.round(np.arange(1.4, 3.001, 0.01), 3), 1.862])
    scan = [Region(g).summary() for g in gammas]
    keys = next(row for row in scan if row).keys() - {"joint"}
    write_csv(
        out / "gamma.csv",
        [
            dict(
                gamma=g,
                feasible=bool(s),
                joint=s.get("joint", ""),
                **{
                    k + "_" + side: (s[k][i] if s else "")
                    for k in sorted(keys)
                    for i, side in enumerate(("min", "max"))
                },
            )
            for g, s in zip(gammas, scan)
        ],
    )
    viable = [
        g for g, s in zip(gammas, scan) if s and s["TPA"][0] <= 0.88 <= s["TPA"][1]
    ]

    def refine(a, b, inside):
        for _ in range(25):
            m = (a + b) / 2
            if Region(m).attainable() == inside:
                a = m
            else:
                b = m
        return (a + b) / 2

    limits = [
        refine(min(viable) - 0.01, min(viable), False),
        refine(max(viable), max(viable) + 0.01, True),
    ]
    region = Region(2.2)
    palette = sorted(
        set(
            tuple(map(int, m))
            for m in re.findall(
                r"rgb8\((\d+),\s*(\d+),\s*(\d+)\)",
                (HERE.parents[1] / "stars/colors.h").read_text(),
            )
        )
    )
    operational = []
    levels = [0.2, 0.3, 0.4, 0.5, 0.6, 0.8, 1.0]
    for color in palette:
        for level in levels:
            xyz = axes(K + (1 - K) * (np.array(color) * level / 255) ** 2.2)
            bounds = (
                [region.bounds(c) for c in xyz]
                + [region.bounds(c, xyz.sum(axis=0)) for c in xyz[:2]]
                + [encode(region.bounds(c)) for c in DISPLAY @ xyz]
            )
            operational.append(
                dict(
                    rgb="/".join(map(str, color)),
                    brightness=level,
                    **{
                        k + "_" + side: pair[i]
                        for k, pair in zip(
                            ["X", "Y", "Z", "x", "y", "sR", "sG", "sB"], bounds
                        )
                        for i, side in enumerate(["min", "max"])
                    },
                )
            )
    write_csv(out / "palette.csv", operational)
    candidates = {}
    old = json.loads((HERE.parents[1] / "docs/barco/fit.json").read_text())
    candidates["Original"] = (2.2, BASE)
    candidates["Current"] = (2.2, np.array(old["fixed"]["matrix"]))
    samples = np.vstack([np.asarray(palette) * l / 255 for l in levels])
    samples = np.array(
        [s for s in samples if not np.any(np.all(np.isclose(s, rgb), axis=1))]
    )

    def choose(g, kind, w=1):
        r = Region(g)
        if kind == "inner gamut":
            # Nonnegative barycentric coordinates in a conservative physical triangle.
            r.a = np.vstack(
                [r.a, *[-np.linalg.solve(WIDE, axes(d)) for d in np.eye(3)]]
            )
        seed = r.solve(UNIT)
        if seed is None:
            return

        def loss(v):
            m = v.reshape(3, 3)
            diff = m - BASE
            if kind == "matrix":
                return np.sum(diff**2)
            if kind == "red":
                return np.sum((m[:2, 0] / m[:, 0].sum() - original[:2]) ** 2)
            if kind == "palette":
                return np.mean(((K + (1 - K) * samples**g) @ diff.T) ** 2)
            ratio_res = (r.y[3:] - ratios[1:, None] * r.y[2]) @ v
            return (
                np.sum(diff**2) * 0.1
                + w * np.sum((ratio_res / 0.175) ** 2)
                + (g - 2.2) ** 2 * 0.1
            )

        opt = minimize(
            loss,
            seed.x,
            method="SLSQP",
            bounds=[(0, None)] * 9,
            constraints=[
                dict(type="eq", fun=lambda v: E @ v - white, jac=lambda v: E),
                dict(type="ineq", fun=lambda v: -r.a @ v, jac=lambda v: -r.a),
            ],
            options={"ftol": 1e-12, "maxiter": 300},
        )
        if not opt.success:
            raise RuntimeError(opt.message)
        assert np.max(r.a @ opt.x) < 1e-8 and np.max(abs(E @ opt.x - white)) < 1e-8
        return opt.fun, opt.x.reshape(3, 3)

    for name in ["matrix", "red", "palette"]:
        candidates[name] = (2.2, choose(2.2, name)[1])
    for kind, w in [("soft", 0.1), ("soft", 1), ("soft", 10), ("inner gamut", 1)]:
        trials = [
            (val[0], g, val[1])
            for g, s in zip(gammas, scan)
            if s and (val := choose(g, kind, w))
        ]
        _, g, m = min(trials, key=lambda t: t[0])
        candidates[kind + " " + str(w)] = (g, m)
    stats = {}
    for name, (g, m) in candidates.items():
        floor = 0 if name == "Original" else K
        xyz = (floor + (1 - floor) * rgb**g) @ m.T
        xy = xyz[:, :2] / xyz.sum(axis=1)[:, None]
        prim = (m[:2] / m.sum(axis=0)).T
        stats[name] = dict(
            gamma=g,
            matrix=m.tolist(),
            primaries=prim.tolist(),
            condition=np.linalg.cond(m),
            determinant=np.linalg.det(m),
            inside_bt2020=bool(np.min(np.linalg.solve(WIDE, m)) >= -1e-8),
            test_red_xy=(lambda v: (v[:2] / v.sum()).tolist())(
                m @ (floor + (1 - floor) * (np.array([255, 60, 60]) / 255) ** g)
            ),
            interval_max=float(np.max(abs(xy - np.clip(xy, low, high)))),
            midpoint_rms=np.sqrt(np.mean((xy - mid) ** 2)),
            ratio_rms=np.sqrt(np.mean((xyz[3:, 1] / xyz[2, 1] - ratios[1:]) ** 2)),
            matrix_distance=np.linalg.norm(m - BASE),
            gamma_distance=abs(g - 2.2),
            primary_order=bool(
                np.argmax(prim[:, 0]) == 0
                and np.argmax(prim[:, 1]) == 1
                and np.argmin(prim[:, 1]) == 2
            ),
        )
    objective_names = [
        "interval_max",
        "midpoint_rms",
        "ratio_rms",
        "matrix_distance",
        "gamma_distance",
    ]
    for entry in stats.values():
        a = np.array([entry[k] for k in objective_names])
        entry["dominated_by"] = []
        for label, other in stats.items():
            b = np.array([other[k] for k in objective_names])
            if np.all(b <= a + 1e-7) and np.any(b < a - 1e-7):
                entry["dominated_by"].append(label)
    names = list(stats)
    fig, ax = plt.subplots(2, 2, figsize=(11, 8))

    def band(a, k, label):
        z = np.array([s.get(k, [np.nan, np.nan]) for s in scan])
        a.fill_between(gammas, *z.T, alpha=0.32, label=label)

    for k in ["RY", "GY", "BY"]:
        band(ax[0, 0], k, k)
    for k, q in zip(["H2", "H3", "H4", "H5", "TPA"], ratios[1:]):
        band(ax[0, 1], k, k)
        ax[0, 1].axhline(q, lw=0.5, c="gray", ls=":")
    for a, title in zip(
        ax[0], ["Feasible primary luminance", "Feasible ratios to History 1"]
    ):
        a.set(title=title, xlabel="Shared gamma")
        a.legend(fontsize=8)
    for name in names:
        z = np.array(stats[name]["primaries"])
        ax[1, 0].plot(*z[[0, 1, 2, 0]].T, label=name, lw=1)
        v = stats[name]
        ax[1, 1].scatter(v["matrix_distance"], v["ratio_rms"])
        ax[1, 1].annotate(name, (v["matrix_distance"], v["ratio_rms"]), fontsize=8)
    ax[1, 0].set(xlabel="CIE x", ylabel="CIE y")
    ax[1, 0].legend(fontsize=7)
    ax[1, 1].set(
        xlabel="Distance to original matrix", ylabel="Luminance ratio RMS error"
    )
    fig.tight_layout()
    fig.savefig(out / "region.png", dpi=150)
    plt.close(fig)
    colors = (
        np.array(
            [
                [255, 0, 0],
                [0, 255, 0],
                [255, 255, 255],
                [30, 120, 255],
                [30, 80, 200],
                [30, 20, 255],
                [255, 55, 0],
                [38, 77, 77],
                [0, 44, 0],
                [0, 0, 0],
            ]
        )
        / 255
    )
    fig, ax = plt.subplots(figsize=(9, 5))
    previews = []
    for name, (g, m) in candidates.items():
        k = 0 if name == "Original" else K
        previews.append(encode(((k + (1 - k) * colors**g) @ m.T) @ DISPLAY.T))
    ax.imshow(previews, aspect="auto")
    ax.set_yticks(range(len(names)), names)
    ax.set_xticks(
        range(len(colors)),
        [
            "Red",
            "Green",
            "White",
            "Track",
            "H1",
            "FAA TPA",
            "Orange",
            "WX",
            "DCB",
            "Black",
        ],
    )
    fig.tight_layout()
    fig.savefig(out / "candidates.png", dpi=140)
    plt.close(fig)
    (out / "candidates.json").write_text(
        json.dumps(dict(tpa_gamma=limits, candidates=stats), indent=2) + "\n"
    )


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("out", type=Path)
    main(parser.parse_args().out)
