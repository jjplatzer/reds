package main

import (
	"bufio"
	"fmt"
	"io"
	"math"
	"os"
	"os/exec"
	"slices"
	"strconv"
	"strings"
)

var models = []string{"base", "production", "polyline", "CV", "CVv", "CA", "CAv", "residual", "cubic", "shifted", "shiftedCAv", "shiftedPolyline"}

func blocks(rows []report, tune bool, w io.Writer) error {
	const split = 1795449800_000000
	type block struct {
		id   string
		band int
		g    []report
	}
	var jobs []block
	for _, g := range generations(rows, true) {
		if len(g) < 3 {
			continue
		}
		id := address(g[0].address, g[0].address)
		if selected != nil && !selected[id] {
			continue
		}
		v, err := strconv.ParseUint(id, 16, 24)
		if err != nil || (v%3 == 0) != tune {
			continue
		}
		for i := 0; i+2 < len(g); i += 4 {
			if !tune && g[i].stamp < split {
				continue
			}
			// One contiguous omission per band and start, nearest the band midpoint.
			for k, lo := range []int64{5, 10, 20, 30, 60} {
				hi := []int64{10, 20, 30, 60, 120}[k]
				best := 0
				distance := int64(121000)
				for j := i + 2; j < len(g) && j < i+128; j++ {
					dt := g[j].ms() - g[i].ms()
					if dt > hi*1000 || tune && g[j].stamp >= split {
						break
					}
					if dt < lo*1000 || dt == hi*1000 && hi != 120 {
						continue
					}
					d := dt - (lo+hi)*500
					if d < 0 {
						d = -d
					}
					if d < distance {
						best = j
						distance = d
					}
				}
				if best > 0 {
					jobs = append(jobs, block{id, int(lo), g[i : best+1]})
				}
			}
		}
	}
	for _, g := range observed {
		id := address(g[0].address, g[0].address)
		if selected[id] {
			jobs = append(jobs, block{id, 0, g})
		}
	}
	slices.SortStableFunc(jobs, func(a, b block) int { return strings.Compare(a.id, b.id) })
	var prevID string
	for _, job := range jobs {
		g := job.g
		if selected != nil && job.band != 0 {
			mask := 0
			for _, p := range fields[job.id] {
				if p.ms > g[0].ms() && p.ms < g[len(g)-1].ms() {
					mask |= p.mask
				}
			}
			fmt.Fprintln(os.Stderr, "segment", job.band, mask)
		}
		if phaseData != nil && prevID != job.id {
			prevID = job.id
			fmt.Fprintln(w, "metadata", len(phaseData[job.id]))
			for _, line := range phaseData[job.id] {
				fmt.Fprintln(w, line)
			}
		}
		fmt.Fprintln(w, job.id, job.band, g[len(g)-1].receipt/1000, len(g))
		for _, r := range g {
			fmt.Fprintln(w, r.anchor())
		}
	}
	return nil
}

type metrics struct {
	distances                              []float64
	squares, along, cross, velocity, rough float64
	velocities, blocks, used               int
	pairs                                  []cluster
	byID                                   map[string]int
}

func (m *metrics) add(id string, first bool, v []float64, ref float64) {
	if first {
		m.blocks++
		m.used += int(v[0])
	}
	m.distances = append(m.distances, v[1])
	m.squares += v[1] * v[1]
	m.along += v[2]
	m.cross += v[3]
	if v[4] >= 0 {
		m.velocity += v[4]
		m.velocities++
	}
	m.rough += v[5] * v[5]
	if m.byID == nil {
		m.byID = map[string]int{}
	}
	i, exists := m.byID[id]
	if !exists {
		i = len(m.pairs)
		m.byID[id] = i
		m.pairs = append(m.pairs, cluster{})
	}
	c := &m.pairs[i]
	c.n++
	c.sum += ref - v[1]
}

func (m *metrics) print(key string) {
	next := bootstrapRandom()
	var draws [1000]float64
	var total, delta float64
	for _, c := range m.pairs {
		delta += c.sum
	}
	for i := range draws {
		var s cluster
		for range m.pairs {
			c := m.pairs[int(next()*float64(len(m.pairs)))]
			s.sum += c.sum
			s.n += c.n
		}
		draws[i] = s.sum / float64(s.n)
	}
	slices.Sort(draws[:])
	slices.Sort(m.distances)
	for _, x := range m.distances {
		total += x
	}
	n := len(m.distances)
	d := float64(n)
	fmt.Printf("%s,%d,%d,%d,%d,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f\n", key, m.blocks, m.used, n, len(m.pairs), total/d, math.Sqrt(m.squares/d), (m.distances[(n-1)/2]+m.distances[n/2])/2, m.distances[(95*n-1)/100], m.distances[(99*n-1)/100], m.along/d, m.cross/d, m.velocity/float64(m.velocities), math.Sqrt(m.rough/d), delta/d, draws[24], draws[974])
}
func aggregate(in io.Reader) error {
	groups := map[string]*metrics{}
	var order []string
	scanner := bufio.NewScanner(in)
	for scanner.Scan() {
		f := strings.Fields(scanner.Text())
		if len(f) != 5+6*len(models) {
			return fmt.Errorf("invalid output")
		}
		values := make([]float64, 6*len(models))
		for i, s := range f[5:] {
			v, err := strconv.ParseFloat(s, 64)
			if err != nil {
				return err
			}
			values[i] = v
		}
		supports := []string{"all"}
		if f[3] == "1" {
			supports = append(supports, "common")
		}
		for _, support := range supports {
			for _, motion := range []string{"any", f[2]} {
				for i, name := range models {
					key := strings.Join([]string{support, f[1], motion, name}, ",")
					if groups[key] == nil {
						groups[key] = &metrics{}
						order = append(order, key)
					}
					ref := values[7]
					if support == "common" {
						ref = values[13]
					}
					groups[key].add(f[0], f[4] == "1", values[i*6:], ref)
				}
			}
		}
	}
	if scanner.Err() != nil {
		return scanner.Err()
	}
	if len(groups) == 0 {
		return fmt.Errorf("no scored gaps")
	}
	fmt.Println("support,lower_seconds,motion,model,blocks,used,points,aircraft,mae,rmse,median,p95,p99,along,cross,velocity,roughness,gain,low,high")
	for _, key := range order {
		groups[key].print(key)
	}
	return nil
}
func gaps(rows []report, dir, split, q string) error {
	if value, err := strconv.ParseFloat(q, 64); err != nil || value < 0 || math.IsNaN(value) || math.IsInf(value, 0) {
		return fmt.Errorf("invalid noise setting")
	}
	if split != "tune" && split != "eval" {
		return fmt.Errorf("expected tune or eval")
	}
	input, err := os.CreateTemp("", "gaps-")
	if err != nil {
		return err
	}
	defer os.Remove(input.Name())
	defer input.Close()
	w := bufio.NewWriter(input)
	if err = blocks(rows, split == "tune", w); err != nil {
		return err
	}
	if err = w.Flush(); err != nil {
		return err
	}
	if _, err = input.Seek(0, 0); err != nil {
		return err
	}
	scorer := os.Args[2]
	if selected != nil {
		scorer = os.Getenv("SCORER")
	}
	cmd := exec.Command(scorer, dir, q, strconv.FormatInt(start/1000, 10))
	cmd.Stdin = input
	cmd.Stderr = os.Stderr
	out, err := cmd.StdoutPipe()
	if err != nil {
		return err
	}
	if err = cmd.Start(); err != nil {
		return err
	}
	if selected != nil {
		raw, e := os.CreateTemp(os.Args[1], "scores")
		if e != nil {
			out.Close()
			cmd.Wait()
			return e
		}
		defer raw.Close()
		defer os.Remove(raw.Name())
		if err = aggregate(io.TeeReader(out, raw)); err != nil {
			out.Close()
			cmd.Wait()
			return err
		}
		if err = cmd.Wait(); err != nil {
			return err
		}
		return os.Rename(raw.Name(), os.Args[1]+"/scores")
	}
	if err = aggregate(out); err != nil {
		out.Close()
		cmd.Wait()
		return err
	}
	err = cmd.Wait()
	fmt.Fprintln(os.Stderr, "scorer CPU", cmd.ProcessState.UserTime()+cmd.ProcessState.SystemTime())
	return err
}
