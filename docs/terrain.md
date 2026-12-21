# Terrain for STARS playback and track-quality research

REDS downloads elevation data from the [terrain-v1 release](https://github.com/jjplatzer/reds/releases/tag/terrain-v1).
Opening a scope requests its center square. The terrain readout and
[primary-only indication](track-quality.md#primary-only-indication) request
additional squares when needed. Panes share a single background download
queue. GitHub receives the square name. No aircraft identifiers are sent.

The 264 packages cover the contiguous US and DC. Alaska, Hawaii and US
territories are outside this release. A regular 2° grid lets facilities
share coverage without duplicating data along ARTCC boundaries. Names give
the southwest corner in signed degrees. For example, `38_-78.rdem` covers
38° ≤ latitude < 40° and −78° ≤ longitude < −76°.

On macOS, downloads persist in
`~/Library/Application Support/STARS/terrain/terrain-v1/`. The app checks
SHA-256 against its bundled manifest before atomically installing each file.
Cached squares work offline. To reclaim space or replace a damaged package,
quit REDS and remove that file. While a download is pending or unavailable,
the terrain check stays inactive and the readout returns `ILL RANGE`.
Retry the command after download. Failed requests can retry on demand
after a minute.

## Manual installation

For offline use, copy selected release assets into the directory above
and check them against `resources/geo/terrain-v1.sha256`. Existing loose
tiles take precedence. Setting `STARS_RESOURCES` disables downloads and
selects the `terrain` directory under that root. The following instructions
are for local builds from the USGS 3D Elevation Program (3DEP).

Install the directory containing `v1` as `terrain` in the STARS local
application data directory. On macOS, with a compiled dataset in this
checkout, link it once and restart REDS after installing or replacing tiles.

```sh
mkdir -p "$HOME/Library/Application Support/STARS"
ln -s "$PWD/resources/terrain" "$HOME/Library/Application Support/STARS/terrain"
```

The reader caches both successful and missing tiles.

## Terrain readout

Press **MULTI FUNC** (F7), **Z**, **T**, then left-click the desired
scope location. Prefix the sequence with **M** for repeated clicks and
press **CLEAR** (Escape) to finish. The Preview area follows TI 6191.409
§6.23, Figure 6-30. It samples the cursor position even over a target.
Missing or invalid coverage returns `ILL RANGE`.

At 42.83764° N, 73.54339° W the local dataset gives

```text
TERRAIN TILE INFORMATION:
ROW 75 COL 68 INDEX 0008947
ALTITUDE 388
```

REDS has no adapted FAA MSAW mosaic. Here ALTITUDE is the USGS cell
mean in feet used by the RDR check. Row and column start at one at the
northwest corner of each 0.1° RDEM file. INDEX is the zero-based record
number in that file, padded to seven digits. These identifiers repeat
across files. This command does not change alerting or preferences.

## Build and query

Install Go as specified in go.mod, a C compiler, pkg-config and libtiff
4.5 or later for this converter only. On macOS use
`brew install pkg-config libtiff`. On Ubuntu 24.04 install
`build-essential pkg-config libtiff-dev`. With cgo enabled, run from the
repository root.

```sh
mkdir -p build
go test -race -tags libtiff ./cmd/dem2stars
go build -tags libtiff -o build/dem2stars ./cmd/dem2stars
build/dem2stars n39w078 n34w085
```

The ID denotes the northwest corner. For example, n39w078 covers
[38,39) degrees north and [-78,-77) degrees east. The compiler fetches
only requested files from the [USGS National Map](https://prd-tnm.s3.amazonaws.com/index.html?prefix=StagedProducts/Elevation/1/TIFF/current/).
Provide more IDs to expand coverage. For a regional list with one ID per
line use `xargs -P 2 -n 1 build/dem2stars < tiles.txt` with distinct IDs.
Each worker processes one source at a time with a 100 MiB download cap.
A missing source, malformed raster or checksum mismatch fails that invocation.

The default cache is build/dem. USGS current files can change. On first
use the converter validates the grid and records the local SHA-256 digest.
This detects later changes but does not authenticate the first download.
Preserve the TIFFs and adjacent .sha256 files to reproduce an exact run.
Use a fresh `-cache` and `-out` for updates. Individual files are replaced
atomically. Publish a directory only after all desired builds succeed.

The **Terrain tiles** workflow runs offline tests on relevant changes.
A manual main-branch run accepts up to 12 space-separated IDs. Download
the terrain-v1 artifact within seven days, extract it to resources/terrain
and run `shasum -a 256 -c SHA256SUMS` there. SOURCES.sha256 records the
original inputs. No application build downloads elevation data.

With the normal REDS CMake test build configured, query the C++ reader
using one longitude and latitude pair per line.

```sh
cmake --build build --target stars_quality stars_terrain_tests
ctest --test-dir build -R stars_terrain --output-on-failure
printf '%s\n' '-77.4565 38.9531' '-84.4277 33.6407' |
  build/stars/stars_quality --terrain resources/terrain
```

Output is mean, minimum and maximum in feet, or `unknown`. Use a separate
`aviation::Terrain` instance per worker. The default 8 MiB LRU budget covers
decoded payloads with a 1 KiB charge per cached miss. Qt container overhead
is additional. Cold lookups perform disk I/O. Recreate the instance when
replacing the tileset.

## Contiguous US build

Run locally on macOS or Linux using the binary above. Plan for about 50 GB
of downloads on a first run and several GB of compressed output. Use a
dedicated output directory if the default filesystem is short on space.

```sh
build/dem2stars -conus
build/dem2stars -verify
```

The embedded [CONUS inventory](../cmd/dem2stars/conus.txt) covers the 48
contiguous states and DC, excluding Alaska, Hawaii and territories.
The 949 IDs are the one-degree cells intersecting the
[2024 Census state polygons at 1:500,000](https://www2.census.gov/geo/tiger/GENZ2024/shp/cb_2024_us_state_500k.zip)
within that footprint. The boundary archive SHA-256 was
`3e81cbb6cf5f60d9b01ef3e730afa14d61ce5f784252a0b33a696135e71447bc`.
The selection includes cells crossed by polygon edges and cells with
centers inside polygons, using even-odd ring parity. All were listed in
the USGS current inventory. Whole cells are retained at borders. Ocean and
unavailable samples can still be unknown.

The build uses four workers at the default 3 arcseconds. Each worker
checks existing local sources first. Newly downloaded TIFFs are temporary
and their SHA-256 pins remain in the cache. Existing cached TIFFs stay in
place. The dispatcher stops scheduling work below 3 GiB of available
space on either filesystem. Already dispatched work can still finish.

Rerun the same command after interruption. A region counts as complete
only after all 100 compressed files and a completion record have been
written. Resumption checks the files against that record and skips verified
regions. A failed region leaves the command with a nonzero exit status.
The offline `-verify` command checks all 94,900 files without contacting
USGS. Both commands honor `-out`. For a new source revision use a fresh
cache and output directory to avoid mixing revisions.

Each `v1/3/sources/ID.sha256` records the SHA-256 of the concatenated
lowercase hex file digests (northwest to southeast in row order, no
separators), the source SHA-256 and the original TIFF name. This protects
against accidental corruption. It does not authenticate the dataset or
guarantee uniform source dates. The manual Actions artifact remains
limited to regional batches to avoid multi-GB CI artifacts.

## Building release packages

After `build/dem2stars -verify` succeeds, generate the packages and
manifest from the same verified directory. Keep the published version
immutable. Use a new version and matching application manifest for updates.

```sh
mkdir -p build/terrain-v1
build/dem2stars -pack build/terrain-v1 > build/terrain-v1/SHA256SUMS
awk '{print $2"  "$3}' resources/terrain/v1/3/sources/*.sha256 > build/terrain-v1/SOURCES.sha256
(cd build/terrain-v1 && shasum -a 256 -c SHA256SUMS)
```

Use `-pack -` to print only the checksums, or append individual package
names to build a batch. Each file begins with 401 little-endian uint32
absolute offsets. The 400 cells run west to east, then south to north.
Consecutive offsets delimit each original compressed RDEM frame. Equal
offsets mark missing coverage. Only the requested frame is read and decoded.

## Format and limitations

Input must be north-up, NAD83, PixelIsArea, tiled Float32 with one sample
per pixel, metre elevations and -999999 NoData. The compiler checks scale
and tie point and crops symmetric overlap (two and six pixels observed).
It rejects incompatible grids, including other horizontal sampling rates.
Only northern hemisphere IDs are supported. Coverage depends on source
availability. The CONUS build intentionally excludes other regions.

The [USGS datum guide](https://www.usgs.gov/faqs/what-projection-horizontal-datum-vertical-datum-and-resolution-a-usgs-digital-elevation-model)
describes the vertical datum, typically NAVD88 in the contiguous US.
There is no datum conversion. A TAIS barometric altitude minus terrain
is only an approximate height above ground when the reported altitude is
valid. Missing terrain, unknown Mode C and reported zero are separate cases.
This is bare-earth information. FAA obstacle clearance, adapted MSAW tile
values and tile indices cannot be recovered from it.

Each v1/{arcseconds}/{south}/{west}.zst is an independent checksummed
Zstandard frame for 0.1° by 0.1°. Coordinates in the path are signed tenths
of a degree. South and west edges are inclusive. The little-endian header
contains RDEM, uint16 version 1, uint16 arc seconds, int32 south and int32
west. The grid has 360 / arcseconds cells per side, north to south and west
to east. Each record contains three signed int16 values in feet. Convert
each source sample to the nearest foot before computing rounded mean,
minimum and maximum. If any input is missing (including NaN values observed
in n42w079), all three values are -32768.

## Resolution comparison

```sh
build/dem2stars -out build/compare -compare n39w078 n34w085 n40w106 n26w081
```

Across 51,840,000 source samples in four areas including mountains and
coastal flats, the following errors compare cell means with the original
rounded source pixels. They measure aggregation loss only. Physical cell
width varies with latitude.

| Arc seconds | Approx. north–south spacing | Compressed bytes | MAE (ft) | P95 absolute (ft) |
|---:|---:|---:|---:|---:|
| 1 | 31 m | 51,128,238 | 0 | 0 |
| 3 | 93 m | 17,420,442 | 6.10 | 28 |
| 6 | 185 m | 4,946,808 | 11.59 | 53 |

Use 3 arcseconds for the first study. It reduced storage by 66% while
roughly halving the P95 error compared with 6 arcseconds. A cached macOS
arm64 run took 4.99 s wall time and 4.40 s CPU, peaking at 140.4 MiB RSS
for all three resolutions together. A rebuild matched all 1,200 files
byte for byte. Source digests for this comparison follow.

```text
0c9a741365e1588c0e1535f298330399d861f15ba70483a2ddd65acc8bb5c0f4  USGS_1_n39w078.tif
7e2532f205092799802899c8d46cfe0f715da350569d00e536f7dc134e03b05f  USGS_1_n34w085.tif
cdc09ccee50f0f4f2c7d69e044f4dc91c667d6563a53bb39462cc3c276e2755f  USGS_1_n40w106.tif
49d213fa75291d84ee4e294bfe071bb1ba877df66e4261ad6543d9c92874425e  USGS_1_n26w081.tif
```

For the 54-case blind review, 32 of 33 requested source tiles were
available. The C++ reader returned elevations for 394 of 397 active
observations. The three unknown observations shared the offshore n38w075
tile (HTTP 404). Terrain was kept separate from reviewer decisions.
