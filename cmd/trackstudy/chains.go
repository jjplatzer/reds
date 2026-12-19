package main

import (
	"fmt"
	"math"
	"slices"
	"sort"
)

// A chain is a review hypothesis about a physical source. It never joins
// radar lifetimes. Each segment retains its own detections and lifecycle.
type segment struct {
	ID     string
	Points [][3]float64
	Drop   int64
}
type chain struct {
	Segments             []segment
	RMS, Speed, Duration float64
}

func (g *track) id() string {
	return fmt.Sprintf("%s/%d/%s", g.first.Site, g.first.Time, g.first.Number)
}

type edge struct {
	to   *track
	cost float64
}
type graph struct{ prev, next map[*track][]edge }

func endpoint(g *track, last bool) (vector, bool) {
	p := g.first
	if last {
		p = g.end()
	}
	if p.East != nil && p.North != nil {
		return measured(p, vector{}), true
	}
	if len(g.points) < 2 {
		return vector{}, false
	}
	i := 0
	if last {
		i = len(g.points) - 2
	}
	if !clean(g.points[i], g.points[i+1]) {
		return vector{}, false
	}
	return velocity(g.points[i], g.points[i+1]), true
}

// The two-minute search and motion limits only bound manual review.
// Include isolated detections if they have measured velocity.
func transition(a, b *track) (float64, bool) {
	p, q := a.end(), b.first
	dt := float64(q.Time-p.Time) / 1000
	if !a.sameWindow(b) || p.Number == q.Number || dt <= 0 || dt > 120 || q.Time <= a.last || q.Receipt <= p.Receipt || q.Receipt < a.drop {
		return 0, false
	}
	u, ok := endpoint(a, true)
	if !ok {
		return 0, false
	}
	v, ok := endpoint(b, false)
	if !ok {
		return 0, false
	}
	x, y := delta(p, q)
	if math.Hypot(x, y) > 250*dt+150 {
		return 0, false
	}
	err := (math.Hypot(x-dt*u.x, y-dt*u.y) + math.Hypot(x-dt*v.x, y-dt*v.y)) / 2
	if err > min(1500, 300+20*dt) {
		return 0, false
	}
	accel := math.Hypot(v.x-u.x, v.y-u.y) / dt
	turn := math.Abs(math.Atan2(u.x*v.y-u.y*v.x, u.x*v.x+u.y*v.y)) * 180 / math.Pi / dt
	return err/(200+10*dt) + min(1, accel/5) + min(1, turn/6) + dt/240, true
}

func makeGraph(all []*track) graph {
	gr := graph{map[*track][]edge{}, map[*track][]edge{}}
	var nodes []*track
	for _, g := range all {
		if g.anonymous && !g.conflict && len(g.points) > 0 {
			nodes = append(nodes, g)
		}
	}
	sort.SliceStable(nodes, func(i, j int) bool { return nodes[i].first.Time < nodes[j].first.Time })
	for i, a := range nodes {
		for _, b := range nodes[i+1:] {
			if b.first.Time-a.end().Time > 120000 {
				break
			}
			if cost, ok := transition(a, b); ok {
				gr.next[a] = append(gr.next[a], edge{b, cost})
				gr.prev[b] = append(gr.prev[b], edge{a, cost})
			}
		}
	}
	return gr
}

// Least squares in local metres against actual measurement times. The fit
// describes agreement with uniform motion, not independent position accuracy.
func fit(nodes []*track) (float64, float64) {
	f := lineFit(nodes)
	return f.rms, f.speed / knot
}

type motionFit struct {
	rms, speed, meanTime float64
	slope, center        vector
}

func lineFit(nodes []*track) motionFit {
	origin := nodes[0].first
	var n, t, x, y, tt, tx, ty, rr float64
	for _, g := range nodes {
		for _, p := range g.points {
			dt := float64(p.Time-origin.Time) / 1000
			dx, dy := delta(origin, p)
			n++
			t += dt
			x += dx
			y += dy
			tt += dt * dt
			tx += dt * dx
			ty += dt * dy
			rr += dx*dx + dy*dy
		}
	}
	den := tt - t*t/n
	if den <= 0 {
		return motionFit{}
	}
	a, b := tx-t*x/n, ty-t*y/n
	speed := math.Hypot(a, b) / den
	return motionFit{
		rms:   math.Sqrt(max(0, (rr-(x*x+y*y)/n-den*speed*speed)/n)),
		speed: speed, meanTime: t / n, slope: vector{a / den, b / den}, center: vector{x / n, y / n},
	}
}

type path struct {
	nodes       []*track
	cost, score float64
}

func (gr graph) paths(center *track) []chain {
	// Expand outwards from the selected generation. Deduplicate paths that
	// reach the same sequence by prepending and appending in different orders.
	beam := []path{{nodes: []*track{center}}}
	var candidates []path
	better := func(a, b path) bool { return a.score > b.score }
	for depth := 1; depth < 8; depth++ {
		var next []path
		seen := map[[8]*track]bool{}
		for _, p := range beam {
			for side, edges := range [][]edge{gr.prev[p.nodes[0]], gr.next[p.nodes[len(p.nodes)-1]]} {
				for _, e := range edges {
					if slices.ContainsFunc(p.nodes, func(g *track) bool { return g.first.Number == e.to.first.Number }) {
						continue
					}
					var key [8]*track
					copy(key[1-side:], p.nodes)
					key[side*depth] = e.to
					if seen[key] {
						continue
					}
					seen[key] = true
					nodes := key[:depth+1]
					rms, _ := fit(nodes)
					cost := p.cost + e.cost
					score := float64(depth)*1.8 - cost - math.Log1p(rms/150)
					next = append(next, path{nodes, cost, score})
				}
			}
		}
		sort.SliceStable(next, func(i, j int) bool { return better(next[i], next[j]) })
		beam = next[:min(12, len(next))]
		candidates = append(candidates, beam...)
	}
	sort.SliceStable(candidates, func(i, j int) bool { return better(candidates[i], candidates[j]) })
	var result []chain
	for _, p := range candidates {
		var c chain
		c.RMS, c.Speed = fit(p.nodes)
		c.Duration = float64(p.nodes[len(p.nodes)-1].end().Time-p.nodes[0].first.Time) / 1000
		for _, g := range p.nodes {
			c.Segments = append(c.Segments, segment{g.id(), coords(g), g.drop})
		}
		result = append(result, c)
		if len(result) == 3 {
			break
		}
	}
	return result
}
