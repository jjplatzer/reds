"""Generate diagnostics from fit.py JSON, bundled ICCs and the offline LCMS probe."""

import argparse
import io
import re
import struct
import subprocess
from pathlib import Path

import matplotlib

matplotlib.use("Agg")
matplotlib.rcParams["svg.hashsalt"] = "reds-barco-2008"
import matplotlib.pyplot as plt
from matplotlib.patches import Rectangle
from scipy.interpolate import RegularGridInterpolator
import numpy as np
import csv
import json

from fit import HERE, rows, low, high, rgb, white, predict, uv

parser = argparse.ArgumentParser()
parser.add_argument("fit", type=Path)
parser.add_argument("probe", type=Path)
parser.add_argument("out", type=Path)
args = parser.parse_args()
args.out.mkdir(parents=True, exist_ok=True)
data = json.loads(args.fit.read_text())
p = np.array(data["fixed"]["parameters"])
root = HERE.parents[1]


def parse_icc(path):
    raw = path.read_bytes()
    tags = {}
    for i in range(struct.unpack_from(">I", raw, 128)[0]):
        name, offset, size = struct.unpack_from(">4sII", raw, 132 + 12 * i)
        tags[name.decode()] = raw[offset : offset + size]

    def fixed(tag, n):
        return np.array(struct.unpack_from(">" + "i" * n, tags[tag], 8)) / 65536

    adaptation = fixed("chad", 9).reshape(3, 3)
    native = np.linalg.solve(
        adaptation, np.array([fixed(t, 3) for t in ("rXYZ", "gXYZ", "bXYZ")]).T
    )
    return dict(
        native_matrix=native.tolist(),
        xy=(native[:2] / native.sum(axis=0)).T.tolist(),
        pcs_white=fixed("wtpt", 3).tolist(),
        chad=adaptation.tolist(),
        gamma=[
            struct.unpack_from(">i", tags[t], 12)[0] / 65536
            for t in ("rTRC", "gTRC", "bTRC")
        ],
        luminance=fixed("lumi", 3).tolist(),
    )


srgb = np.array(
    [
        [0.4124564, 0.3575761, 0.1804375],
        [0.2126729, 0.7151522, 0.072175],
        [0.0193339, 0.119192, 0.9503041],
    ]
)


def linear(x):
    return np.where(x <= 0.04045, x / 12.92, ((x + 0.055) / 1.055) ** 2.4)


def encoded(x):
    return np.where(
        x <= 0.0031308, 12.92 * x, 1.055 * np.maximum(0, x) ** (1 / 2.4) - 0.055
    )


def model(parameters, signals, k):
    from fit import matrix

    xyz = (1 - k) * (signals**2.2) @ matrix(parameters).T + k * white
    return np.linalg.solve(srgb, xyz.T).T / np.linalg.solve(srgb, white).max()


palette = sorted(
    set(
        tuple(map(int, m))
        for m in re.findall(
            r"rgb8\((\d+),\s*(\d+),\s*(\d+)\)", (root / "stars/colors.h").read_text()
        )
    )
)
context = list(csv.DictReader((HERE / "context.csv").open()))
context_rgb = (
    np.array([[int(row[channel]) for channel in "rgb"] for row in context]) / 255
)
xy, y = predict(p, context_rgb)
context_results = {
    row["name"]: dict(
        xy=z.tolist(), Y=l, interval=[row[k] for k in ("xlo", "xhi", "ylo", "yhi")]
    )
    for row, z, l in zip(context, xy, y)
}
signals = np.unique(
    np.vstack(
        (
            (
                np.array(palette)[:, None, :]
                / 255
                * np.linspace(0, 1, 101)[None, :, None]
            ).reshape(-1, 3),
            rgb,
            np.eye(3),
            np.linspace(0, 1, 1025)[:, None] * np.ones(3),
        )
    ),
    axis=0,
)
measure = {}
for key, file, k in [
    ("original", "barco471.icc", 0),
    ("fixed", "barco471fitted.icc", 1 / 550),
]:
    path = root / "resources/profiles" / file
    stream = io.StringIO()
    np.savetxt(stream, signals)
    probe = subprocess.run(
        [args.probe.resolve(), path, str(k)] + (["--fitted"] if key == "fixed" else []),
        input=stream.getvalue(),
        capture_output=True,
        check=True,
        text=True,
    )
    values = np.loadtxt(io.StringIO(probe.stdout))
    direct = values[: len(signals)]
    side = round((len(values) - len(signals)) ** (1 / 3))
    grid = (
        values[len(signals) :]
        .astype("float16")
        .astype(float)
        .reshape(side, side, side, 3)
    )
    lut = RegularGridInterpolator((np.linspace(0, 1, side),) * 3, grid)(
        signals[:, ::-1]
    )
    lut = np.clip(lut, 0, 1)
    direct_xyz = linear(direct) @ srgb.T
    lut_xyz = linear(lut) @ srgb.T
    significant = direct_xyz[:, 1] > 0.005

    def chrom(x):
        return x[significant, :2] / x[significant].sum(axis=1)[:, None]

    unclipped = model(np.array(data[key]["parameters"]), signals, k)
    delta = abs(linear(lut) - linear(direct))
    icc = parse_icc(path)
    assert np.max(abs(np.array(icc["native_matrix"]) - data[key]["matrix"])) < 0.0001
    assert np.max(abs(np.array(icc["gamma"]) - 2.2)) < 0.00002
    if key == "fixed":
        native = np.array(icc["native_matrix"])
        measured = (1 - k) * (
            rgb ** np.array(icc["gamma"])
        ) @ native.T + k * native.sum(axis=1)
        icc_xy = measured[:, :2] / measured.sum(axis=1)[:, None]
        assert np.all((low <= icc_xy) & (icc_xy <= high))
        assert np.max(abs(native.sum(axis=1) - white)) < 0.0001
    expected = encoded(np.clip(unclipped, 0, 1))
    measure[key] = dict(
        lut_side=side,
        icc=icc,
        samples=len(signals),
        max_encoded_error=float(abs(lut - direct).max()),
        max_linear_error=float(delta.max()),
        mean_linear_error=float(delta.mean()),
        near_black_encoded_error=float(
            abs(lut - direct)[signals.max(axis=1) <= 0.05].max()
        ),
        max_xy_error=float(
            np.linalg.norm(chrom(lut_xyz) - chrom(direct_xyz), axis=1).max()
        ),
        preclip_min=float(unclipped.min()),
        preclip_max=float(unclipped.max()),
        clipped_samples=int(
            ((unclipped < -1e-5) | (unclipped > 1.00001)).any(axis=1).sum()
        ),
        max_model_lcms_error=float(abs(expected - direct).max()),
        white=direct[-1].tolist(),
    )
    assert measure[key]["max_model_lcms_error"] < 0.002
    assert measure[key]["max_encoded_error"] < 1 / 255
    worst = np.unravel_index(abs(lut - direct).argmax(), direct.shape)
    measure[key]["worst_input"] = signals[worst[0]].tolist()
    measure[key]["p99_encoded_error"] = float(np.percentile(abs(lut - direct), 99))
fig, ax = plt.subplots(figsize=(7, 6))
for key, color in [("original", "#555555"), ("green", "#218644"), ("fixed", "#365eac")]:
    pts = np.array(data[key]["parameters"])[:6].reshape(3, 2)
    ax.plot(*np.vstack([pts, pts[0]]).T, color=color, label=key)
    ax.scatter(*np.array(data[key]["xy"]).T, color=color, s=15)
for a, b in zip(low, high):
    ax.add_patch(Rectangle(a, *(b - a), fill=False, edgecolor="#a25c00"))
ax.scatter(0.29902, 0.31485, marker="*", c="black", label="D75")
ax.set(xlabel="CIE 1931 x", ylabel="CIE 1931 y", aspect="equal")
ax.legend()
fig.tight_layout()
fig.savefig(args.out / "chromaticity.svg", metadata={"Date": None})
plt.close(fig)
names = [
    "White",
    "Green",
    "Alert red",
    "Track geometry",
    "History 1",
    "History 5",
    "ATPA orange",
    "TPA",
    "WX teal",
    "DCB button",
    "Black",
]
samples = (
    np.array(
        [
            [255] * 3,
            [0, 255, 0],
            [255, 0, 0],
            [30, 120, 255],
            [30, 80, 200],
            [30, 30, 90],
            [255, 55, 0],
            [90, 180, 255],
            [38, 77, 77],
            [0, 44, 0],
            [0] * 3,
        ]
    )
    / 255
)
fig, ax = plt.subplots(figsize=(8, 5))
preview = []
for level in [0.3, 0.6, 1]:
    for key, k in [("original", 0), ("fixed", 1 / 550)]:
        preview.append(
            encoded(
                np.clip(
                    model(np.array(data[key]["parameters"]), samples * level, k), 0, 1
                )
            )
        )
ax.imshow(np.array(preview).transpose(1, 0, 2), aspect="auto")
ax.set_yticks(range(len(names)), names)
ax.set_xticks(
    range(6), ["Old 30%", "Fit 30%", "Old 60%", "Fit 60%", "Old 100%", "Fit 100%"]
)
fig.tight_layout()
fig.savefig(args.out / "palette.svg", metadata={"Date": None})
plt.close(fig)
(args.out / "validation.json").write_text(
    json.dumps(dict(validation=measure, context=context_results), indent=2) + "\n"
)

# Matplotlib emits trailing spaces inside multiline SVG path attributes.
for name in ("chromaticity.svg", "palette.svg"):
    path = args.out / name
    path.write_text(
        "\n".join(line.rstrip() for line in path.read_text().splitlines()) + "\n"
    )
