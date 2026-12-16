# ADS-B scheduling

## Frozen evaluation protocol

Use the #233 windows for development. Replicate on A90 Dec 14 at 21:10 UTC
and CVG Dec 15 at 16:10 UTC, 2026, subject to paired data. Do not inspect
D01, S46 or SDF. Compare 256 in track order with 384 alone, overlap alone
and a 256-slot cache-aware challenger with ten seconds of lead and overlap.
Freeze the policies before scoring replication. Keep the #232 acceptance
criteria including independent movement evidence and P99 GUI overhead.
A reduction in the unrequested population mechanically changes eligibility
for the #233 motion witness. Require common support for promotion.

## What is actually limited

Fusion reconciles on traffic, dirty state, service revision, retry, history
or minute changes. Only unique normalized addresses with a position that
are neither pseudo, coast nor frozen can enter the 256 per-pane set. Each
subscription takes one of 512 shared service slots even with identical
interests. The service coalesces jobs by trace key and shares immutable
slices. Other panes and metadata consumers can exhaust slots. Pane turns
apply to jobs after admission. The existing pump orders consumers by
priority aged every five wall seconds, pane turn, last service and ID.
It starts at most four aircraft and one index job, with two decode workers,
at most eight active days and bounded retries. Raising slots adds no workers.

Use the [previous screen and protocol](playback-continuity.md) on the three
December 13 development windows. Include hidden candidates for scheduling.
Central 240 s per window, 500 ms ticks, three worker passes, simulated time.
Rehydrate the compressed disk cache before every run. Empty decoded cache.
An index synthesized from the acquired population cannot establish public
absence for peripheral addresses. Transfers during offline replay are zero.
The experiment includes observer overhead on both sides. Asynchronous
completion means repeated runs can have different membership and readiness.

| Site | Peak eligible | Unusable address | Over 256 | Over 128 |
|---|---:|---:|---:|---:|
| N90 |306|3312|310|1924|
| C90 |183|7531|0|2270|
| MIA |162|1608|0|317|

Counts after peak are half-second **held** observations. The first two
reason columns give 12,761 at 256, of which only 2.43% were capacity losses.
The speed/altitude screen excludes lifecycle barriers. No residual duplicate
or rejected subscription on this screen. Missing or invalid addresses cannot
be repaired by scheduling. Fewer witnessed holds with higher limits are
expected even if the display does not improve. The independent cross-check
requires two *unrequested* epochs. It found 554/86/0 seconds at 128/256/384
and has no matched evidence for the 384 claim.

## Capacity

Order unchanged. Raise global test slots only for 1024. The 384 arm covers
the full eligible population. The other larger arms are useful noise controls.
CPU is mean process ms per simulated second across the full five minutes,
RSS the largest whole-process peak in MiB. MB is decimal compressed input to
successful trace decodes including repeated reads. Evictions are service
slice entries. Readiness counts usable current brackets in the tick
immediately preceding or at a known interruption start with receipt within
60 s. These 157 opportunities are before full reconstruction validation.

| Slots | Display s | Hold s | Ready | Resumes | Median/P95/P99 jump m | CPU | RSS | MB | Evictions |
|---|---:|---:|---:|---:|---|---:|---:|---:|---:|
|128|154204.5|13531|44|387|719/2580/4082|33.4|250|99|0|
|256|154299.5|13264|57|399|731/2481/3448|41.2|255|138|129|
|384|154295.5|13157.5|64|414|725/2510/3448|43.8|253|155|278|
|512|154292.5|13193.5|62|415|731/2396/3237|44.9|253|160|301|
|1024|154277.5|13241.5|59|402|725/2396/3281|44.1|253|152|243|

The 384 paired hold fraction reduction was 0.072 percentage points
[−0.049, 0.179] across 1,090 shared aircraft-day clusters (1,000 paired
bootstrap resamples). The 128 estimate was −0.174 [−0.335, −0.036].
Terminal states and association ground truth are unavailable. A drop in
displayed seconds cannot automatically count as recovery.

## Policy and bounds

The test harness alone installs a scheduler. The preceding matched TAIS
run supplies the next internal interruption, even before its last anchor.
Restrict urgency to a known receipt inside verified coverage, before expiry
of the 60 s gate and without an intervening barrier. A hint changes admission
and request rank only. Both original and corrected chains must still pass.
No extra daily requests for diagnostic data or change to lifecycle, history,
CA parameters, lookahead or sampling. A first observation has no prior hint.

Score in millisecond units. Use 20,000 plus remaining bridge time discounted
by one plus the number of five-second lead intervals, otherwise the next
TAIS spacing capped at 15,000. Cache mode values a reusable bracket at 1.25
times the same benefit as a crude lower-cost approximation. Add 5,000 for
the first five seconds of residence, then 1,000, or waiting time capped at
90,000 outside the set. Urgent work requests Current, other ranked work
History. Lead changes when work is prioritized within existing subscriptions.
The exploratory stable arm protects the first 15 s of residency. Aging
mitigates starvation without a worst-case deadline under sustained overload.

One hash entry per eligible address and contiguous bids. Expected linear
partition by score and address with nth_element. No per-frame sort. Reuse
the existing reconciliation triggers, indices and validated cursors. The
existing QMap lookups still cost logarithmic time and the service sorts
its bounded job order. A reverse or >5 s jump resets age. A changed
generation or number discards hints. No pointer into a replaced run survives.

## Scheduling versus reuse

Development controls at 256. Pending seconds below count stationary ticks
while a replacement or initial request was outstanding. CPU and memory
use the same units as above. Changes count allocations and deselections
while eligible, excluding departures from eligibility.

| Arm | Hold s | Pending s | Ready /157 | Resumes | Jump median/P95/P99 m | Changes | CPU | RSS | MB |
|---|---:|---:|---:|---:|---|---:|---:|---:|---:|
|Order|13264|4911.5|57|399|731/2481/3448|1312|41.2|255|138|
|Gap|11576.5|1989.5|65|482|716/2307/3448|17480|45.5|255|154|
|Cache|11570|2145.5|58|484|719/2368/3730|17302|47.9|254|160|
|Cache + 10 s|11863|2422|114|474|724/2361/3448|16978|47.0|253|148|
|Overlap alone|11722|1782.5|109|429|695/2307/3237|1223|42.6|256|153|
|Joint, 10 s + overlap|11210.5|952.5|134|434|680/2157/2631|17568|45.7|253|163|

Completed hold median/P95/P99 seconds went from 4.5/17/28 to 5/11.5/21.5
with overlap and 5/11/12.5 jointly. Displayed seconds rose from 154299.5
to 154778.5 and 155055.5. Paired percentage point reductions were
1.025 [0.805,1.255] and 1.368 [1.105,1.631]. Witness time was 86 s on
both order and overlap. Joint's 44 s is selection dependent. At N90 alone
joint had 595 capacity-denied hold ticks versus 310 for order. Some gains
in these accelerated runs can result from extra scheduler work giving
asynchronous workers more wall time. Do not equate fewer pending ticks
with faster service. Three worker passes do not represent a fixed link rate.

N90 alone had 30 onset opportunities. Cache lead 0/5/10/20/30/60 s
gave 14/25/24/26/26/25 ready and 2675.5/2676/2684/2676.5/2680.5/2681
potential hold seconds. No convincing benefit to longer leads. These
are availability measurements. Actual bridge validation still needs
the full source chain and the exact endpoints.

## Independent replication

Three adjacent parts per site, central five-minute addressed population.
A90 returned 68 of 68 indexed addresses and CVG 20 of 25 (five absent
from the index). No failed range transfers. Peak eligible counts 58/21.
A90 held 446 s at both capacities, 419.5 with overlap and 420 jointly.
CVG held 313 s in every arm. Total screened display 17270 s in every arm.

| Arm | Hold s | Resumes | Median/P95/P99 jump m | CPU | RSS | MB |
|---|---:|---:|---|---:|---:|---:|
|256|759|52|549/1455/4044|4.60|94|9.47|
|384|759|52|549/1455/4044|4.84|95|10.19|
|Overlap|732.5|52|549/1455/2793|5.58|97|12.52|
|Joint|733|53|558/1736/2967|4.54|94|9.24|

Only one onset opportunity, unavailable throughout. No witnessed motion
in any arm. Across 113 shared aircraft-day clusters overlap yielded
0.137 [0.000,0.413] percentage points, joint 0.132 [0.000,0.409].
The joint P95 regression and extra resume argue against promotion. These
windows cannot validate high-load performance. Intervals condition on
the selected dates and do not estimate across-date generalization.

## Cache and service

The disk budget is 512 MiB by default. Disk reads take a cross-process
lock with a 2 s timeout. Writes enumerate and sort files before atomic
commit. The decoded cache already charges vector capacity, key and object
cost plus an allowance against 64 MiB with a second 1024-entry limit.
Subscribers and retained immutable references protect entries. Multiple
minute revisions can fill the count limit well before the byte budget.
N90's 256 run had 1154 disk hits including the index, 129 evictions and
4,523,982 retained slice bytes at exit. One minute shift replaces the
entire four-minute request. A pending replacement can invalidate segment
descriptors even when the previous slice still covers the current epoch.
Overlap uses the previous immutable object only while pending, with
identical indexed key and UTC day, enough history and a full 60 s forward
interval. It preserves descriptors until slice identity actually changes.
The service only cancels network work after the final interested subscriber
leaves. The two workers can finish stale work without binding it to a new
identity. Retry delays start at 5 s and cap at 300 s plus jitter.

For the repeated N90 control, 69.8 MB of trace input took 8.20 aggregate
worker seconds in inflate, JSON and slice construction, out of 9.95 worker
seconds including disk and index. No separate parser versus zlib split.
The cohort contained 633 daily traces, so 1168 successful disk trace reads
imply at least 535 repeats. A whole-aircraft gzip member has no byte-range
index for individual minutes. Forward propagation of identity, discontinuities
and the two boundary neighbors require care even with a decoded predecessor.

### Two panes

First 75 sorted N90 compressed members, 50 subscriptions per pane with
25 shared. Actual service with a local mock range endpoint. Simulate 60 ms
plus 500 kB/s per aircraft request and a single initial 503. Poll at 5 ms
resolution. Warm restarts the service with disk intact. Cold ran 77 requests
(index, 75 traces and one retry), 5,282,608 payload bytes. Warm made zero
requests with 76 disk hits. Both retained 211,236 charged bytes. Four trace
jobs, two workers at most. A separate exploratory process mutex before the
unchanged file lock tests contention between sibling workers.

| Condition | Mean/P95/P99 request to ready ms | Aggregate worker ms |
|---|---|---:|
|Cold|2171/4257/5799|1909|
|Cold with mutex|2117/4129/5784|1358|
|Warm|220/382/401|741|
|Warm with mutex|200/373/393|715|

An earlier concurrent stress run saw three warm requests. This did not
repeat under serial measurement. Lock contention remains a hypothesis.
These are mocked transport costs, not authenticated production measurements.
The offline replay's pending-to-available transition proxy is in simulation
time, subject to censoring and dropped subscriptions. Its mean/P95/P99
was 40.7/85/117 s in order and 19.0/61.5/95 s with overlap. It cannot
estimate physical network latency.

### N90 follow-up

Count only screened samples inside an accepted bridge between its MRTs.
The repeat control recovered 156.5 aircraft-seconds. Stable joint recovered
386 with 8432 changes versus 16954 for joint. It still changed allocation
far more than the control's 574. Mutex alone recovered 164 and mutex plus
overlap 330.5. Their potential holds were respectively 3034.5, 2661.5,
2992 and 2747.5 s. Mutex alone worsened P99 jump from 2524 to 4734 m.
Do not promote this arm.

### Assisted pane

N90, 600 ticks at 2 Hz through pane update, history, alerts and drawing.
Frame timings include initialization, which raises means above some P95s.
Memory is whole process, decimal MB including allocator overhead. These
single runs end at draw-command generation without GPU presentation.

| Arm | Mean/P95/P99 ms | Process CPU s | Live/allocated heap MB | End/peak RSS MB |
|---|---|---:|---|---|
|Default|11.29/9.52/10.22|13.27|241/474|456/456|
|Overlap|11.68/10.22/17.50|13.44|240/470|459/459|
|Joint|11.56/10.09/10.86|13.60|259/482|456/456|
|Mutex + overlap|11.84/10.48/18.98|13.70|239/474|459/459|

All three challengers exceeded 5% P99 overhead in this trial. Scheduling
and system noise preclude a precise causal attribution.

## Selection costs and next step

For 50/100/200/256/384/512/1024 synthetic addresses, mean selection
including test bookkeeping over 120 epochs cost 5/10/21/27/38/50/95 µs.
All received service in the equal-demand selection test. State and bid
were 72 and 32 bytes on arm64. Live malloc delta including the served-key
set was 197–254 bytes/address, excluding prebuilt strings. The cache
budget measures charged capacity, not isolated allocator overhead per
entry. The two-pane test averaged 2816 charged bytes per distinct slice.
Disk hits count actual reads, so more hits may indicate redundant work.

Across the same 75 traces, two successive four-minute decodes took
1107 ms, 4530 retained rows and 347760 cumulative point-capacity bytes.
Decoding their five-minute union once took 585 ms, 2784 rows and 208040
bytes. This estimates the value of coalescing simultaneous overlapping
requests. It is an offline cost comparison. It does not validate publishing
a longer horizon, checkpointed gzip decoding or exact boundary equivalence.
No incremental format or production cache change is justified yet.

**Recommendation.** Keep the default 256/512 allocation and existing
replacement policy. Investigate sharing one decode for already outstanding
overlapping requests and measuring presentation latency on a loaded
workstation. Avoid increasing capacity globally. No arm established 30 new
independent recoveries, a 10% matched moving-time reduction and acceptable
frame cost. No new accuracy scores, independently verified premature
removal, false continuation or association rates are available. Original
mode, physical gates and the [production smoother](trajectory.md) are
unchanged. Tests cover seeking, index replacement, cancellation, eviction
and midnight. Timing results cover accelerated forward playback and
synthetic selection, without a full network-by-seek or multi-GPU matrix.
The mock transport and the complete playback experiments are separate.

## Reproduce

Use the [population recipe](playback-continuity.md) for private WORK
inputs and the same Release targets on macOS, adding stars_adsb_tests.
Keep the six-part Dec 13 trace caches. For A9014 and CVG15 use three
adjoining TAIS parts with only the central part under each window's tais/
directory for population extraction. Run hold with population for the
two UTC timestamps below, using the corresponding daily release indexes.
The archived fixtures are required after retention expires. Keep WORK
absolute and run from the project root.

```bash
set -eo pipefail
export WORK
go build -o "$WORK/schedreduce" ./net/tests/playback
driver=net/tests/playback/schedule.sh
at=2026-12-13T20:10:00Z
export STARS_COMPARE="cap256 cap128 cap384 cap512 cap1024 gap cache lead10 overlap joint"
for site in N90 C90 MIA; do
  bash "$driver" "$site" "$at" $STARS_COMPARE
done
"$WORK/schedreduce" "$WORK"/{N9013,C9013,MIA13}
bash "$driver" N90 "$at" lead5 lead20 lead30 lead60 repeat stable lock locked
export STARS_COMPARE="cap256 cap384 overlap joint"
bash "$driver" A90 2026-12-14T21:10:00Z $STARS_COMPARE
bash "$driver" CVG 2026-12-15T16:10:00Z $STARS_COMPARE
"$WORK/schedreduce" "$WORK"/{A9014,CVG15}
build/stars/stars_fusion_tests scheduling schedulerLoads
export STARS_FUSION_TEST_AT=$at STARS_LOAD_TRACES=$WORK/N9013/traces
STARS_LOAD_FAILURE=1 build/net/stars_adsb_tests paneLoad
STARS_LOAD_FAILURE=1 STARS_LOCAL_LOCK=1 build/net/stars_adsb_tests paneLoad
export STARS_CONTINUITY_DIR=$WORK STARS_CONTINUITY_TRACES=$STARS_LOAD_TRACES
frames=build/stars/stars_radar_tests
"$frames" playbackFrames
STARS_POLICY=reuse "$frames" playbackFrames
STARS_POLICY=reuse STARS_RANK=cache "$frames" playbackFrames
STARS_POLICY=reuse STARS_LOCAL_LOCK=1 "$frames" playbackFrames
```

Audit columns are peak eligible, changes, peak observed pending, disk hits,
evictions, retained bytes, compressed decode bytes, summed worker ms, peak
aircraft jobs and peak active workers. Later follow-up instrumentation adds
recovered seconds and parse ns. Next line gives hold seconds, denial counts
(invalid identity, other ineligible including duplicate, pane capacity,
service refusal), witnessed seconds and resumes. Divide reducer counts by
two for seconds. Series show count, mean, median, P95 and P99. Each .perf
includes macOS peak RSS. Use fresh output names for repeats. CPU timing and
cache occupancy vary with load. One incomplete run during disk pressure
was discarded and repeated. An additional cold mutex run without failure
injection reached 9.31 s P99, underscoring variability.
