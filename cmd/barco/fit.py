"""Reproduce the DOT/FAA/TC-08/15 Table 3 constrained primary fit offline."""

import csv
import json
from pathlib import Path

import numpy as np
from scipy.optimize import least_squares, minimize

HERE = Path(__file__).resolve().parent
rows = list(csv.DictReader((HERE / "stimuli.csv").open()))


def columns(*keys):
    return np.array([[float(row[k]) for k in keys] for row in rows])


rgb = columns("r", "g", "b") / 255
low, high = columns("xlo", "ylo"), columns("xhi", "yhi")
mid = (low + high) / 2
ratios = np.array([float(row["history_ratio"]) for row in rows[2:]])
white = np.array([0.29902, 0.31485, 1 - 0.29902 - 0.31485]) / 0.31485
original = np.array([0.64, 0.33, 0.30, 0.60, 0.15, 0.06])
initial = np.array([0.64, 0.33, 0.32, 0.55, 0.15, 0.06])
indices = np.arange(len(rgb))


def matrix(p):
    xy = p[:6].reshape(3, 2)
    vectors = np.column_stack((xy, 1 - xy.sum(axis=1))).T / xy[:, 1]
    return vectors * np.linalg.solve(vectors, white)


def predict(p, stimuli=rgb, black=1 / 550):
    xyz = (1 - black) * (stimuli ** (p[6:] if len(p) > 6 else 2.2)) @ matrix(
        p
    ).T + black * white
    return xyz[:, :2] / xyz.sum(axis=1)[:, None], xyz[:, 1]


def uv(xy):
    x, y = xy.T
    return np.column_stack((4 * x, 9 * y)) / (-2 * x + 12 * y + 3)[:, None]


def fit(n=0, subset=indices, ratio_weight=0, target=mid, seed=0, midpoint_only=False):
    prior = np.r_[initial, np.full(n, 2.2)]
    lower = np.r_[[0.50, 0.24, 0.20, 0.44, 0.07, 0.025], np.full(n, 1.4)]
    upper = np.r_[[0.72, 0.42, 0.40, 0.73, 0.23, 0.21], np.full(n, 3.0)]
    start = (
        prior
        if seed == 0
        else np.clip(
            prior + np.random.default_rng(seed).normal(0, 0.015, len(prior)),
            lower,
            upper,
        )
    )

    def residual(p):
        xy, y = predict(p)
        violation = xy - np.clip(xy, low, high)
        return np.r_[
            (0 if midpoint_only else 1) * violation[subset].ravel() / 0.01,
            0.35 * (xy - target)[subset].ravel() / 0.01,
            0.1 * (p - prior) / np.r_[np.full(6, 0.05), np.full(n, 0.4)],
            ratio_weight * np.log(y[2:] / y[2] / ratios),
            1000 * np.maximum(p[:6].reshape(3, 2).sum(axis=1) - 0.999, 0),
        ]

    result = least_squares(
        residual, start, bounds=(lower, upper), ftol=1e-12, xtol=1e-12, gtol=1e-12
    )
    p = result.x
    assert result.success and np.all(matrix(p)[1] > 0) and np.min(matrix(p)) >= 0
    return p


def feasible_fixed():
    # Keep the regularized solution, moving the least distance necessary to
    # satisfy the published boxes. Allow for 16.16 ICC tag quantization.
    start = fit()

    def margins(p):
        xy, _ = predict(p)
        return np.r_[(xy - low).ravel(), (high - xy).ravel()] - 0.00005

    result = minimize(
        lambda p: np.sum(((p - start) / 0.05) ** 2),
        start,
        constraints=[dict(type="ineq", fun=margins)],
        method="SLSQP",
        options=dict(ftol=1e-13, maxiter=300),
    )
    assert result.success and margins(result.x).min() > -1e-10
    assert np.min(matrix(result.x)) > 0 and np.linalg.cond(matrix(result.x)) < 15
    return result.x


def metrics(p, black=1 / 550):
    xy, y = predict(p, black=black)
    v = np.linalg.norm(xy - np.clip(xy, low, high), axis=1)
    err = np.linalg.norm(xy - mid, axis=1)
    # Fit the TRACON recommendation midpoints with their own luminance scale.
    scales = np.array(
        [[float(row["tracon_lo"]), float(row["tracon_hi"])] for row in rows[:3]]
    )
    brightness_scale = np.linalg.lstsq(y[:3, None], scales.mean(axis=1), rcond=None)[0][
        0
    ]
    return dict(
        tracon_scale=brightness_scale,
        tracon_predictions=(brightness_scale * y[:3]).tolist(),
        parameters=p.tolist(),
        matrix=matrix(p).tolist(),
        matrix_condition=np.linalg.cond(matrix(p)),
        xy=xy.tolist(),
        Y=y.tolist(),
        interval_distance=v.tolist(),
        inside=int(sum(v == 0)),
        xy_error=[err.mean(), err.max()],
        interval_error=[v.mean(), v.max()],
        uv_errors=np.linalg.norm(uv(xy) - uv(mid), axis=1).tolist(),
        ratio_errors=(y[2:] / y[2] - ratios).tolist(),
    )


if __name__ == "__main__":
    models = dict(
        original=original,
        green=initial,
        fixed=feasible_fixed(),
        shared=fit(1),
        channels=fit(3),
    )
    out = {
        name: metrics(p, 0 if name in ("original", "green") else 1 / 550)
        for name, p in models.items()
    }
    for name, p in list(models.items())[2:]:
        # Data-only Jacobian excludes the regularizer and the box penalty.
        columns_j = [
            ((predict(p + e)[0] - predict(p - e)[0]) / 0.000002).ravel()
            for e in np.eye(len(p)) * 0.000001
        ]
        j = np.column_stack(columns_j)
        sv = np.linalg.svd(j, compute_uv=False)
        out[name].update(
            singular_values=sv.tolist(),
            rank=int(np.linalg.matrix_rank(j)),
            condition=sv[0] / sv[-1],
            multistart_max_delta=max(
                float(np.max(abs(fit(len(p) - 6, seed=i) - fit(len(p) - 6))))
                for i in range(1, 5)
            ),
        )
    diagnostics = {}
    for n in (0, 1):
        solutions = {
            rows[i]["name"]: fit(n, subset=np.delete(indices, i)).tolist()
            for i in indices
        }
        solutions["held_out_interval_distance"] = {
            row["name"]: metrics(np.array(solutions[row["name"]]))["interval_distance"][
                i
            ]
            for i, row in enumerate(rows)
        }
        solutions["omit history group"] = fit(n, subset=[0, 1, 7]).tolist()
        solutions["ratio weights"] = {
            str(w): fit(n, ratio_weight=w).tolist() for w in (0.1, 1, 5)
        }
        solutions["midpoint only"] = fit(n, midpoint_only=True).tolist()
        solutions["vary interval targets"] = [
            fit(n, target=np.random.default_rng(i).uniform(low, high)).tolist()
            for i in range(12)
        ]
        diagnostics[str(n)] = solutions
    out["fixed_before_feasibility"] = metrics(fit())
    out["sensitivity"] = diagnostics
    print(json.dumps(out, indent=2, allow_nan=False))
