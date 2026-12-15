// Command holdout samples archived surveillance and scores offline trajectory models.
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

func (r report) eligible() bool { return !r.frozen && !strings.HasPrefix(r.status, "coast") }
func (r report) ms() int64      { return int64(math.RoundToEven(float64(r.stamp) / 1e6 * 1000)) }
func (r report) anchor() string {
	velocity := 0
	if r.velocity {
		velocity = 1
	}
	return fmt.Sprint(r.ms(), " ", r.lon, " ", r.lat, " ", velocity, " ", r.vx, " ", r.vy)
}

func heading(a, b report) (float64, bool) {
	const rad = math.Pi / 180
	x, y := a.lat*rad, b.lat*rad
	dl := (b.lon - a.lon) * rad
	s, t := math.Sin((y-x)/2), math.Sin(dl/2)
	distance := 2 * 6371000 * math.Asin(math.Sqrt(min(1, s*s+math.Cos(x)*math.Cos(y)*t*t)))
	return math.Atan2(dl*math.Cos((x+y)/2), y-x), distance >= 30 && a.eligible() && b.eligible() && b.stamp-a.stamp <= 15e6
}

// Only the observations outside the withheld interval may classify a turn.
func turn(g []report, i int) string {
	if i < 2 || i+2 >= len(g) {
		return "unknown"
	}
	a, x := heading(g[i-2], g[i-1])
	b, y := heading(g[i+1], g[i+2])
	if !x || !y {
		return "unknown"
	}
	change := math.Abs(math.Remainder(b-a, 2*math.Pi)) * 180 / math.Pi
	if change < 5 {
		return "straight"
	}
	if change < 15 {
		return "moderate_turn"
	}
	return "turning"
}

func address(a, b string) string {
	v, err := strconv.ParseUint(strings.TrimPrefix(strings.ToLower(a), "0x"), 16, 24)
	if a != b || err != nil || v == 0 || v == 0xffffff {
		return "invalid"
	}
	return fmt.Sprintf("%06x", v)
}

func cases(rows []report, w io.Writer) error {
	type sample struct {
		key   string
		stamp int64
		line  string
	}
	var all []sample
	for _, g := range reconstruct(rows) {
		for i := 1; i+1 < len(g); i++ {
			a, m, b := g[i-1], g[i], g[i+1]
			if !a.eligible() || !m.eligible() || !b.eligible() || b.stamp-a.stamp > 30e6 {
				continue
			}
			key := address(a.address, b.address) + " " + turn(g, i)
			line := fmt.Sprintf("%s %s %d %v %v %s", key, a.anchor(), m.ms(), m.lon, m.lat, b.anchor())
			all = append(all, sample{key, a.ms(), line})
		}
	}
	slices.SortStableFunc(all, func(a, b sample) int {
		if a.key != b.key {
			return strings.Compare(a.key, b.key)
		}
		return int(a.stamp - b.stamp)
	})
	for _, s := range all {
		if _, err := fmt.Fprintln(w, s.line); err != nil {
			return err
		}
	}
	return nil
}

func run() error {
	if len(os.Args) == 4 && os.Args[1] == "accept" {
		return accept(os.Args[2], os.Args[3])
	}
	if len(os.Args) == 3 && os.Args[1] == "calibrate" {
		return calibrate(os.Args[2])
	}
	if len(os.Args) == 3 && os.Args[1] == "outages" {
		return outages(os.Args[2])
	}
	if len(os.Args) == 3 && os.Args[1] == "freeze" {
		return freeze(os.Args[2])
	}
	if len(os.Args) == 2 && os.Args[1] == "diagnostics" {
		return diagnostics(os.Stdin)
	}
	if len(os.Args) == 2 && os.Args[1] == "pool" {
		return aggregate(os.Stdin)
	}
	if len(os.Args) == 5 && (os.Args[2] == "phase" || os.Args[2] == "inventory" || os.Args[2] == "population" || os.Args[2] == "prepare" || os.Args[2] == "study") {
		return study(os.Args[1], os.Args[2], os.Args[3], os.Args[4])
	}
	if len(os.Args) != 3 && len(os.Args) != 5 {
		return fmt.Errorf("usage: holdout EXPERIMENT audit|SCORER [tune|eval Q]")
	}
	root := os.Args[1]
	dir, err := cache(root)
	if err != nil {
		return err
	}
	if os.Args[2] == "audit" {
		return audit(dir)
	}
	rows, err := reports(root)
	if err != nil {
		return err
	}
	if len(os.Args) == 5 {
		return gaps(rows, dir, os.Args[3], os.Args[4])
	}
	input, err := os.CreateTemp("", "holdout-*")
	if err != nil {
		return err
	}
	defer os.Remove(input.Name())
	defer input.Close()
	w := bufio.NewWriter(input)
	if err = cases(rows, w); err != nil {
		return err
	}
	if err = w.Flush(); err != nil {
		return err
	}
	if _, err = input.Seek(0, 0); err != nil {
		return err
	}
	c := exec.Command(os.Args[2], dir)
	c.Stdin = input
	c.Stderr = os.Stderr
	out, err := c.StdoutPipe()
	if err != nil {
		return err
	}
	if err = c.Start(); err != nil {
		return err
	}
	if err = summary(out); err != nil {
		out.Close()
		c.Wait()
		return err
	}
	return c.Wait()
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
