package main

import (
	"compress/gzip"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"slices"
)

// Audit raw trace slots before any decoder quality filters.
func audit(dir string) error {
	files, err := filepath.Glob(filepath.Join(dir, "*.json.gz"))
	if err != nil {
		return err
	}
	var times [8][]float64
	var total, stale int
	var paired, repeated int
	for _, path := range files {
		var doc struct {
			Timestamp float64
			Trace     [][]any
		}
		f, err := os.Open(path)
		if err != nil {
			return err
		}
		gz, err := gzip.NewReader(f)
		if err != nil {
			f.Close()
			return err
		}
		err = json.NewDecoder(gz).Decode(&doc)
		gz.Close()
		f.Close()
		if err != nil {
			return err
		}
		var last [8]float64
		var speed, track float64
		have := false
		for _, row := range doc.Trace {
			if len(row) < 10 {
				continue
			}
			offset, ok := row[0].(float64)
			if !ok {
				return fmt.Errorf("invalid trace time")
			}
			t := doc.Timestamp + offset
			if t < 1795449600 || t >= 1795450200 || (row[9] != "adsb_icao" && row[9] != "adsr_icao") {
				continue
			}
			total++
			bits, _ := row[6].(float64)
			if int(bits)&1 != 0 {
				stale++
				have = false
				continue
			}
			v, ok1 := row[4].(float64)
			h, ok2 := row[5].(float64)
			if ok1 && ok2 {
				paired++
				if have && speed == v && track == h {
					repeated++
				}
			}
			speed, track, have = v, h, ok1 && ok2
			state, _ := row[8].(map[string]any)
			for i, v := range []any{t, row[4], row[5], state["track_rate"], state["roll"], state["nac_p"], state["nac_v"], state["seen_pos"]} {
				if _, ok := v.(float64); ok {
					dt := 0.
					if last[i] != 0 {
						dt = t - last[i]
					}
					last[i] = t
					times[i] = append(times[i], dt)
				}
			}
		}
	}
	fmt.Println("files,rows,stale", len(files), total, stale)
	fmt.Println("paired,repeated", paired, repeated)
	for i, x := range times {
		n := len(x)
		slices.Sort(x)
		first := slices.IndexFunc(x, func(v float64) bool { return v > 0 })
		if first < 0 {
			fmt.Println("field", i, n, "no intervals")
			continue
		}
		x = x[first:]
		fmt.Println([]string{"position", "gs", "track", "rate", "roll", "nacp", "nacv", "seen_pos"}[i], n, x[len(x)/2], x[len(x)*95/100])
	}
	return nil
}
