package main

import (
	"bufio"
	"fmt"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
)

var arms = []string{"fixed", "global", "source", "pooled", "CV", "strata", "fast", "slow", "bias", "position", "rate", "roll", "cubic", "poly", "base", "selector", "square", "absolute", "stump", "rule", "half", "adaptiveCV", "constant", "classic"}
var members = []int{0, 12, 13, 14, 5}
var limits = []float64{10, 25, 50, 100}

type vector [13]float64
type fit struct {
	lag       map[string]float64
	w         [28]vector
	split     int
	threshold float64
	leaf      [2]int
}

func dot(a, b vector) float64 {
	var s float64
	for i, x := range a {
		s += x * b[i]
	}
	return s
}
func numberField(s string) float64 {
	x, e := strconv.ParseFloat(s, 64)
	if e != nil || math.IsNaN(x) || math.IsInf(x, 0) {
		panic("bad scorer field: " + s)
	}
	return x
}

// Limit repeated measurements from any one ICAO and shrink weak or poorly
// conditioned estimates to the global fit. Retain the prior for unseen data.
func registrationFit(root string) (map[string]float64, error) {
	regs := map[string]registration{}
	counts := map[string]int{}
	for _, s := range windows() {
		if s.set != "train" {
			continue
		}
		data, e := os.ReadFile(s.dir(root) + "/audit")
		if e != nil {
			return nil, e
		}
		for _, line := range strings.Split(string(data), "\n") {
			f := strings.Fields(line)
			if len(f) == 0 || f[0] != "align" && f[0] != "quality" {
				continue
			}
			start := 5
			if f[0] == "quality" {
				start = 3
			}
			if len(f) < start+4 {
				return nil, fmt.Errorf("truncated registration record")
			}
			x, y, u, v := numberField(f[start]), numberField(f[start+1]), numberField(f[start+2]), numberField(f[start+3])
			keys := []string{"quality"}
			if start == 5 {
				speed := "slow"
				if math.Hypot(u, v) > 120 {
					speed = "fast"
				}
				keys = []string{"all", s.site, f[2], f[3], speed}
			} else if int(numberField(f[2]))&96 == 0 {
				continue
			}
			for _, key := range keys {
				pair := key + f[1]
				counts[pair]++
				if counts[pair] > 12 {
					continue
				}
				r := regs[key]
				r.add(x, y, u, v, 0)
				regs[key] = r
			}
		}
	}
	est := func(r registration, prior float64) float64 {
		if r.n < 30 {
			return prior
		}
		energy := r.square - (r.u*r.u+r.v*r.v)/r.n
		if energy/r.n < 900 {
			return prior
		}
		gain := energy / (energy + 1e6)
		return math.Max(-500, math.Min(100, prior+gain*(1000*r.lag()-prior)))
	}
	out := map[string]float64{"all": est(regs["all"], -156)}
	for k, r := range regs {
		if k != "all" {
			out[k] = est(r, out["all"])
		}
	}
	return out, nil
}

func (m *fit) write(path, site string) error {
	var b strings.Builder
	for _, k := range []string{"all", "adsb_icao", "adsr_icao", site, "climb", "descent", "level", "fast", "slow", "quality"} {
		v, ok := m.lag[k]
		if !ok {
			v = m.lag["all"]
		}
		if k == "quality" {
			v -= m.lag["all"]
		}
		fmt.Fprintln(&b, v)
	}
	for _, row := range m.w {
		for _, v := range row {
			fmt.Fprintln(&b, v)
		}
	}
	fmt.Fprintln(&b, m.split, m.threshold, m.leaf[0], m.leaf[1])
	return os.WriteFile(path, []byte(b.String()), 0600)
}

type residual struct{ a, b, v, r, j float64 }

func (r residual) norm() float64 { return math.Hypot(r.a, r.b) }

type example struct {
	id, site, band              string
	accepted, valid, rate, bank bool
	mask                        int
	x                           vector
	pred                        [10]float64
	points                      [][24]residual
}

// Common support requires all primary fits. Sparse sensors have their own masks.
func (s example) common() bool {
	const full = 1023 | 1<<12 | 1<<21
	return s.mask&full == full
}
func (s example) labels() [8]float64 {
	var out [8]float64
	for _, p := range s.points {
		for j, t := range limits {
			if p[0].norm() > t {
				out[j] += 1 / float64(len(s.points))
				out[j+4] = 1
			}
		}
	}
	return out
}
func (s example) maximum() float64 {
	var v float64
	for _, p := range s.points {
		v = max(v, p[0].norm())
	}
	return v
}

func scoreWindow(root string, s siteWindow, m *fit, consume func(example)) error {
	dir := s.dir(root)
	if e := m.write(dir+"/coeff", s.site); e != nil {
		return e
	}
	cmd := exec.Command(os.Getenv("SCORER"), filepath.Join(dir, "traces"), "0", strconv.FormatInt(s.ms, 10), dir+"/coeff")
	f, e := os.Open(dir + "/blocks")
	if e != nil {
		return e
	}
	defer f.Close()
	log, e := os.Create(dir + "/observed")
	if e != nil {
		return e
	}
	defer log.Close()
	cmd.Stdin = f
	cmd.Stderr = log
	stream, e := cmd.StdoutPipe()
	if e != nil {
		return e
	}
	if e = cmd.Start(); e != nil {
		return e
	}
	scan := bufio.NewScanner(stream)
	var b example
	flush := func() {
		if len(b.points) > 0 {
			consume(b)
		}
	}
	for scan.Scan() {
		fields := strings.Fields(scan.Text())
		if len(fields) > 0 && fields[0] == "B" && len(fields) == 32 {
			flush()
			b = example{id: fields[1], site: s.site, band: fields[2], accepted: fields[3] == "1", valid: fields[4] == "1", rate: fields[6] == "1", bank: fields[7] == "1", mask: int(numberField(fields[31]))}
			for i := range b.x {
				b.x[i] = numberField(fields[i+8])
			}
			for i := range b.pred {
				b.pred[i] = numberField(fields[i+21])
			}
		} else if len(fields) == 1+5*len(arms) && fields[0] == "P" && b.id != "" && len(b.points) < 128 {
			var row [24]residual
			for i := range row {
				v := fields[1+i*5:]
				row[i] = residual{numberField(v[0]), numberField(v[1]), numberField(v[2]), numberField(v[3]), numberField(v[4])}
			}
			b.points = append(b.points, row)
		} else {
			stream.Close()
			cmd.Wait()
			return fmt.Errorf("invalid scorer line %d", len(fields))
		}
	}
	flush()
	if e = cmd.Wait(); e != nil {
		return e
	}
	return scan.Err()
}

func sigmoid(x float64) float64 { return 1 / (1 + math.Exp(-x)) }
func probabilities(w []vector, x vector) (p [5]float64) {
	var sum float64
	for j := range p {
		p[j] = math.Exp(max(-10, min(10, dot(w[j], x))))
		sum += p[j]
	}
	for j := range p {
		p[j] /= sum
	}
	return
}

// Batch gradients with one vote per aircraft, then per segment and point.
func (m *fit) train(data []example) {
	counts := map[string]int{}
	for _, b := range data {
		counts[b.id]++
	}
	m.w[22][0] = math.Log(25)
	for step := 0; step < 80; step++ {
		var g [28]vector
		for _, b := range data {
			var d [28]float64
			for i, y := range b.labels() {
				d[14+i] = sigmoid(dot(m.w[14+i], b.x)) - y
			}
			d[22] = -.9
			if math.Exp(dot(m.w[22], b.x)) >= b.maximum() {
				d[22]++
			}
			for j := 0; j < 4; j++ {
				d[j] = dot(m.w[j], b.x)
			}
			for _, p := range b.points {
				for j := 0; j < 4; j++ {
					d[j] -= (p[0].norm() - p[5+j].norm()) / float64(len(b.points))
				}
			}
			for _, offset := range []int{4, 9, 23} {
				alpha := probabilities(m.w[offset:], b.x)
				for _, p := range b.points {
					var x, y float64
					for i, k := range members {
						x += alpha[i] * p[k].a
						y += alpha[i] * p[k].b
					}
					scale := 100.
					if offset == 9 {
						scale = 10 * max(.01, math.Hypot(x, y))
					}
					for i, k := range members {
						d[offset+i] += alpha[i] * (x*(p[k].a-x) + y*(p[k].b-y)) / scale / float64(len(b.points))
					}
				}
			}
			for j, v := range d {
				for k, x := range b.x {
					if j >= 23 && k > 0 {
						continue
					}
					g[j][k] += x * v / float64(counts[b.id]*len(counts))
				}
			}
		}
		for j := range m.w {
			for k, v := range m.w[j] {
				penalty := .01
				if k == 0 {
					penalty = 0
				}
				lr := .5
				if j < 4 {
					lr = .12
				}
				if j >= 14 && j < 23 {
					lr = 1
				}
				if j == 22 {
					lr = .5 / math.Sqrt(float64(step+1))
				}
				m.w[j][k] -= lr * (max(-2, min(2, g[j][k])) + penalty*v)
			}
		}
	}
	best := math.Inf(1)
	for f := 1; f < 13; f++ {
		for _, t := range []float64{.1, .3, .6} {
			var loss [2][5]float64
			var n [2]int
			for _, b := range data {
				j := 0
				if b.x[f] > t {
					j = 1
				}
				n[j]++
				for _, p := range b.points {
					for i, k := range members {
						loss[j][i] += p[k].norm() / float64(len(b.points)*counts[b.id])
					}
				}
			}
			if min(n[0], n[1]) < 100 {
				continue
			}
			a, c := slices.Min(loss[0][:]), slices.Min(loss[1][:])
			if a+c < best {
				best = a + c
				m.split = f
				m.threshold = t
				m.leaf = [2]int{slices.Index(loss[0][:], a), slices.Index(loss[1][:], c)}
			}
		}
	}
}
