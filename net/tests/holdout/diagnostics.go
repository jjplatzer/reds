package main

import (
	"bufio"
	"fmt"
	"io"
	"math"
	"slices"
	"strconv"
	"strings"
)

// Regress ADS-B minus TAIS displacement on ground velocity, with a
// separate spatial intercept for each axis and one shared time coefficient.
type registration struct{ n, x, y, u, v, dot, square, receipt float64 }

func (r *registration) add(x, y, u, v, receipt float64) {
	r.n++
	r.x += x
	r.y += y
	r.u += u
	r.v += v
	r.dot += x*u + y*v
	r.square += u*u + v*v
	r.receipt += receipt
}
func (r registration) lag() float64 {
	return (r.dot - (r.x*r.u+r.y*r.v)/r.n) / (r.square - (r.u*r.u+r.v*r.v)/r.n)
}

type availability [9]int

func (a *availability) add(mask int) {
	a[0]++
	for i := range 8 {
		a[i+1] += mask >> i & 1
	}
}

func diagnostics(in io.Reader) error {
	counts := map[string]availability{}
	reg := map[string]registration{}
	aircraft := map[string]int{}
	var intervals []float64
	var stale, fine int
	add := func(key string, m int) { a := counts[key]; a.add(m); counts[key] = a }
	s := bufio.NewScanner(in)
	for s.Scan() {
		f := strings.Fields(s.Text())
		if len(f) == 0 {
			continue
		}
		var bad error
		num := func(i int) float64 {
			v, e := strconv.ParseFloat(f[i], 64)
			if e != nil {
				bad = e
			}
			return v
		}
		switch f[0] {
		case "segment":
			if len(f) != 3 {
				return fmt.Errorf("invalid segment")
			}
			add("segments", int(num(2)))
		case "row":
			if len(f) != 16 {
				return fmt.Errorf("invalid row")
			}
			mask := 0
			for i := range 8 {
				mask |= int(num(8+i)) << i
			}
			add("source/"+f[2], mask)
			if f[2] != "adsb_icao" && f[2] != "adsr_icao" {
				continue
			}
			if f[5] != "0" {
				stale++
				continue
			}
			aircraft[f[1]] |= mask
			for _, key := range []string{"clean", "phase/" + f[3], "category/" + f[4]} {
				add(key, mask)
			}
			if dt := num(6); dt > 0 {
				intervals = append(intervals, dt)
			}
			if int(math.Round(num(7)*1000))%10 != 0 {
				fine++
			}
		case "align":
			if len(f) != 11 {
				return fmt.Errorf("invalid match")
			}
			for _, key := range []string{"all", f[2], f[3], "minute/" + f[4], "aircraft/" + f[1]} {
				r := reg[key]
				r.add(num(5), num(6), num(7), num(8), num(10))
				reg[key] = r
			}
		}
		if bad != nil {
			return bad
		}
	}
	if e := s.Err(); e != nil {
		return e
	}
	for _, mask := range aircraft {
		add("aircraft", mask)
	}
	slices.Sort(intervals)
	if n := len(intervals); n > 0 {
		fmt.Println("median p95 stale subcentisecond", intervals[n/2], intervals[n*95/100], stale, fine)
	}
	fmt.Println("group count position speed track rate roll nacp nacv vertical")
	for _, k := range sortedKeys(counts) {
		fmt.Println(k, counts[k])
	}
	fmt.Println("registration n seconds east north receipt")
	for _, k := range sortedKeys(reg) {
		r := reg[k]
		lag := r.lag()
		if r.n >= 10 {
			fmt.Printf("%s %.0f %.4f %.2f %.2f %.3f\n", k, r.n, lag, (r.x-lag*r.u)/r.n, (r.y-lag*r.v)/r.n, r.receipt/r.n)
		}
	}
	return nil
}
func sortedKeys[T any](m map[string]T) []string {
	var keys []string
	for k := range m {
		keys = append(keys, k)
	}
	slices.Sort(keys)
	return keys
}
