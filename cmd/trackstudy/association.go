package main

import (
	"bufio"
	"fmt"
	"math"
	"math/rand/v2"
	"os"
	"os/exec"
	"path/filepath"
	"sort"
)

const knot = 1852. / 3600

type vector struct{ x, y float64 }

func (v vector) speed() float64 { return math.Hypot(v.x, v.y) }
func velocity(p, q report) vector {
	x, y := delta(p, q)
	dt := float64(q.Time-p.Time) / 1000
	return vector{x / dt, y / dt}
}
func measured(p report, fallback vector) vector {
	if p.East == nil || p.North == nil {
		return fallback
	}
	return vector{*p.East * knot, *p.North * knot}
}

type pair struct {
	match    bool
	features []float64
	rule, ml float64
}
type query struct {
	kind           string
	pairs          []*pair
	slow, parallel bool
}

// Each fragment exposes two positions. Masked interiors and identifiers never
// enter features. Perturb the query once, identically for every candidate.
func compare(p, q report, a, b, u, v vector) *pair {
	dt := float64(q.Time-p.Time) / 1000
	x, y := delta(p, q)
	err := func(w vector) float64 { return math.Hypot(x-dt*w.x, y-dt*w.y) }
	diff := func(s, t vector) float64 { return math.Hypot(s.x-t.x, s.y-t.y) }
	f, r := err(u), err(v)
	return &pair{features: []float64{dt, f, r, err(a), err(b), diff(a, b), diff(u, v), diff(a, u), diff(b, v), math.Abs(a.speed() - b.speed()), a.speed(), math.Hypot(x, y)}, rule: (f + r) / 2}
}

func clean(p, q report) bool { return q.Time > p.Time && q.Time-p.Time <= 15000 }
func makeQueries(tracks []*track, day string) (train, test []query) {
	seen := map[string]bool{}
	for _, g := range tracks {
		if g.day() < day {
			seen[g.address] = true
		}
	}
	rng := rand.New(rand.NewPCG(42, 91))
	for _, g := range tracks {
		if !g.identified() || len(g.points) < 2 || g.day() >= day && (g.day() != day || seen[g.address]) {
			continue
		}
		var pool []*track
		for _, h := range tracks {
			if h.identified() && g.sameWindow(h) && len(h.points) >= 2 && (g.day() < day || !seen[h.address]) {
				pool = append(pool, h)
			}
		}
		points := g.points
		if g.day() == day && g.drop > 0 && clean(points[len(points)-2], g.end()) {
			p := g.end()
			a := velocity(points[len(points)-2], p)
			trial := query{kind: "observed"}
			for _, h := range pool {
				q := h.first
				if !q.New || q.Number == p.Number || q.Receipt < g.drop || q.Time <= p.Time || q.Time-p.Time > 60000 || !clean(q, h.points[1]) {
					continue
				}
				b := velocity(q, h.points[1])
				row := compare(p, q, a, b, measured(p, a), measured(q, b))
				if row.rule > 9260 && h.address != g.address {
					continue
				}
				row.match = h.address == g.address && h.acid == g.acid
				trial.pairs = append(trial.pairs, row)
			}
			test = append(test, trial)
		}
		if len(points) < 5 {
			continue
		}
		i := 1 + rng.IntN(len(points)-3)
		p := points[i]
		if !clean(points[i-1], p) {
			continue
		}
		a := velocity(points[i-1], p)
		target := p.Time + int64(5+rng.IntN(46))*1000
		j := i + 1
		for j < len(points)-1 && points[j].Time < target {
			j++
		}
		if j >= len(points)-1 || points[j].Time-p.Time > 60000 {
			continue
		}
		valid := true
		for k := i; k <= j; k++ {
			if !clean(points[k], points[k+1]) {
				valid = false
			}
		}
		if !valid || g.coast != 0 {
			continue
		}
		for _, kind := range []string{"clean", "masked", "noisy"} {
			u := measured(p, a)
			if kind == "masked" {
				u = a
			}
			if kind == "noisy" {
				u.x += rng.NormFloat64() * 15
				u.y += rng.NormFloat64() * 15
			}
			trial := query{kind: kind, slow: a.speed() <= 90*knot}
			for _, h := range pool {
				if h != g && (g.address == h.address || g.acid == h.acid) {
					continue
				}
				ps := h.points
				k := sort.Search(len(ps), func(k int) bool { return ps[k].Time >= points[j].Time })
				if k > 0 && (k == len(ps) || points[j].Time-ps[k-1].Time < ps[k].Time-points[j].Time) {
					k--
				}
				if k >= len(ps)-1 || !clean(ps[k], ps[k+1]) || ps[k].Time <= p.Time || math.Abs(float64(ps[k].Time-points[j].Time)) > 5000 {
					continue
				}
				q := ps[k]
				b := velocity(q, ps[k+1])
				v := measured(q, b)
				if kind == "masked" {
					v = b
				}
				row := compare(p, q, a, b, u, v)
				if row.rule > 9260 {
					continue
				}
				row.match = h == g
				// A close heading match is a proxy for parallel traffic, not runway intent.
				if !row.match && a.speed() > 10 && b.speed() > 10 && (a.x*b.x+a.y*b.y) > math.Cos(math.Pi/12)*a.speed()*b.speed() {
					trial.parallel = true
				}
				trial.pairs = append(trial.pairs, row)
			}
			if len(trial.pairs) == 0 {
				continue
			}
			if g.day() < day {
				train = append(train, trial)
			} else {
				test = append(test, trial)
			}
		}
	}
	return
}

func associate(tracks []*track, day string) error {
	train, test := makeQueries(tracks, day)
	dir, err := os.MkdirTemp("", "trackstudy")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	run := func(args ...string) error {
		c := exec.Command("lightgbm", append(args, "num_threads=2", "verbosity=-1")...)
		c.Dir = dir
		if out, err := c.CombinedOutput(); err != nil {
			return fmt.Errorf("lightgbm: %w %s", err, out)
		}
		return nil
	}
	for name, set := range map[string][]query{"train": train, "test": test} {
		f, err := os.Create(filepath.Join(dir, name))
		if err != nil {
			return err
		}
		w := bufio.NewWriter(f)
		pos, n := 0, 0
		for _, t := range set {
			for _, p := range t.pairs {
				n++
				y := 0
				if p.match {
					pos++
					y = 1
				}
				if name == "train" {
					fmt.Fprint(w, y, "\t")
				}
				for i, x := range p.features {
					if i > 0 {
						fmt.Fprint(w, "\t")
					}
					fmt.Fprint(w, x)
				}
				fmt.Fprintln(w)
			}
		}
		if err = w.Flush(); err != nil {
			return err
		}
		if err = f.Close(); err != nil {
			return err
		}
		fmt.Println(name, len(set), "queries", n, "pairs", pos, "matches")
		if pos == 0 || pos == n {
			return fmt.Errorf("insufficient %s pairs", name)
		}
	}
	if err = run("task=train", "data=train", "objective=binary", "num_iterations=40", "num_leaves=7", "min_data_in_leaf=30", "output_model=model"); err != nil {
		return err
	}
	if err = run("task=predict", "data=test", "input_model=model", "output_result=scores"); err != nil {
		return err
	}
	f, err := os.Open(filepath.Join(dir, "scores"))
	if err != nil {
		return err
	}
	defer f.Close()
	scores := bufio.NewReader(f)
	for _, t := range test {
		for _, p := range t.pairs {
			if _, err = fmt.Fscan(scores, &p.ml); err != nil {
				return err
			}
		}
	}
	for _, kind := range []string{"clean", "masked", "noisy", "slow-clean", "parallel-clean", "observed"} {
		for _, ml := range []bool{false, true} {
			var yes, correct, wrong, no, falseLinks, empty int
			for _, q := range test {
				if q.kind != kind && !(q.kind == "clean" && (kind == "slow-clean" && q.slow || kind == "parallel-clean" && q.parallel)) {
					continue
				}
				positive, negative := false, false
				for _, p := range q.pairs {
					positive = positive || p.match
					negative = negative || !p.match
				}
				if positive {
					yes++
					if p := selectPair(q.pairs, ml, false); p != nil {
						if p.match {
							correct++
						} else {
							wrong++
						}
					}
				}
				// Remove the real successor. Count only trials with a remaining decoy.
				if negative && (!positive || kind != "observed") {
					no++
					if selectPair(q.pairs, ml, true) != nil {
						falseLinks++
					}
				}
				if !positive && !negative {
					empty++
				}
			}
			fmt.Printf("%s ml=%v accepted correct %d/%d wrong %d; decoy links %d/%d; empty %d\n", kind, ml, correct, yes, wrong, falseLinks, no, empty)
		}
	}
	return nil
}

func selectPair(rows []*pair, ml, remove bool) *pair {
	var best *pair
	score := math.Inf(-1)
	for _, p := range rows {
		if remove && p.match {
			continue
		}
		s := -p.rule
		if ml {
			s = p.ml
			if s < .95 {
				continue
			}
		} else if p.rule > 500 {
			continue
		}
		if s > score {
			score = s
			best = p
		} else if s == score {
			best = nil
		}
	}
	return best
}
