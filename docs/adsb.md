# Historical ADS-B retrieval

The desktop network library consumes the daily v1 indexes published by
`cmd/adsb`. The `adsbcheck` executable exercises the same retrieval path a
playback client can use. Default radar playback creates no ADS-B subscriptions. The optional historical
enhancement in reconstructed modes is described in [Fusion](fusion.md).
Historical Original, 1 Hz and 2 Hz display, track acquisition, controller data
and alerts continue to use TAIS.

## Build and inspect

From the repository root, using the existing Qt/SDL build configuration:

```sh
cmake -S . -B build
cmake --build build --parallel 4
cmake --build build --target adsbcheck taischeck
ctest --test-dir build --output-on-failure
```

These commands reproduce the N90 experiment using a separate temporary cache.
The address was present in the November 23 index and had observations in the
selected interval. Use a completed UTC day within cache retention for later
disk-hit comparisons.

```sh
cache=$(mktemp -d)
check=build/net/adsbcheck
day=2026-11-23
begin=2026-11-23T16:00:00Z
end=2026-11-23T16:10:00Z
"$check" index "$day" --cache "$cache"
"$check" trace "$day" a1f418 "$begin" "$end" --cache "$cache"
"$check" trace "$day" a1f418 "$begin" "$end" --cache "$cache"
"$check" trace "$day" a1f418 "$begin" "$end" --cache "$cache" --offline
"$check" trace "$day" 06a2c7,0c43b0,06a2c7 "$begin" "$end" --cache "$cache"
"$check" index "$(date -u +%F)" --cache "$cache"
```

An unpublished day's lookup exits with status 1. In a running service it enters
a 15-minute cooldown. The diagnostic prints aggregate counts and timing, and
exits on the first terminal status for each requested subscription. A repeated
address exercises request sharing. HTTP counts refer to logical index/span
transfers, including failed attempts. Download time sums concurrent operations.
The daily index byte count is the original Zstandard size. Decode time includes
worker-side cache access. Use `/usr/bin/time -l` on macOS for process peak RSS.

For a larger opt-in comparison, the following obtains the ICAOs from the **names**
of the earlier Python cache files. It does not import their contents. The second
command can make hundreds of public byte-range requests on a cold cache.

```sh
aircraft=$(find "$HOME/Downloads/adsb-n90-test/cache/adsb/$day" -name '*.json.gz' \
  -exec basename {} .json.gz \; | sort -u | paste -sd, -)
/usr/bin/time -l "$check" trace "$day" "$aircraft" "$begin" "$end" --cache "$cache"
```

## Consumer API

Use `stars::net::adsb::Service::shared()` on the application's event-loop thread.
Keep one subscription handle per aircraft of interest. Supply the owning pane to
`subscribe(pane)` for fair scheduling across panes and automatic release on
destruction. Release individual handles
when the pane closes. Use the original TAIS aircraft address as the lookup
input. The service trims and normalizes six ASCII hexadecimal digits, preserving
leading zeros. Unidentified aircraft continue through TAIS-only reconstruction.

```cpp
auto& service = stars::net::adsb::Service::shared();
const auto handle = service.subscribe(pane);
if (handle && service.request(handle, address, playbackMs - 60000,
                              playbackMs + 180000)) {
  // Continue playback immediately. Poll again when service.revision() changes.
  auto slice = service.available(handle, utcDate);
  if (slice) {
    // Immutable observations and their source archive identity are available.
  }
}
service.release(handle);
```

`request` replaces a handle's previous interval. It accepts a half-open
observation-time interval up to 24 hours and returns false for invalid input or
exceeded admission limits. An interval crossing midnight makes two independent
date requests. Query `status(handle, day)` and `available(handle, day)` for each.
Readiness depends on the **current** interest, identity and temporal coverage.
A late completion can only satisfy a replacement interest if it covers that
interest under the same archive identity. Identical submissions are coalesced.
`requestIndex` provides index-only access. `refreshIndex` requests controlled
online revalidation for a subscribed day.

For Patch 3, ask for current targets first, then history, extensions and
speculative prefetch. Inspect `hasPosition`, `breakBefore`, `flags` and
`source` before considering an observation pair. Distinct dates and indexes
have distinct identities. Association, spatial validation and trajectory
blending belong to that consumer.

## Index, ranges and trace validation

The expected v1 JSON schema and global TAR offsets are defined by the Go
publisher. The reader verifies the UTC date, upstream repository and tag,
release ID, exact stable asset names and URLs, distinct positive part IDs,
contiguous offsets, lengths, and optional upload state and SHA-256 metadata.
Attribution and license text remain in the immutable index. Sorted numeric
24-bit ICAOs support binary search. Sentinel entries in a real index still
undergo structural validation. Lookup rejects both `000000` and `ffffff`.

Payload interval `[o,o+n)` intersects each part `[s,s+p)` at `[lo,hi)`.
The client requests inclusive part-relative bytes `lo-s` through `hi-s-1`
and concatenates spans in archive order. It verifies status 206, the exact
Content-Range including total part size, identity encoding, length, and final
network success. Invalid headers abort before body reads. Each reply uses a
64 KiB read buffer. Up to four explicit HTTPS redirects preserve range and
encoding headers on the approved GitHub release hosts. Cookies and reused HTTP
authentication are disabled. Inactivity and total transfer limits are 20 and
60 seconds. A split member shares one deadline across its spans.

The gzip decoder requires one complete CRC-checked member with no trailing
bytes. A valid payload must contain the requested aircraft identity. Timestamps
are rounded to the nearest millisecond after adding the fractional readsb offset
to its base timestamp. Output uses double-precision longitude/latitude and
retains the original flag bits. Source classes include ADS-B ICAO, ADS-R ICAO,
TIS-B ICAO, MLAT, unknown and other. Unsupported source strings are grouped as
other. Missing/invalid coordinates remain explicit boundary observations;
stale, new-leg and coincident observations mark breaks. A backwards timestamp
rejects the trace. Slices include a preceding and following observation when
available. Daily payloads never create tracks.

| Resource | Default bound |
|---|---|
| Compressed daily index or aircraft member | 16 MiB each |
| Expanded index JSON / aircraft JSON | 128 MiB / 64 MiB |
| Index entries / parts / total archive | 1,000,000 / 676 / 32 GiB |
| Simultaneous trace jobs / index jobs / decode workers | 4 / 1 / 2 |
| Subscription handles / active dates | 512 / 8 |
| Retained decoded slices | 64 MiB and 1,024 entries |
| Persistent cache | 512 MiB, playback retention from config.yaml |

Oversized members are individually unsupported. Parse-time Qt JSON documents,
Zstandard windows, bounded transfer buffers, allocator overhead and parsed
indexes are additional to the decoded-slice budget. At most two workers parse
at once; long-lived arrays contain only requested minute-aligned blocks and
boundary context. There is no single process-wide 64 MiB memory guarantee.

## Cache and request lifecycle

The default root is Qt's application CacheLocation under `adsb/v1`:

```text
indexes/YYYY-MM-DD/index.json.zst
traces/YYYY-MM-DD/SOURCE_SHA256/ICAO-OFFSET-SIZE.json.gz
```

The fingerprint hashes a fixed-order serialization of date, repository, tag,
release ID and ordered asset IDs, names, starts, sizes and available digests.
Entry offset and size distinguish changed members. Whole-asset digests identify
the source. Gzip validation checks the individual downloaded payload.

Workers revalidate disk hits, discard corrupt contents and atomically write
validated payloads with QSaveFile. A short cross-process lock covers copying
compressed inputs and cache maintenance/commits. Network transfers and JSON
decoding occur outside the lock. Readers pin data in a bounded compressed
copy for the duration of decode. Expired dates and abandoned cache temporaries
are reclaimed during writes. Modification time records access for oldest-first
disk eviction. A write failure permits a validated in-memory result and is
reported in the statistics. Offline misses issue zero HTTP requests.

A single application-thread Qt network manager handles replies. The scheduler
coalesces index work by date and member work by source/entry identity. Requested
aircraft take precedence over prefetch, with aging and least-recently-served
ordering within and between panes. The final subscriber leaving cancels a live transfer; bounded worker
jobs own their inputs and may finish. A consumer holding an immutable slice
pins its allocation. When demand exceeds the memory budget, other admissions
back off until an eligible slice can be evicted. Closing the service aborts
its replies and drains its private worker pool.

An absent aircraft needs no HTTP calls beyond the validated index. Index or
member 404 responses enter a 15-minute process-local negative cache. Transient
errors retry after 5, 15, 60, then 300 seconds with per-key jitter. A bounded
Retry-After is honored. Invalid payloads enter a cooldown. An archive asset
returning HTTP 200 for a range is suppressed for five minutes.

## Attribution and privacy

Historical aircraft traces are provided by ADSB.lol contributors under the
[Open Database License 1.0](https://opendatacommons.org/licenses/odbl/1-0/).
The disk cache contains the original compressed historical trace payloads.
Format references are the [ADSB.lol archive documentation](https://www.adsb.lol/docs/open-data/historical/)
and the [readsb trace specification](https://github.com/wiedehopf/readsb/blob/dev/README-json.md#trace-jsons).

Public requests disclose the release URL and selected byte ranges. An upstream
provider can infer aircraft interests from those ranges. TAIS messages, controller
positions, ownership, credentials and flight plans stay outside the request.
Redistribution of a future enriched database needs a separate review of both
the applicable data licenses and FAA access conditions.

## Validation measurements

The November 23, 2026 release contained 60,547 entries in a 716,041-byte
index for 3,568,197,120 archive bytes. A cold lookup of `a1f418` downloaded
the index and a single 45,084-byte range. The gzip bytes matched the previous
local experiment by SHA-256. The ten-minute slice contained 130 observations,
127 classified as ADS-B ICAO and three as TIS-B ICAO. A new offline process
returned the same slice with two validated disk hits and zero HTTP operations.

With that index and aircraft cached, requesting four subscriptions for three
distinct aircraft downloaded two ranges totaling 151,699 bytes. The diagnostic
finished in 1.17 seconds with 57.4 MiB peak RSS on the development Mac. This
was a small mixed-cache run. The larger 297-aircraft workload can be reproduced
separately using the opt-in command above.
