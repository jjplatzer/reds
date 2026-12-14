package main

import (
	"compress/gzip"
	"encoding/json"
	"fmt"
	"math"
	"os"
	"path/filepath"
)

var observed [][]report

type presence struct {
	ms   int64
	mask int
}

var fields = map[string][]presence{}

// Keep raw recording diagnostics distinct from the lifecycle-filtered sample.
func profile(rows []report, dir string) error {
	drops, newTracks, late, silences := 0, 0, 0, 0
	var prev int64
	for _, r := range rows {
		if r.status == "drop" {
			drops++
		}
		if r.newTrack {
			newTracks++
		}
		if r.receipt-r.stamp > 15e6 {
			late++
		}
		if prev != 0 && r.receipt-prev > 10e6 {
			silences++
		}
		prev = r.receipt
	}
	fmt.Fprintln(os.Stderr, "events drop new late silence", drops, newTracks, late, silences)
	groups := generations(rows, true)
	for _, id := range sortedKeys(selected) {
		var reports []report
		for _, g := range groups {
			if len(g) > 0 && address(g[0].address, g[0].address) == id {
				reports = append(reports, g...)
			}
		}
		if e := diagnose(filepath.Join(dir, id+".json.gz"), id, reports); e != nil && !os.IsNotExist(e) {
			return e
		}
	}
	return nil
}

func diagnose(path, id string, reports []report) error {
	f, e := os.Open(path)
	if e != nil {
		return e
	}
	defer f.Close()
	gz, e := gzip.NewReader(f)
	if e != nil {
		return e
	}
	defer gz.Close()
	var doc struct {
		Timestamp float64
		Trace     [][]any
	}
	if e = json.NewDecoder(gz).Decode(&doc); e != nil {
		return e
	}
	var last, x, y float64
	var source string
	for _, p := range doc.Trace {
		if len(p) < 10 {
			last = 0
			continue
		}
		offset, ok := p[0].(float64)
		if !ok {
			last = 0
			continue
		}
		t := doc.Timestamp + offset
		if t < float64(start)/1e6 || t >= float64(start+window)/1e6 {
			continue
		}
		src, _ := p[9].(string)
		bits, _ := p[6].(float64)
		state, _ := p[8].(map[string]any)
		category, _ := state["category"].(string)
		if category == "" {
			category = "unknown"
		}
		phase := "unknown"
		if v, ok := p[7].(float64); ok {
			phase = "level"
			if v > 300 {
				phase = "climb"
			} else if v < -300 {
				phase = "descent"
			}
		}
		lat, a := p[1].(float64)
		lon, b := p[2].(float64)
		dt := t - last
		if last == 0 {
			dt = 0
		}
		fmt.Fprintf(os.Stderr, "row %s %s %s %s %d %.3f %.3f", id, src, phase, category, int(bits)&1, dt, offset)
		mask := 0
		for j, z := range []any{a && b, p[4], p[5], state["track_rate"], state["roll"], state["nac_p"], state["nac_v"], p[7]} {
			_, valid := z.(float64)
			if valid || z == true {
				mask |= 1 << j
				fmt.Fprint(os.Stderr, " 1")
			} else {
				fmt.Fprint(os.Stderr, " 0")
			}
		}
		fmt.Fprintln(os.Stderr)
		if !a || !b || int(bits)&1 != 0 || (src != "adsb_icao" && src != "adsr_icao") {
			last = 0
			continue
		}
		// Evaluate raw registration before either endpoint is corrected.
		if phaseData != nil {
			extra(id, t, state, phase)
		}
		fields[id] = append(fields[id], presence{int64(math.Round(t * 1000)), mask})
		if dt > 0 && dt <= 5 && src == source && int(bits)&2 == 0 {
			for _, r := range reports {
				u := (float64(r.stamp)/1e6 - last) / dt
				if u <= 0 || u > 1 || !r.velocity {
					continue
				}
				dx := (x + (lon-x)*u - r.lon) * 111120 * math.Cos(r.lat*math.Pi/180)
				dy := (y + (lat-y)*u - r.lat) * 111120
				vx, vy := r.vx*1852/3600, r.vy*1852/3600
				speed := math.Hypot(vx, vy)
				if speed < 30 || math.Hypot(dx, dy) > 100 {
					continue
				}
				if phaseData != nil {
					fmt.Fprintln(os.Stderr, "quality", id, mask, dx, dy, vx, vy)
				}
				fmt.Fprintln(os.Stderr, "align", id, src, phase, (r.stamp-start)/60e6, dx, dy, vx, vy, (dx*vx+dy*vy)/(speed*speed), (r.receipt-r.stamp)/1e6)
			}
		}
		last, x, y, source = t, lon, lat, src
	}
	return nil
}
