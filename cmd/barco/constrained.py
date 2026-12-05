"""Validate the reopened closest-matrix ICC and compare default TCW colors."""

import argparse
import io
import subprocess
from pathlib import Path

import matplotlib.pyplot as plt
import numpy as np
from skimage.color import deltaE_ciede2000, rgb2lab

from fit import HERE, high, low, rgb, rows, white
from icc import parse_icc
from region import K, choose


def main(probe, out):
    profiles = HERE.parents[1] / "resources/profiles"
    selected = profiles / "barco471constrained.icc"
    reopened = parse_icc(selected)
    native = np.array(reopened["native_matrix"])
    optimum = choose(2.2, "matrix", margin=0.00005)[1]
    np.testing.assert_allclose(native, optimum, atol=0.00005, rtol=0)
    np.testing.assert_allclose(native.sum(axis=1), white, atol=0.00005, rtol=0)
    np.testing.assert_allclose(reopened["gamma"], 2.2, atol=0.00001, rtol=0)
    xyz = (K + (1 - K) * rgb ** reopened["gamma"]) @ native.T
    xy = xyz[:, :2] / xyz.sum(axis=1)[:, None]
    assert np.all((low <= xy) & (xy <= high))
    names = [
        "Alert datablock",
        "ATPA alert datablock",
        "Unowned datablock",
        "Primary target",
        *[f"History {i}" for i in range(1, 6)],
    ]
    colors = np.array(
        [
            [255, 0, 0],
            [255, 55, 0],
            [0, 255, 0],
            [30, 120, 255],
            [30, 80, 200],
            [70, 70, 170],
            [50, 50, 130],
            [40, 40, 110],
            [30, 30, 90],
        ]
    )
    brightness = np.array([80] * 4 + [60] * 5)
    # Match the raw scope's RGBA8 intermediate before display conversion.
    signal = np.floor(colors * brightness[:, None] / 100 + 0.5) / 255
    stream = io.StringIO()
    np.savetxt(stream, signal)
    results = []
    distances = []
    for suffix in ["", "fitted", "constrained"]:
        output = subprocess.run(
            [probe, profiles / f"barco471{suffix}.icc", str(K if suffix else 0)],
            input=stream.getvalue(),
            capture_output=True,
            check=True,
            text=True,
        )
        direct = np.loadtxt(io.StringIO(output.stdout), max_rows=len(colors))
        lab = rgb2lab(direct, illuminant="D65", observer="2")
        distances.append(float(deltaE_ciede2000(lab[0], lab[1])))
        results.append(direct)
    out.mkdir(parents=True, exist_ok=True)
    lines = [
        "Closest-matrix comparison at default TCW DCB brightness",
        "",
        "The constrained fit minimizes squared Frobenius distance to the original",
        "Rec.709-primary matrix over all nonnegative native matrices satisfying D75",
        "and the eight FAA boxes, each inset by 0.00005 in x and y. This objective",
        "expresses a regularization preference. It supplies no additional measurement.",
        "",
        "Chromaticity after reading ICC D50 colorants and inverting its CHAD:",
        "Stimulus             x           y       nearest published edge",
    ]
    for row, point, slack in zip(rows, xy, np.minimum(xy - low, high - xy).min(axis=1)):
        lines.append(f"{row['name']:18s} {point[0]:.7f}   {point[1]:.7f}   {slack:.7f}")
    lines += [
        "",
        "Native RGB to XYZ (unit white Y):",
        np.array2string(native, precision=8),
        "",
        "Encoded sRGB8 with preserved white, nominal contrast and zero ambient veil.",
        "Original uses ideal black. The two FAA variants use 550:1. Percentages",
        "are encoded brightness scales before the raw RGBA8 intermediate.",
        "Field                   DCB      Original        FAA Fitted      FAA Constrained",
    ]
    rounded = np.rint(np.array(results) * 255).astype(int)
    for i, name in enumerate(names):
        lines.append(
            f"{name:23s} {brightness[i]}%      "
            + "       ".join(",".join(map(str, v[i])) for v in rounded)
        )
    lines += [
        "",
        "Alert red versus ATPA orange, both at 80%, CIEDE2000:",
        "Original %.3f; FAA Fitted %.3f; FAA Constrained %.3f." % tuple(distances),
        "Lab D65/2-degree observer uses unrounded, clipped sRGB presentation RGB",
        "from the CPU LCMS transform. These separations describe the simulated",
        "image, not the physical monitor or the camera response in the photographs.",
        "",
        "Reproduce: build the probe as in ../report.txt, then run from the root:",
        "python3 -B cmd/barco/constrained.py /tmp/barco-probe docs/barco/constrained",
        "The offline comparison additionally uses scikit-image for CIEDE2000.",
    ]
    (out / "report.txt").write_text("\n".join(lines) + "\n")
    fig, ax = plt.subplots(figsize=(7, 5))
    ax.imshow(np.array(results).transpose(1, 0, 2), aspect="auto")
    ax.set_xticks(range(3), ["Original", "FAA Fitted", "FAA Constrained"])
    ax.set_yticks(range(len(names)), [f"{n} ({b}%)" for n, b in zip(names, brightness)])
    fig.tight_layout()
    fig.savefig(out / "palette.png", dpi=140)
    plt.close(fig)


if __name__ == "__main__":
    parser = argparse.ArgumentParser()
    parser.add_argument("probe", type=Path)
    parser.add_argument("out", type=Path)
    args = parser.parse_args()
    main(args.probe.resolve(), args.out)
