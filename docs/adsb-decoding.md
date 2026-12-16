# Sharing ADS-B decodes

Recommend integration after review. On the 75 cached N90 traces from #235,
sharing reduced process CPU by 36% and final decoded cache charges by 35%.
Reverse-seek tail latency and cumulative vector capacity increased.

## Scope and invariants

At dispatch the service combines overlapping outstanding intervals for
one aircraft, UTC day and immutable index trace key. The event loop takes
the range snapshot. Workers receive values and publish immutable buffers.
A normal four-minute request keeps one extra minute privately from the same
gzip pass. This adds no requests and leaves exposed lookahead unchanged.
On a miss the service can consolidate overlapping cached ranges up to eight
minutes when reparsing. Gzip still requires inflation on a partial miss.
Late requests outside an in-flight range may need another pass.

Two binary searches select the rows in [begin, end), the last predecessor
and first successor, including duplicate timestamp semantics. Identity
propagation, discontinuities and source checks use the original decoder.
Each constant-size view pins its buffer. Cache lookup checks the bounded set
of owners for that key. Creating a view takes O(log n) for n rows.
Overlapping panes share rows within an owner. Pinned old or partially
overlapping owners can coexist under the byte and entry limits. Capacity is
charged once per owner, with weak view reuse. If a wider buffer cannot fit,
the service tries a compact copy of the requested interval.
Only the requested interval may trigger LRU eviction. The service checks
that enough unpinned space can be reclaimed before deleting anything.

The offline `cachePressure` regression budgets one shared owner and two
compact windows. It checks that a blocked seek preserves a reusable window,
then recovers on the normal retry after the oldest pin drops. Four subsequent
seeks require no additional decodes. The fixture checks observation equality
and samples reconstructed positions against direct decoding every 500 ms.

## Offline replay

Release build on macOS arm64, two workers, cold decoded cache, warm local
compressed files, no network. Both arms use the same test binary, in-process
disk lock and view API. The control disables coalescing and extra retention.
The first pane requests 75 aircraft at 20:09 UTC on 2026-12-13. A second
requests the first 50 one minute later. Both move together through the
offsets below, releasing displayed views between steps. Results are medians
of three runs per arm. CPU excludes setup and equivalence testing. Decode
time sums worker elapsed times and can include concurrent work.

| Five steps, 625 windows | Control | Shared |
|---|---:|---:|
| Inflate and parse, ms | 3,260 | 2,131 |
| Process CPU, ms | 3,808 | 2,429 |
| Trace decodes / repeats after first per aircraft | 350 / 275 | 225 / 150 |
| Mean request-to-ready, ms | 133.7 | 79.9 |
| Final cache charge, bytes | 951,954 | 620,086 |
| End / peak process RSS, MiB | 40.89 / 40.89 | 39.72 / 39.72 |
| Final live heap, bytes | 1,561,296 | 1,192,640 |
| Live allocator blocks | 5,143 | 3,861 |
| Sum of built observation vector capacities, bytes | 795,928 | 895,944 |

Larger individual buffers raised cumulative capacity 12.6%. Live blocks
measure outstanding allocations. Neither figure counts all malloc calls.
RSS includes the test process and the small difference may be noisy.

| Offset, minutes | Control mean / P95 / P99 ms | Shared mean / P95 / P99 ms |
|---|---:|---:|
| 0 cold | 325.31 / 584 / 609 | 175.23 / 340 / 363 |
| +1 | 115.58 / 337 / 366 | 0.16 / 1 / 1 |
| +2 | 114.02 / 338 / 361 | 110.38 / 328 / 358 |
| −1 reverse seek | 116.26 / 337 / 361 | 115.64 / 365 / 392 |
| 0 revisit | 0.34 / 1 / 1 | 0.15 / 1 / 1 |

Latency runs from batch submission to observed readiness with 1 ms polling.
Both arms needed 75 fresh decodes on reverse seek. The synthetic two-pane
UTC midnight check observed two trace reads in each arm, one per day.
The shared run also checks pointer sharing within each day.

All 625 windows matched standalone decodes field for field. Trace positions
at least 10 or 30 seconds apart supplied test anchors. All 33,916 decisions
matched, including smoothing choice and exact coordinates every 500 ms on
24,894 accepted paths. This tests equivalence under identical availability.
It does not estimate TAIS accuracy or online latency.

## Reproduce

Use the existing #235 cache (first 75 sorted gzip filenames). The replay
skips when the directory variable is unset. Run comparison separately from
timings.

```sh
cmake --build build --target stars_adsb_tests -j3
bin=build/net/stars_adsb_tests
export STARS_LOAD_TRACES=/tmp/play/N9013/traces
STARS_COMPARE_ROWS=1 "$bin" decodeReplay
for run in 1 2 3; do
  STARS_SINGLE_DECODE=1 "$bin" decodeReplay
  "$bin" decodeReplay
done
STARS_SINGLE_DECODE=1 "$bin" dateSlicesAndOffline
"$bin" dateSlicesAndOffline compactFallback cachePressure
```
