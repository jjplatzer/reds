package main

import (
	"fmt"
	"math"
	"os"
	"slices"
	"strings"
)

// Adjust only the intercept on validation, retaining the training slopes.
// Quantile correction uses log-scale residuals from disjoint aircraft.
func (m *fit) calibrate(data []example) float64 {
	var delta [8]float64
	var scores []float64
	maxScore := map[string]float64{}
	for _, b := range data {
		s := math.Log(max(.01, b.maximum()) / b.pred[8])
		scores = append(scores, s)
		if prev, ok := maxScore[b.id]; !ok || s > prev {
			maxScore[b.id] = s
		}
	}
	for i := range delta {
		low, high := -6., 6.
		for range 24 {
			mid := (low + high) / 2
			diff := 0.
			for _, b := range data {
				diff += sigmoid(dot(m.w[14+i], b.x)+mid) - b.labels()[i]
			}
			if diff > 0 {
				high = mid
			} else {
				low = mid
			}
		}
		m.w[14+i][0] += (low + high) / 2
	}
	quantile := func(v []float64) float64 {
		slices.Sort(v)
		i := int(math.Ceil(.9*float64(len(v)+1))) - 1
		if i >= len(v) {
			return math.Inf(1)
		}
		return v[i]
	}
	offset := quantile(scores)
	m.w[22][0] += offset
	scores = scores[:0]
	for _, v := range maxScore {
		scores = append(scores, v)
	}
	return math.Exp(quantile(scores) - offset)
}

type calibrationBin struct{ n, p, y, loss float64 }

func (b *calibrationBin) add(p, y float64) { b.n++; b.p += p; b.y += y; b.loss += p*p + y*(1-2*p) }

func confidence(set string, data []example, factor float64) {
	var bins [8][6]calibrationBin
	hits := 0
	missed := map[string]bool{}
	for _, b := range data {
		if b.maximum() <= b.pred[8] {
			hits++
		}
		missed[b.id] = missed[b.id] || b.maximum() > factor*b.pred[8]
		for i, y := range b.labels() {
			p := b.pred[i]
			bins[i][0].add(p, y)
			bins[i][1+min(4, int(p*5))].add(p, y)
		}
	}
	misses := 0
	for _, v := range missed {
		if v {
			misses++
		}
	}
	fmt.Fprintln(os.Stderr, "coverage", set, len(data), hits, len(missed), misses, factor)
	for i, row := range bins {
		for j, b := range row {
			if b.n > 0 {
				fmt.Fprintln(os.Stderr, "bin", set, i, j, b.n, b.p/b.n, b.y/b.n, b.loss/b.n)
			}
		}
	}
	for _, cut := range []float64{.05, .1, .2, .4, 1} {
		var n, fail, long, bad int
		for _, b := range data {
			if b.pred[5] > cut {
				continue
			}
			n++
			if b.maximum() > 25 {
				fail++
			}
			if b.band == "60" {
				long++
				if b.maximum() > 25 {
					bad++
				}
			}
		}
		fmt.Fprintln(os.Stderr, "risk25", set, cut, n, fail, long, bad)
	}
}

type phaseSummary struct {
	metrics
	jump  float64
	count int
}

func reportPhase(set string, data []example, factor float64) {
	groups := map[string]*phaseSummary{}
	var valid []example
	var overhead float64
	for _, b := range data {
		overhead += b.pred[9]
		keys := []string{"all", "all-" + b.band}
		if !b.accepted {
			keys = append(keys, "gate-failure")
		} else if !b.valid {
			keys = append(keys, "shift-or-fit-failure")
		}
		if b.valid {
			valid = append(valid, b)
			keys = append(keys, "supported")
			if b.rate {
				keys = append(keys, "rate")
			}
			if b.bank {
				keys = append(keys, "bank")
			}
		}
		if b.common() {
			keys = append(keys, "versus-constant")
			if b.x[6] > 0 {
				keys = append(keys, "rebroadcast")
			} else {
				keys = append(keys, "direct")
			}
			if b.site == "MIA" {
				for i, v := range []float64{b.x[3], b.x[4], b.x[5], b.x[12]} {
					label := []string{"gap", "speed", "maneuver", "mismatch"}[i]
					if v > []float64{.4, .6, .2, .4}[i] {
						label += "-high"
					} else {
						label += "-low"
					}
					keys = append(keys, label)
				}
			}
			keys = append(keys, "common", "common-"+b.band, b.site)
			if b.site == "CVG" || b.site == "A80" {
				keys = append(keys, "unseen")
			}
		}
		for _, group := range keys {
			for i, name := range arms {
				key := strings.Join([]string{set, group, name}, ",")
				m := groups[key]
				if m == nil {
					m = &phaseSummary{}
					groups[key] = m
				}
				used := 0.
				if b.valid {
					used = 1
				}
				for j, p := range b.points {
					r := p[i]
					ref := p[0].norm()
					if group == "versus-constant" {
						ref = p[22].norm()
					}
					m.add(b.id, j == 0, []float64{used, r.norm(), math.Abs(r.a), math.Abs(r.b), r.v, r.r}, ref)
					if j == 0 && r.j >= 0 {
						m.jump += r.j
						m.count++
					}
				}
			}
		}
	}
	fmt.Fprintln(os.Stderr, "inference", set, overhead, len(data))
	confidence(set, valid, factor)
	for _, key := range sortedKeys(groups) {
		m := groups[key]
		fmt.Printf("%s,%.4f,", key, m.jump/float64(m.count))
		m.print("metrics")
	}
}

func calibrate(root string) error {
	if os.Getenv("SCORER") == "" {
		return fmt.Errorf("set SCORER to the stars_gaps executable")
	}
	lag, e := registrationFit(root)
	if e != nil {
		return e
	}
	m := fit{lag: lag}
	fmt.Fprintln(os.Stderr, lag)
	fmt.Println("set,group,model,jump,metric,blocks,fixed_supported,points,aircraft,mae,rmse,median,p95,p99,along,cross,velocity,roughness,gain,low,high")
	factor := 1.
	for _, set := range []string{"train", "validation", "test", "replicate"} {
		var data []example
		for _, s := range windows() {
			if s.set != set {
				continue
			}
			if e = scoreWindow(root, s, &m, func(b example) {
				if b.valid || set == "test" || set == "replicate" {
					data = append(data, b)
				}
			}); e != nil {
				return e
			}
		}
		if len(data) == 0 {
			return fmt.Errorf("empty %s", set)
		}
		switch set {
		case "train":
			m.train(data)
			fmt.Fprintln(os.Stderr, "trained", len(data), m.split, m.threshold, m.leaf)
		case "validation":
			factor = m.calibrate(data)
			fmt.Fprintln(os.Stderr, "validated", len(data))
		default:
			reportPhase(set, data, factor)
		}
	}
	return nil
}
