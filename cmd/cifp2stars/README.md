# CIFP navigation compiler

Desktop builds use the checked-in `resources/cfp/navigation.zst`. Only data
maintainers and the CIFP workflow need Go, OCaml (4.14+ on a 64-bit host),
Dune (2.9+) and the zstd CLI. The compiler uses the OCaml standard library.

From the repository root run

```sh
go test ./cmd/cifp2stars
dune runtest --root cmd/cifp2stars
# Optional refresh from FAA, or use -in /path/to/cycle.zip
go run ./cmd/cifp2stars
cmd/cifp2stars/generate.sh
```

Skip the Go run step to reproduce the tracked cycle offline. Go selects the
effective FAA cycle, validates the ZIP, date and record structure and preserves
the original FAACIFP18 bytes in `resources/cfp/cifp.zst`. The script streams that
reference into the compiler, compresses the result with a known frame size and
atomically replaces the navigation file on success. Commit both resources
together. The scheduled and manual workflow handles this on the default branch.
PR checks compare the decoded database against the checked-in product and check
byte reproducibility twice with the same zstd version. Different zstd versions
can produce different frames.

## Resolution

The nationwide search index keeps the last fix for a name. Navaids and DME
aliases override fixes. The first localizer wins until superseded by a navaid.
The application trims and uppercases queries and binary searches the sorted
index directly.

Finals use a separate airport-local namespace. Only primary common-route rows
are considered, in file order. Start at the first qualifying FAF, stop at the
runway and reject the entire final for missing local points, missing threshold
elevation, unsupported legs, invalid constraints or inconsistent geometry.
Order by airport, runway and procedure for stable matching ties. The compiler
checks RF radii, sweep, leg lengths and descent. Coordinates with invalid
hemispheres, digits or out-of-range components are skipped. The reference
retains source records outside these two products for future compilers.

## RNAV version 1

All integers are big-endian 32-bit words. Text is fixed-width ASCII padded
with zero bytes. Indices start at zero.

* Header contains `RNAV`, version, name count and final count.
* Sorted name entries contain five bytes of name and a point index.
* Each final contains airport (4), procedure (6), runway (3), vertex count
  and ordered vertices. Each vertex contains a point index, minimum, maximum,
  reference altitude in feet and signed inbound radius in thousandths of a
  nautical mile. Zero bounds mean unrestricted. INT32_MIN denotes a missing
  reference so zero and negative runway elevations remain valid. Positive
  radius means clockwise, negative counterclockwise. Only nonzero radii
  have a following center index. Zero denotes the first vertex or a straight leg.
* Shared points contain signed longitude then latitude in decimal DDDMMSSss
  digits. The final word gives the point count so readers can find the pool
  without traversing routes. Pool order follows first use in sorted output.

C++ decompresses once and materializes finals on demand. It derives native
projection coefficients from resolved vertices once to preserve arithmetic
and avoid serializing platform-specific floating-point results. Projection,
altitude matching and tie-breaking at the aircraft position stay in C++.

## Cycle 2612 validation

On macOS arm64, a temporary Release harness linked the application's Qt
resources and invoked the loaders from `d4435ce` and this version separately.
The original reference was identical for both. The comparison enumerated every
old name in sorted order and queried the new index, then walked each airport's
ordered finals. A byte comparison of the dumps matched all 72,776 waypoints,
8,918 finals, 22,077 vertices and 13,159 legs including 63 RF arcs. Dumps
included IDs, runway, coordinates, cumulative distances, three altitude fields,
leg origins, directions, cosines, lengths, radii, angles, sweeps and turn flags.
Floating-point fields used hexadecimal output. The pool holds 78,679 points.

| Metric | Raw reader | Compiled reader |
|---|---:|---:|
| Embedded zstd bytes | 7,190,904 | 1,094,988 |
| Decoded bytes | 53,253,476 | 1,877,834 |
| Load both navigation products | 222.34 ms | 7.78 ms |
| Peak process RSS | 139.20 MiB | 24.11 MiB |
| Post-load process RSS | 81.56 MiB | 23.83 MiB |
| RSS retained above pre-load baseline | 67.72 MiB | 9.91 MiB |

Medians of 11 fresh processes after one warm-up, loading waypoints then finals
with both results retained. Timings use a steady clock and exclude dump generation
and UI startup. Peak RSS uses wait4, retained RSS uses Mach task info immediately
before and after loading. RSS includes allocator and mapped pages. These are
navigation costs only. With OCaml 5.2.1, Dune 3.17.1 and zstd 1.6.0, five warm
runs gave median 301 ms for the native compiler on uncompressed input and 407 ms
for the whole generation script with Dune already built. The comparison covers
one FAA cycle. Future changes to FAA record conventions may require new rules.
