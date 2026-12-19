package main

import (
	"bufio"
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"math"
	"slices"
)

// Each feature vector describes one anonymous generation. Neither reviewed
// links nor the reviewer-selected path are available during inference.
type example struct {
	id, site, day string
	lat, lon      float64
	x             []float64
	label         int
	linked        bool
	shape, domain []float64
}

const fragmentSize = 11

func flag(ok bool) float64 {
	if ok {
		return 1
	}
	return 0
}

// Undefined measurements stay missing until a training fold is available.
func logMean(total, n float64) float64 {
	if n == 0 {
		return math.NaN()
	}
	return math.Log1p(total / n)
}

func reported(p report) (vector, bool) {
	if p.East == nil || p.North == nil {
		return vector{}, false
	}
	return vector{*p.East * knot, *p.North * knot}, true
}

func fragment(g *track) []float64 {
	p := g.first
	duration := float64(g.end().Time-p.Time) / 1000
	var distance, disagreement, change, compared, pairs float64
	u, hasU := reported(p)
	present := flag(hasU)
	for i, q := range g.points[1:] {
		prev := g.points[i]
		v := velocity(prev, q)
		distance += v.speed() * float64(q.Time-prev.Time) / 1000
		w, hasW := reported(q)
		present += flag(hasW)
		// Use both reports when possible. A single measured endpoint can
		// support a velocity residual, but cannot establish velocity change.
		if hasU || hasW {
			k := flag(hasU) + flag(hasW)
			disagreement += math.Hypot((u.x+w.x)/k-v.x, (u.y+w.y)/k-v.y)
			compared++
		}
		if hasU && hasW {
			change += math.Hypot(u.x-w.x, u.y-w.y)
			pairs++
		}
		u, hasU = w, hasW
	}
	n := float64(len(g.points))
	dx, dy := delta(p, g.end())
	rms, _ := fit([]*track{g})
	if n == 2 {
		rms = 0 // Prevent trees from splitting on floating-point cancellation.
	}
	return []float64{math.Log(n), math.Log1p(duration), float64(g.coast) / (n + float64(g.coast)), math.Log1p(distance / duration),
		math.Hypot(dx, dy) / max(1, distance), logMean(disagreement, compared), logMean(change, pairs), math.Log1p(rms), math.Log1p(distance), present / n, pairs / (n - 1)}
}

func features(g *track, gr graph) example {
	p := g.first
	x := fragment(g)
	duration := float64(g.end().Time-p.Time) / 1000
	speed := math.Expm1(x[3])
	paths := gr.paths(g)
	span, residual, speedGap := math.NaN(), math.NaN(), math.NaN()
	extra := 0.
	if len(paths) > 0 {
		h := paths[0]
		span = math.Log(h.Duration / duration)
		extra = float64(len(h.Segments) - 1)
		residual = math.Log1p(h.RMS)
		speedGap = math.Log1p(math.Abs(h.Speed*knot - speed))
	}
	x = append(x, extra, span, residual, speedGap, float64(len(gr.prev[g])+len(gr.next[g])), flag(len(paths) > 0))
	return example{id: g.id(), site: p.Site, day: g.day(), lat: p.Lat, lon: p.Lon, x: x, label: -1, linked: len(paths) > 0, shape: kinematics(g)}
}

// Keep one receipt window in memory. Reject repeats to avoid counting the
// same reference traffic twice, including overlapping ten-minute exports.
func windows(in io.Reader, visit func([]*track) error) error {
	scanner := bufio.NewScanner(in)
	var buf bytes.Buffer
	type window struct {
		Site  string
		Start int64
	}
	seen := map[window]bool{}
	var current window
	flush := func() error {
		if buf.Len() == 0 {
			return nil
		}
		tracks, err := read(&buf)
		if err != nil {
			return err
		}
		return visit(tracks)
	}
	for scanner.Scan() {
		var w window
		if err := json.Unmarshal(scanner.Bytes(), &w); err != nil {
			return err
		}
		if current != w {
			if err := flush(); err != nil {
				return err
			}
			for _, t := range []int64{w.Start, w.Start + 300} {
				k := window{w.Site, t}
				if seen[k] {
					return fmt.Errorf("overlapping input %v", w)
				}
				seen[k] = true
			}
			current = w
		}
		buf.Write(scanner.Bytes())
		buf.WriteByte('\n')
	}
	if err := scanner.Err(); err != nil {
		return err
	}
	return flush()
}

// Reference labels are never inferred. Use historical distributions of
// motion and recurrence to describe an observation in its local context.
func contextFor(train, refs []example) func(example) []float64 {
	scale := normalizer(train)
	scaled := make([][]float64, len(refs))
	for i, r := range refs {
		scaled[i] = scale(r)
	}
	return func(e example) []float64 {
		normalized := scale(e)
		var tight, near float64
		nearest := 10000.
		var local, similar float64
		var typicality, density float64
		residuals := make([]float64, 0, len(refs))
		for i, r := range refs {
			dx := (r.lon - e.lon) * 111120 * math.Cos(e.lat*math.Pi/180)
			d := math.Hypot(dx, (r.lat-e.lat)*111120)
			nearest = min(nearest, d)
			tight += flag(d < 200)
			near += flag(d < 500)
			if d < 2000 {
				local++
			}
			// Condition speed consistency on fragment length and speed.
			if !math.IsNaN(e.x[5]) && !math.IsNaN(r.x[5]) && math.Abs(e.x[0]-r.x[0]) < .45 && math.Abs(e.x[3]-r.x[3]) < .5 {
				similar++
				if r.x[5] <= e.x[5] {
					typicality++
				}
			}
			other := scaled[i]
			var sq float64
			for j := 0; j < fragmentSize; j++ {
				v := normalized[j] - other[j]
				sq += v * v
			}
			residuals = append(residuals, sq)
		}
		slices.Sort(residuals)
		if len(residuals) > 0 {
			density = math.Sqrt(residuals[min(9, len(residuals)-1)])
		}
		return []float64{math.Log1p(nearest), math.Log1p(local), (typicality + 1) / (similar + 2), density, math.Log1p(tight), math.Log1p(near)}
	}
}

// Compare successive displacement velocities at their interval midpoints.
// A stationary interval breaks the heading sequence.
func turn(a, b vector) float64 {
	return math.Atan2(a.y*b.x-a.x*b.y, a.x*b.x+a.y*b.y) * 180 / math.Pi
}

func kinematics(g *track) []float64 {
	var dtSum, dtSq, speedSum, speedSq, gaps, peakAccel float64
	var totalTurn, peakTurn, turns, flips, sign, maxError float64
	f := lineFit([]*track{g})
	var last vector
	var prevDT float64
	for i, p := range g.points {
		t := float64(p.Time-g.first.Time)/1000 - f.meanTime
		x, y := delta(g.first, p)
		maxError = max(maxError, math.Hypot(x-f.center.x-t*f.slope.x, y-f.center.y-t*f.slope.y))
		if i == 0 {
			continue
		}
		q := g.points[i-1]
		dt := float64(p.Time-q.Time) / 1000
		v := velocity(q, p)
		speed := v.speed()
		dtSum += dt
		dtSq += dt * dt
		gaps += flag(dt > 15)
		speedSum += speed
		speedSq += speed * speed
		if i > 1 {
			mid := (prevDT + dt) / 2
			peakAccel = max(peakAccel, math.Hypot(v.x-last.x, v.y-last.y)/mid)
			if last.speed() >= 1 && speed >= 1 {
				angle := turn(last, v)
				rate := math.Abs(angle) / mid
				totalTurn += rate
				turns++
				peakTurn = max(peakTurn, rate)
				if math.Abs(angle) > 1 {
					flips += flag(angle*sign < 0)
					sign = angle
				}
			} else {
				sign = 0
			}
		}
		last, prevDT = v, dt
	}
	n := float64(len(g.points) - 1)
	variance := func(sum, sq float64) float64 { return max(0, (sq-sum*sum/n)/n) }
	if n == 1 {
		maxError = 0 // Two points always lie exactly on the fitted line.
		peakAccel = math.NaN()
	}
	if turns == 0 {
		peakTurn = math.NaN()
	}
	return []float64{math.Log1p(math.Sqrt(variance(speedSum, speedSq))), math.Log1p(peakAccel),
		logMean(totalTurn, turns), math.Log1p(peakTurn), flips, math.Log1p(variance(dtSum, dtSq)), gaps / n, math.Log1p(maxError), flag(turns > 0)}
}

// Zero can be an altitude placeholder. Keep its indicator, but never
// subtract terrain from it or differentiate through it.
func domainFeatures(g *track, geo geography) []float64 {
	p := g.first
	altitude, ground, clearance, climb := math.NaN(), math.NaN(), math.NaN(), math.NaN()
	if geo.Terrain != nil {
		ground = float64(*geo.Terrain)
	}
	if p.Alt != nil && *p.Alt != 0 {
		altitude = *p.Alt
		clearance = altitude - ground
		if q := g.end(); q.Alt != nil && *q.Alt != 0 {
			climb = (*q.Alt - altitude) * 60000 / float64(q.Time-p.Time)
		}
	}
	return []float64{altitude, ground, clearance, climb, flag(p.Alt == nil), flag(p.Alt != nil && *p.Alt == 0), flag(geo.Terrain == nil), math.Log1p(geo.RunwayKM), geo.alignment}
}
