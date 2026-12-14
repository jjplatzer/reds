"""Compare the two navigation loaders on the exact same historical FAA input."""

import itertools
from pathlib import Path
import shutil
import statistics
import subprocess
import tempfile
import time

HERE = Path(__file__).resolve().parent
ROOT = HERE.parents[2]
BASE = "d4435cedf1c8da4717ec4ecdbc96e6059f72d7df"


def prepare(stage):
    for name in ("aviation/cifp.cpp", "aviation/cifp.h", "aviation/finals.cpp",
                 "aviation/finals.h", "util/resources.h", "resources/cfp/cifp.zst"):
        path = stage / name
        path.parent.mkdir(parents=True, exist_ok=True)
        with path.open("wb") as out:
            subprocess.run(["git", "show", f"{BASE}:{name}"], cwd=ROOT, stdout=out, check=True)

    compiler = stage / "cmd/cifp2stars"
    compiler.mkdir(parents=True)
    for pattern in ("*.ml", "dune", "dune-project", "generate.sh"):
        for path in HERE.parent.glob(pattern):
            shutil.copy(path, compiler)
    generate = compiler / "generate.sh"
    subprocess.run([generate], cwd=stage, check=True)
    product = stage / "resources/cfp/navigation.zst"
    for path in (product.with_name("cifp.zst"), product):
        print(path.name, path.stat().st_size, "bytes")

    readers = []
    for name in ("legacy", "compiled"):
        build = stage / name
        subprocess.run(["cmake", "-S", HERE, "-B", build, "-DCMAKE_BUILD_TYPE=Release",
                        f"-Dstage={stage}", f"-Dlegacy={name == 'legacy'}",
                        "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"], check=True)
        subprocess.run(["cmake", "--build", build, "--parallel", "2"], check=True)
        readers.append(build / "reader")
    return readers


def compare(legacy, compiled):
    for exe in (legacy, compiled):
        with exe.with_suffix(".txt").open("wb") as out:
            subprocess.run([exe, "dump"], stdout=out, check=True)
    counts = dict.fromkeys("PRFL", 0)
    arcs = 0
    with legacy.with_suffix(".txt").open() as old, compiled.with_suffix(".txt").open() as new:
        for i, (a, b) in enumerate(itertools.zip_longest(old, new), 1):
            if a != b:
                raise SystemExit(f"Difference at line {i}\nlegacy   {a!r}\ncompiled {b!r}")
            counts[a[0]] += 1
            if a.startswith("L ") and float.fromhex(a.split()[7]) > 0:
                arcs += 1
    if not all(counts.values()):
        raise SystemExit("Incomplete navigation dump")
    print("Exact match (waypoints, finals, vertices, legs, RF):", *counts.values(), arcs)


def benchmark(exe):
    samples = [list(map(float, subprocess.check_output([exe]).split())) for _ in range(12)]
    print(exe.parent.name, *(f"{statistics.median(c):.2f}" for c in zip(*samples[1:])))


def compilation(stage):
    compiler = stage / "cmd/cifp2stars"
    raw = stage / "raw"
    with raw.open("wb") as out:
        subprocess.run(["zstd", "-dc", stage / "resources/cfp/cifp.zst"], stdout=out, check=True)
    for exe in (compiler / "_build/default/compile.exe", compiler / "generate.sh"):
        times = []
        for _ in range(6):
            with raw.open("rb") as source:
                start = time.perf_counter()
                subprocess.run([exe], cwd=stage, stdin=source, stdout=subprocess.DEVNULL,
                               stderr=subprocess.PIPE, check=True)
                times.append(1000 * (time.perf_counter() - start))
        print(exe.name, f"{statistics.median(times[1:]):.1f} ms")


if __name__ == "__main__":
    with tempfile.TemporaryDirectory(prefix="reds-cifp-") as directory:
        stage = Path(directory).resolve()
        readers = prepare(stage)
        compare(*readers)
        print("Reader, load ms, peak MiB, post-load MiB, retained MiB")
        for reader in readers:
            benchmark(reader)
        compilation(stage)
