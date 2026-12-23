package main

import (
	"bufio"
	"compress/gzip"
	"fmt"
	"math/rand"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
)

type series []float64

func (values series) summary() string {
	if len(values) == 0 {
		return "NA"
	}
	slices.Sort(values)
	var total float64
	for _, v := range values {
		total += v
	}
	q := func(percent int) float64 { return values[(percent*len(values)-1)/100] }
	return fmt.Sprintf("%d:%.2f/%.2f/%.2f/%.2f", len(values), total/float64(len(values)), q(50), q(95), q(99))
}

type result struct {
	count, held int
	ids         map[string][2]int
	causes      map[string]int
	series      map[string]series
}

func (r *result) load(file string) {
	stream, e := os.Open(file)
	if e != nil {
		panic(e)
	}
	defer stream.Close()
	z, e := gzip.NewReader(stream)
	if e != nil {
		panic(e)
	}
	defer z.Close()
	scan := bufio.NewScanner(z)
	add := func(key string, value float64) { r.series[key] = append(r.series[key], value) }
	for scan.Scan() {
		f := strings.Fields(scan.Text())
		v := func(i int) float64 {
			x, e := strconv.ParseFloat(f[i], 64)
			if e != nil {
				panic(e)
			}
			return x
		}
		switch f[0] {
		case "state":
			if len(f) == 8 {
				r.causes["advanced"] += n(f[6])
				r.causes["positionDiff"] += n(f[7])
			}
			for i, key := range []string{"shared", "recordedOnly", "trialOnly", "pendingDiff", "ownerDiff"} {
				r.causes[key] += n(f[i+1])
			}
		case "clock":
			add("clockAdvance", v(1))
			if f[2] == "1" {
				r.causes["watermark"]++
			}
			if v(5) >= 0 {
				add("clockAge", v(5))
			}
			eventTiming := func(event string, flag string) {
				if flag == "1" {
					add("clock"+event+"Advance", v(1))
					if v(5) >= 0 {
						add("clock"+event+"Age", v(5))
					}
				}
			}
			eventTiming("Drop", f[3])
			eventTiming("Pending", f[4])
			eventTiming("New", f[6])
		case "aircraft":
			key := filepath.Base(filepath.Dir(file))[3:] + "/" + f[1]
			a := r.ids[key]
			a[0] += n(f[2])
			a[1] += n(f[3])
			r.ids[key] = a
			r.count += n(f[2])
			r.held += n(f[3])
		case "delay", "onset", "largeStep":
			add(f[0], v(1))
		case "denied":
			r.causes["denied"+f[1]]++
		case "hold":
			r.causes["method"+f[1]]++
			r.causes["reject"+f[2]]++
			r.causes["trace"+f[3]]++
			r.causes["barrier"+f[4]]++
		case "resume":
			add("duration", v(1))
			add("jump", v(2))
		case "tick":
			add("wall", v(2)/1e6)
			add("cpu", v(3)*1000)
			add("active", v(4))
		case "terminal":
			if f[2] == "1" {
				add("arrival", (v(7)-v(3))/1000)
				add("airport-"+f[1], (v(7)-v(3))/1000)
				add("dropLag", (v(7)-v(6))/1000)
				if v(4) > 0 {
					add("coast", (v(4)-v(3))/1000)
				}
				if v(5) > 0 {
					add("freeze", (v(5)-v(3))/1000)
				}
			}
		case "deletion":
			add("delete", v(1)/1000)
		}
	}
	if scan.Err() != nil {
		panic(scan.Err())
	}
}

// Resample whole aircraft-days, pairing the same cluster between arms.
// Compare fractions as visibility time can differ between clocks.
func paired(a, b result) string {
	var keys []string
	for k := range a.ids {
		if b.ids[k][0] > 0 {
			keys = append(keys, k)
		}
	}
	slices.Sort(keys)
	if len(keys) == 0 {
		return "NA"
	}
	rng := rand.New(rand.NewSource(232))
	var draws series
	for i := 0; i < 1000; i++ {
		var an, ah, bn, bh int
		for range keys {
			k := keys[rng.Intn(len(keys))]
			x, y := a.ids[k], b.ids[k]
			an += x[0]
			ah += x[1]
			bn += y[0]
			bh += y[1]
		}
		draws = append(draws, 100*(float64(ah)/float64(an)-float64(bh)/float64(bn)))
	}
	slices.Sort(draws)
	return fmt.Sprintf("%d %.3f [%.3f,%.3f]", len(keys), draws[499], draws[24], draws[974])
}
func compare(dirs []string) {
	var base result
	modes := os.Getenv("STARS_COMPARE")
	if modes == "" {
		modes = "recorded ready minus5 plus5 mrt combined reuse prepared"
	}
	for i, mode := range strings.Fields(modes) {
		if mode == "reuse" || mode == "prepared" {
			if _, err := os.Stat(filepath.Join(dirs[0], mode+".summary.gz")); os.IsNotExist(err) {
				continue
			}
		}
		r := result{ids: map[string][2]int{}, causes: map[string]int{}, series: map[string]series{}}
		for _, d := range dirs {
			r.load(filepath.Join(d, mode+".summary.gz"))
		}
		if i == 0 {
			base = r
		}
		fmt.Println(mode, r.count, r.held, paired(base, r), r.causes)
		var keys []string
		for k := range r.series {
			keys = append(keys, k)
		}
		slices.Sort(keys)
		for _, k := range keys {
			if strings.HasPrefix(k, "clock") || k == "largeStep" || k == "delay" || k == "onset" || mode == "recorded" || k == "jump" || k == "duration" || k == "cpu" || k == "wall" {
				fmt.Println(mode, k, r.series[k].summary())
			}
		}
	}
}
