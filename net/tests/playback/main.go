// Stream private replay rows. Only retain counters, completed episodes and
// one previous position per track. Never persist positions or callsigns.
package main

import (
	"bufio"
	"fmt"
	"hash/fnv"
	"math"
	"os"
	"slices"
	"strconv"
	"strings"
)

type last struct {
	tick           int
	generation, id string
	x, y           float64
	holds          int
	unchecked      bool
}

func n(s string) int {
	v, e := strconv.Atoi(s)
	if e != nil {
		panic(e)
	}
	return v
}
func main() {
	if len(os.Args) > 1 {
		compare(os.Args[1:])
		return
	}
	var witness evidence
	pairedClock := os.Getenv("STARS_CLOCK_PAIR") != ""
	prev := map[string]last{}
	ids := map[uint64][2]int{}
	s := bufio.NewScanner(os.Stdin)
	pass := false
	for s.Scan() {
		f := strings.Fields(s.Text())
		if len(f) == 0 {
			continue
		}
		switch f[0] {
		case "state", "clock", "delay", "audit", "onset", "terminal", "deletion", "tick":
			fmt.Println(s.Text())
		case "PASS":
			pass = pass || strings.Contains(s.Text(), "continuityReplay")
		case "FAIL!":
			fmt.Fprintln(os.Stderr, s.Text())
		case "row":
			if len(f) != 15 && len(f) != 16 {
				panic("bad replay")
			}
			tick, num, gen, id := n(f[1]), f[2], f[3], f[4]
			if id == "-" || id == "000000" {
				id = num + "-" + gen
			}
			h := fnv.New64a()
			h.Write([]byte(id))
			key := h.Sum64()
			x, y := float64(n(f[5]))/1e7, float64(n(f[6]))/1e7
			if f[12] != "1" {
				continue
			}
			p := prev[num]
			unchecked := f[9] == "1" && (f[7] == "6" || f[7] == "0")
			a := ids[key]
			a[0]++
			held := 0
			if p.tick+1 == tick && p.generation == gen && p.id == id {
				if x == p.x && y == p.y {
					held = p.holds + 1
					if unchecked && p.unchecked && witness.moving(id, tick, n(f[11]), x, y) {
						fmt.Println("moving")
					}
					a[1]++
					fmt.Println("hold", strings.Join(f[7:11], " "))
					if len(f) == 16 && f[15] != "0" {
						fmt.Println("denied", f[15])
					}
				} else if pairedClock || p.holds > 0 {
					d := 111120 * math.Hypot((x-p.x)*math.Cos(y*math.Pi/180), y-p.y)
					if p.holds > 0 {
						fmt.Printf("resume %.1f %.2f\n", float64(p.holds)/2, d)
					}
					// Include discontinuities with no preceding stationary tick.
					if pairedClock && d > 410*0.5 {
						fmt.Printf("largeStep %.2f\n", d)
					}
				}
			}
			ids[key] = a
			prev[num] = last{tick, gen, id, x, y, held, unchecked}
		}
	}
	if s.Err() != nil || !pass {
		panic("incomplete replay")
	}
	var keys []uint64
	for k := range ids {
		keys = append(keys, k)
	}
	slices.Sort(keys)
	for _, k := range keys {
		a := ids[k]
		fmt.Println("aircraft", k, a[0], a[1])
	}
}
