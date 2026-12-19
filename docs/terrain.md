# Terrain for track-quality research

REDS can compile selected one-degree tiles from the public USGS 3D Elevation
Program (3DEP) one-arcsecond product. The desktop reader works offline.
The generated files are external research inputs and are excluded from Git
and the application bundle. No track visibility or altitude indication
depends on them.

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

## Format and limitations

Input must be north-up, NAD83, PixelIsArea, tiled Float32 with one sample
per pixel, metre elevations and -999999 NoData. The compiler checks scale
and tie point and crops symmetric overlap (two and six pixels observed).
It rejects incompatible grids, including other horizontal sampling rates.
Only northern hemisphere IDs are supported. Coverage depends on source
availability. No complete nationwide distribution has been built.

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
minimum and maximum. If any input is missing, all three values are -32768.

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
