package main

import (
	"compress/gzip"
	"encoding/json"
	"io"
	"math"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"
)

// Only compare repeated raw/clamped locations to observations which neither
// epoch requested. Never let this diagnostic feed a reconstruction.
type position struct {
	t    int64
	x, y float64
	ok   bool
}
type evidence struct {
	cache map[string][]position
	start int64
}

func distance(x, y, lon, lat float64) float64 {
	return 111120 * math.Hypot((lon-x)*math.Cos(y*math.Pi/180), lat-y)
}
func observations(id string, epoch int64) []position {
	if len(id) != 6 {
		return nil
	}
	if _, e := strconv.ParseUint(id, 16, 24); e != nil {
		return nil
	}
	f, e := os.Open(filepath.Join(os.Getenv("STARS_CONTINUITY_TRACES"), strings.ToLower(id)+".json.gz"))
	if e != nil {
		return nil
	}
	defer f.Close()
	gz, e := gzip.NewReader(f)
	if e != nil {
		return nil
	}
	defer gz.Close()
	var doc struct {
		Timestamp float64
		Trace     [][]any
	}
	if json.NewDecoder(io.LimitReader(gz, 64<<20)).Decode(&doc) != nil {
		return nil
	}
	var points []position
	for _, row := range doc.Trace {
		if len(row) < 10 {
			return nil
		}
		sec, valid := row[0].(float64)
		if !valid {
			return nil
		}
		t := int64(math.Round((doc.Timestamp + sec) * 1000))
		if t < epoch-60000 || t > epoch+320000 {
			continue
		}
		x, xok := row[2].(float64)
		y, yok := row[1].(float64)
		flags, known := row[6].(float64)
		if len(points) > 0 && t <= points[len(points)-1].t {
			return nil
		}
		points = append(points, position{t, x, y, xok && yok && known && int(flags)&3 == 0 && row[9] == "adsb_icao" && row[3] != "ground"})
	}
	return points
}
func (e *evidence) moving(id string, tick, mrt int, x, y float64) bool {
	if e.cache == nil {
		start, err := time.Parse(time.RFC3339, os.Getenv("STARS_FUSION_TEST_AT"))
		if err != nil {
			return false
		}
		e.start = start.UnixMilli()
		e.cache = map[string][]position{}
	}
	pts, ok := e.cache[id]
	if !ok {
		pts = observations(id, e.start)
		e.cache[id] = pts
	}
	t := e.start + int64(tick)*500
	if t <= int64(mrt) || t-int64(mrt) > 30000 {
		return false
	}
	i, _ := slices.BinarySearchFunc(pts, int64(mrt), func(p position, t int64) int { return int(p.t - t) })
	if i == 0 {
		return false
	}
	for ; i < len(pts); i++ {
		a, b := pts[i-1], pts[i]
		dt := float64(b.t - a.t)
		if !a.ok || !b.ok || dt > 10000 {
			return false
		}
		speed := distance(a.x, a.y, b.x, b.y) * 1000 / dt
		if speed < 30 || speed > 410 {
			return false
		}
		if a.t < int64(mrt) {
			u := float64(int64(mrt)-a.t) / dt
			if distance(x, y, a.x+u*(b.x-a.x), a.y+u*(b.y-a.y)) > 100 {
				return false
			}
		}
		if b.t >= t {
			return distance(x, y, b.x, b.y) > 150
		}
	}
	return false
}
