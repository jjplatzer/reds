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
}

const fragmentSize = 9

func fragment(g *track) []float64 {
	p := g.first
	duration := float64(g.end().Time-p.Time) / 1000
	var distance, disagreement, change float64
	for i, q := range g.points[1:] {
		prev := g.points[i]
		v := velocity(prev, q)
		distance += v.speed() * float64(q.Time-prev.Time) / 1000
		u, w := measured(prev, v), measured(q, v)
		disagreement += math.Hypot((u.x+w.x)/2-v.x, (u.y+w.y)/2-v.y)
		change += math.Hypot(u.x-w.x, u.y-w.y)
	}
	n := float64(len(g.points))
	dx, dy := delta(p, g.end())
	rms, _ := fit([]*track{g})
	return []float64{math.Log(n), math.Log1p(duration), float64(g.coast) / (n + float64(g.coast)), math.Log1p(distance / duration),
		math.Hypot(dx, dy) / max(1, distance), math.Log1p(disagreement / (n - 1)), math.Log1p(change / (n - 1)), math.Log1p(rms), math.Log1p(distance)}
}
func features(g *track, gr graph) example {
	p := g.first
	x := fragment(g)
	duration := float64(g.end().Time-p.Time) / 1000
	speed := math.Expm1(x[3])
	paths := gr.paths(g)
	var span, extra, residual, speedGap float64
	if len(paths) > 0 {
		h := paths[0]
		span = math.Log(h.Duration / duration)
		extra = float64(len(h.Segments) - 1)
		residual = math.Log1p(h.RMS)
		speedGap = math.Log1p(math.Abs(h.Speed*knot - speed))
	}
	x = append(x, extra, span, residual, speedGap, float64(len(gr.prev[g])+len(gr.next[g])))
	return example{id: g.id(), site: p.Site, day: g.day(), lat: p.Lat, lon: p.Lon, x: x, label: -1, linked: len(paths) > 0}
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
func contextFeatures(e example, refs []example) []float64 {
	nearest := 10000.
	var local, similar float64
	var typicality, density float64
	var residuals []float64
	for _, r := range refs {
		dx := (r.lon - e.lon) * 111120 * math.Cos(e.lat*math.Pi/180)
		d := math.Hypot(dx, (r.lat-e.lat)*111120)
		nearest = min(nearest, d)
		if d < 2000 {
			local++
		}
		// Condition speed consistency on fragment length and speed.
		if math.Abs(e.x[0]-r.x[0]) < .45 && math.Abs(e.x[3]-r.x[3]) < .5 {
			similar++
			if r.x[5] <= e.x[5] {
				typicality++
			}
		}
		var sq float64
		for j := 0; j < fragmentSize; j++ {
			v := e.x[j] - r.x[j]
			sq += v * v
		}
		residuals = append(residuals, sq)
	}
	slices.Sort(residuals)
	if len(residuals) > 0 {
		density = math.Sqrt(residuals[min(9, len(residuals)-1)])
	}
	return []float64{math.Log1p(nearest), math.Log1p(local), (typicality + 1) / (similar + 2), density}
}
