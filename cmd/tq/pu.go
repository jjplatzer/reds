package main

import (
	"fmt"
	"hash/fnv"
	"math"
	"slices"
)

// Compare the same short observation prefixes for every population. Remove
// coast, identity, altitude, location and graph evidence: synthetic fragments
// cannot reproduce the actual lifecycle or anonymous association process.
func motion(g *track) example {
	part := *g
	part.points = g.points[:min(5, len(g.points))]
	x := fragment(&part)
	return example{id: g.id(), site: g.first.Site, day: g.day(), label: -1, x: slices.Delete(x, 2, 3)}
}

func positiveFragment(g *track) (example, bool) {
	if !g.identified() || len(g.points) < 2 || g.coast != 0 {
		return example{}, false
	}
	// Vary the slice deterministically without selecting for a smooth path.
	h := fnv.New32a()
	h.Write([]byte(g.id()))
	n := 2 + int(h.Sum32()%uint32(min(4, len(g.points)-1)))
	start := int(h.Sum32()>>8) % (len(g.points) - n + 1)
	pts := g.points[start : start+n]
	for i, p := range pts {
		if p.Address != g.address || p.ADSB == nil || !*p.ADSB || p.East == nil || p.North == nil || i > 0 && !clean(pts[i-1], p) {
			return example{}, false
		}
	}
	e := motion(&track{first: pts[0], points: pts})
	e.id = g.address // Used only to deduplicate positives.
	e.label = 1
	return e, true
}

func stratum(e example) int {
	length := int(math.Round(math.Exp(e.x[0])))
	speed := math.Expm1(e.x[2]) / knot
	return 3*(min(4, length)-2) + min(2, int(speed/90))
}

// Match the marginal frequency of length/speed cells, not individual labels.
// A missing positive cell receives no weight. Report support and effective N.
func weights(pos, unlabeled []example, match bool) ([]float64, float64) {
	var p, u [9]int
	for _, e := range pos {
		p[stratum(e)]++
	}
	for _, e := range unlabeled {
		u[stratum(e)]++
	}
	w := make([]float64, len(pos))
	total := 0.
	for i, e := range pos {
		w[i] = 1
		if match {
			j := stratum(e)
			w[i] = float64(u[j]) / float64(p[j])
		}
		total += w[i]
	}
	if total == 0 {
		return nil, 0
	}
	for i := range w {
		w[i] /= total
	}
	if match {
		return w, total / float64(len(unlabeled))
	}
	return w, 1
}

func softplus(z float64) float64 { return max(0, z) + math.Log1p(math.Exp(-math.Abs(z))) }

// Logistic nonnegative PU risk is pi E_P loss(+1) plus the positive
// part of E_U loss(-1) - pi E_P loss(-1). At a negative estimate skip
// the entire negative term, including its gradient.
func puGradient(x [][]float64, pw []float64, pi float64, w, grad, negative []float64) float64 {
	clear(grad)
	clear(negative)
	var positiveRisk, negativeRisk float64
	d := len(w) - 1
	for i, row := range x {
		z := w[d]
		for j, v := range row {
			z += w[j] * v
		}
		prob := 1 / (1 + math.Exp(-z))
		coefficient := 1 / float64(len(x)-len(pw))
		if i < len(pw) {
			a := pi * pw[i]
			positiveRisk += a * softplus(-z)
			for j, v := range row {
				grad[j] += a * (prob - 1) * v
			}
			grad[d] += a * (prob - 1)
			coefficient = -a
		}
		negativeRisk += coefficient * softplus(z)
		for j, v := range row {
			negative[j] += coefficient * prob * v
		}
		negative[d] += coefficient * prob
	}
	if negativeRisk > 0 {
		for j := range grad {
			grad[j] += negative[j]
		}
	}
	return positiveRisk + max(0, negativeRisk)
}

func trainPU(pos, u, test []example, pw []float64, pi float64) []float64 {
	scale := normalizer(u)
	x := make([][]float64, 0, len(pos)+len(u))
	for _, set := range [][]example{pos, u} {
		for _, e := range set {
			x = append(x, scale(e))
		}
	}
	d := len(x[0]) + 1
	w, grad, neg, avg := make([]float64, d), make([]float64, d), make([]float64, d), make([]float64, d)
	w[d-1] = math.Log(pi / (1 - pi))
	for step := range 400 {
		puGradient(x, pw, pi, w, grad, neg)
		for j := range w {
			if j < d-1 {
				grad[j] += .1 * w[j]
			}
			w[j] -= .15 * grad[j]
			if step >= 200 {
				avg[j] += w[j] / 200
			}
		}
	}
	scores := make([]float64, len(test))
	for i, e := range test {
		scores[i] = sigmoid(scale(e), avg)
	}
	return scores
}

func evaluatePU(data, u, positives []example, first string, short map[string]example) error {
	var pos []example
	seen := map[string]bool{}
	for _, p := range positives {
		if p.day < first && !seen[p.id] {
			seen[p.id] = true
			pos = append(pos, p)
		}
	}
	if len(pos) == 0 {
		return fmt.Errorf("no earlier positive examples")
	}
	sites := []string{""}
	for _, e := range data {
		if !slices.Contains(sites, e.site) {
			sites = append(sites, e.site)
		}
	}
	if len(sites) < 3 {
		return fmt.Errorf("PU comparison requires at least two labeled sites")
	}
	inputs := make([]example, len(data))
	for i, e := range data {
		inputs[i] = short[e.id]
	}
	priors := []float64{.1, .3, .5}
	for _, match := range []bool{false, true} {
		transfer := make([]results, len(priors))
		var baseline, combined, masked results
		for _, site := range sites {
			if site != "" {
				for _, y := range []int{0, 1} {
					if !slices.ContainsFunc(data, func(e example) bool { return e.site != site && e.label == y }) {
						return fmt.Errorf("single-class supervised fold outside %s", site)
					}
				}
			}
			var train, unlabeled []example
			for _, e := range pos {
				if e.site != site {
					train = append(train, e)
				}
			}
			for _, e := range u {
				if e.site != site {
					unlabeled = append(unlabeled, e)
				}
			}
			pw, support := weights(train, unlabeled, match)
			if len(pw) == 0 || len(unlabeled) == 0 {
				return fmt.Errorf("insufficient PU training support")
			}
			if site == "" {
				var sq float64
				for _, v := range pw {
					sq += v * v
				}
				fmt.Printf("match=%v positives %d effective %.1f support %.3f\n", match, len(pos), 1/sq, support)
			}
			for j, pi := range priors {
				scores := trainPU(train, unlabeled, inputs, pw, pi)
				if site == "" {
					var r results
					r.add(data, scores)
					fmt.Println("earlier", pi, r)
				} else {
					var test []example
					var held []float64
					for i, e := range data {
						if e.site == site {
							test = append(test, e)
							held = append(held, scores[i])
						}
					}
					transfer[j].add(test, held)
					if pi == .3 {
						comparePU(site, data, inputs, scores, &masked, &baseline, &combined)
					}
				}
			}
		}
		fmt.Println("supervised motion", masked)
		fmt.Println("supervised path", baseline)
		fmt.Println("path plus PU .3", combined)
		for j, r := range transfer {
			fmt.Println("site", priors[j], r)
		}
	}
	return nil
}

// Secondary supervised comparison. The PU estimator scoring both sides
// was frozen using earlier windows outside the held-out facility.
func comparePU(site string, data, inputs []example, scores []float64, metrics ...*results) {
	for variant, r := range metrics {
		var train, test []example
		for i, e := range data {
			switch variant {
			case 0:
				e.x = inputs[i].x
			case 2:
				e.x = append(slices.Clone(e.x), scores[i])
			}
			if e.site == site {
				test = append(test, e)
			} else {
				train = append(train, e)
			}
		}
		r.add(test, logistic(train, test))
	}
}
