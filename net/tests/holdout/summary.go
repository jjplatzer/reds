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

func gap(ms int) string {
	switch {
	case ms <= 8000:
		return "gap 0-8s"
	case ms <= 12000:
		return "gap 8-12s"
	case ms <= 20000:
		return "gap 12-20s"
	default:
		return "gap 20-30s"
	}
}

type cluster struct {
	sum float64
	n   int
}
type errors [6]float64

func summary(r io.Reader) error {
	groups := map[string][]errors{}
	var order []string
	var aircraft []cluster
	previous := ""
	scan := bufio.NewScanner(r)
	for scan.Scan() {
		f := strings.Fields(scan.Text())
		if len(f) != 13 {
			return fmt.Errorf("invalid scorer row")
		}
		var e errors
		for i := range e {
			v, err := strconv.ParseFloat(f[7+i], 64)
			if err != nil {
				return err
			}
			e[i] = v
		}
		// Input cases are ordered by aircraft, so clusters are contiguous.
		if f[0] != previous {
			aircraft = append(aircraft, cluster{})
			previous = f[0]
		}
		c := &aircraft[len(aircraft)-1]
		c.sum += e[1] - e[3]
		c.n++
		names := []string{"overall"}
		if f[6] == "1" {
			ms, err := strconv.Atoi(f[2])
			if err != nil {
				return err
			}
			n, err := strconv.Atoi(f[3])
			if err != nil {
				return err
			}
			density := f[3]
			if n >= 3 {
				density = "3+"
			}
			names = append(names, "common", f[1], f[5], f[4], gap(ms), "interiors "+density)
		}
		for _, name := range names {
			if _, ok := groups[name]; !ok {
				order = append(order, name)
			}
			groups[name] = append(groups[name], e)
		}
	}
	if err := scan.Err(); err != nil {
		return err
	}
	if len(aircraft) == 0 {
		return fmt.Errorf("no scored cases")
	}
	fmt.Println("support,method,n,MAE,RMSE,median,P95,P99,max")
	for _, name := range order {
		rows := groups[name]
		n := len(rows)
		v := make([]float64, n)
		for j, method := range []string{"linear", "baseline", "25%", "50%", "75%", "100%"} {
			var sum, squares float64
			for i, row := range rows {
				x := row[j]
				v[i] = x
				sum += x
				squares += x * x
			}
			slices.Sort(v)
			fmt.Printf("%s,%s,%d", name, method, n)
			for _, x := range []float64{sum / float64(n), math.Sqrt(squares / float64(n)), (v[(n-1)/2] + v[n/2]) / 2, v[(95*n-1)/100], v[(99*n-1)/100], v[n-1]} {
				s := strings.TrimRight(fmt.Sprintf("%.3f", x), "0")
				if strings.HasSuffix(s, ".") {
					s += "0"
				}
				fmt.Print(",", s)
			}
			fmt.Println()
		}
	}
	next := bootstrapRandom()
	var draws [2000]float64
	for i := range draws {
		var sample cluster
		for range aircraft {
			c := aircraft[int(next()*float64(len(aircraft)))]
			sample.sum += c.sum
			sample.n += c.n
		}
		draws[i] = sample.sum / float64(sample.n)
	}
	slices.Sort(draws[:])
	fmt.Println("50% paired MAE improvement, aircraft bootstrap 95% interval (m)", draws[49], draws[1949])
	return nil
}

// Preserve the experiment's random.Random(23).choices sequence. MT19937
// uses a single seed word with init_by_array and two draws per 53-bit float.
func bootstrapRandom() func() float64 {
	var state [624]uint32
	state[0] = 19650218
	for i := 1; i < len(state); i++ {
		x := state[i-1]
		state[i] = 1812433253*(x^(x>>30)) + uint32(i)
	}
	i := 1
	for k := 0; k < 1247; k++ {
		x := state[i-1]
		x ^= x >> 30
		if k < 624 {
			state[i] = (state[i] ^ (x * 1664525)) + 23
		} else {
			state[i] = (state[i] ^ (x * 1566083941)) - uint32(i)
		}
		i++
		if i == 624 {
			state[0] = state[623]
			i = 1
		}
	}
	state[0] = 1 << 31
	i = 0
	word := func() uint32 {
		x := (state[i] & 0x80000000) | (state[(i+1)%624] & 0x7fffffff)
		y := state[(i+397)%624] ^ (x >> 1)
		if x&1 != 0 {
			y ^= 0x9908b0df
		}
		state[i] = y
		i = (i + 1) % 624
		y ^= y >> 11
		y ^= (y << 7) & 0x9d2c5680
		y ^= (y << 15) & 0xefc60000
		return y ^ (y >> 18)
	}
	return func() float64 {
		hi := uint64(word() >> 5)
		lo := uint64(word() >> 6)
		return float64(hi<<26|lo) / (1 << 53)
	}
}
