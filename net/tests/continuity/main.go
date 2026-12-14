// Aggregate private stars_continuity outputs. Earlier files reserve their
// aircraft for exclusion from later cohorts when -disjoint is requested.
package main

import (
	"bufio"
	"flag"
	"fmt"
	"math"
	"os"
	"slices"
	"strconv"
	"strings"
)

type band struct {
	n, base, wide                          int
	seconds, clamp, saved                  float64
	ids                                    map[string]bool
	errors                                 []float64
	sum, squared, velocity, heading, rough float64
	nv, nh                                 int
}

func number(s string) float64 {
	v, e := strconv.ParseFloat(s, 64)
	if e != nil || math.IsNaN(v) || math.IsInf(v, 0) {
		panic("bad metric")
	}
	return v
}
func analyze(files []string, seen map[string]bool) {
	limits := []int{60, 90, 120, 180, 300, 600}
	var bins [6]band
	ids := map[string]bool{}
	for _, name := range files {
		file, e := os.Open(name)
		if e != nil {
			panic(e)
		}
		s := bufio.NewScanner(file)
		for s.Scan() {
			f := strings.Fields(s.Text())
			if len(f) == 0 || f[0] != "gap" && f[0] != "point" {
				continue
			}
			if len(f) < 8 {
				panic("short row")
			}
			id := f[2]
			if seen[id] {
				continue
			}
			if f[0] == "gap" && f[5] == "0" {
				continue
			}
			ids[id] = true
			i, _ := slices.BinarySearch(limits, int(math.Ceil(number(f[3])/1000)))
			b := &bins[i]
			if f[0] == "gap" {
				if len(f) != 13 {
					panic("bad gap")
				}
				b.n++
				if f[6] == "0" {
					b.clamp += number(f[9]) / 1000
				}
				if f[7] == "1" {
					b.base++
				}
				if f[8] == "1" {
					b.wide++
					b.seconds += number(f[4]) / 1000
					if b.ids == nil {
						b.ids = map[string]bool{}
					}
					b.ids[id] = true
					if f[6] == "0" {
						b.saved += number(f[9]) / 1000
					}
				}
				continue
			}
			x, v, r, h := number(f[4]), number(f[5]), number(f[6]), number(f[7])
			b.errors = append(b.errors, x)
			b.sum += x
			b.squared += x * x
			b.rough += r * r
			if v >= 0 {
				b.velocity += v
				b.nv++
			}
			if h >= 0 {
				b.heading += h
				b.nh++
			}
		}
		if e := s.Err(); e != nil {
			panic(e)
		}
		file.Close()
	}
	for id := range ids {
		seen[id] = true
	}
	fmt.Println("upper_s gaps cap128 cap1024 aircraft seconds clamp saved points mae rmse p95 p99 velocity heading roughness")
	for i, b := range bins {
		fmt.Printf("%d %d %d %d %d %.1f %.1f %.1f", limits[i], b.n, b.base, b.wide, len(b.ids), b.seconds, b.clamp, b.saved)
		n := len(b.errors)
		if n > 0 {
			slices.Sort(b.errors)
			d := float64(n)
			fmt.Printf(" %d %.2f %.2f %.2f %.2f %.2f %.2f %.2f", n, b.sum/d, math.Sqrt(b.squared/d), b.errors[(95*n-1)/100], b.errors[(99*n-1)/100], b.velocity/float64(b.nv), b.heading/float64(b.nh), math.Sqrt(b.rough/d))
		}
		fmt.Println()
	}
}
func main() {
	separate := flag.Bool("disjoint", false, "exclude aircraft seen in preceding files")
	flag.Parse()
	seen := map[string]bool{}
	if *separate {
		for _, file := range flag.Args() {
			analyze([]string{file}, seen)
		}
	} else {
		analyze(flag.Args(), seen)
	}
}
