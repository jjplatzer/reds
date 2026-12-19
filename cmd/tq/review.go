package main

import (
	"bufio"
	"bytes"
	_ "embed"
	"encoding/json"
	"fmt"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"sort"
	"strings"

	"github.com/klauspost/compress/zstd"
)

//go:embed review.html
var page string

type item struct {
	ID                               string
	Cluster                          int
	Rank                             int
	Points                           [][3]float64
	Terrain                          *int
	Alt                              *float64
	Airport                          string
	RunwayKM, Speed, Duration, Coast float64
	Reported                         *float64
	Nearby                           int
	Chains                           []chain
	Error                            *float64
}

type runwayEnd struct {
	point report
	axis  vector
}

func thresholds() (map[string][]runwayEnd, error) {
	f, err := os.Open("resources/geo/apt.json.zst")
	if err != nil {
		return nil, err
	}
	defer f.Close()
	z, err := zstd.NewReader(f)
	if err != nil {
		return nil, err
	}
	defer z.Close()
	var data struct {
		Airports []struct {
			ID      string `json:"faa_id"`
			Runways []struct {
				Ends []struct {
					Lat float64 `json:"latitude_deg"`
					Lon float64 `json:"longitude_deg"`
				}
			}
		}
	}
	if err = json.NewDecoder(z).Decode(&data); err != nil {
		return nil, err
	}
	out := map[string][]runwayEnd{}
	for _, a := range data.Airports {
		for _, r := range a.Runways {
			for i, p := range r.Ends {
				if p.Lat != 0 && p.Lon != 0 {
					end := runwayEnd{point: report{Lat: p.Lat, Lon: p.Lon}}
					if len(r.Ends) == 2 {
						q := r.Ends[1-i]
						if q.Lat != 0 && q.Lon != 0 {
							end.axis.x, end.axis.y = delta(end.point, report{Lat: q.Lat, Lon: q.Lon})
						}
					}
					out[a.ID] = append(out[a.ID], end)
				}
			}
		}
	}
	return out, nil
}

func coords(g *track) [][3]float64 {
	var out [][3]float64
	for _, p := range g.points {
		out = append(out, [3]float64{p.Lat, p.Lon, float64(p.Time)})
	}
	return out
}

type annotation struct {
	ID     string       `json:"id"`
	Label  string       `json:"label"`
	Note   string       `json:"note,omitempty"`
	Points [][3]float64 `json:"points,omitempty"`
}

// A track number and start time can survive a correction to its end.
// Copy a prior judgment only for an exact sequence of reviewed detections.
func priorLabels(filename string, items []item) (map[string]annotation, error) {
	labels := map[string]annotation{}
	if filename == "" {
		return labels, nil
	}
	raw, err := os.ReadFile(filename)
	if err != nil {
		return nil, err
	}
	var old []annotation
	if err = json.Unmarshal(raw, &old); err != nil {
		return nil, err
	}
	byID := map[string][][3]float64{}
	for _, c := range items {
		byID[c.ID] = c.Points
	}
	for _, a := range old {
		if len(a.Points) == 0 {
			return nil, fmt.Errorf("missing original points for %s", a.ID)
		}
		if slices.Equal(a.Points, byID[a.ID]) {
			if _, ok := labels[a.ID]; ok {
				return nil, fmt.Errorf("duplicate prior label %s", a.ID)
			}
			a.Points = nil
			labels[a.ID] = a
		}
	}
	return labels, nil
}

func review(all []*track, dir, prior string) error {
	var pop []*track
	for _, g := range all {
		if g.anonymous && !g.conflict && g.first.New && g.drop > 0 && len(g.points) >= 2 {
			pop = append(pop, g)
		}
	}
	if len(pop) == 0 || len(pop) > 5000 {
		return fmt.Errorf("expected 1–5000 review tracks, got %d", len(pop))
	}
	geo, err := locations(pop)
	if err != nil {
		return err
	}
	gr := makeGraph(all)
	var items []item
	var x [][]float64
	for i, g := range pop {
		p := g.first
		t := item{ID: g.id(), Chains: gr.paths(g), Points: coords(g), Alt: p.Alt, Airport: geo[i].Airport, Terrain: geo[i].Terrain, RunwayKM: geo[i].RunwayKM, Duration: float64(g.end().Time-p.Time) / 1000, Coast: float64(g.coast) / float64(g.coast+len(g.points))}
		var path, speeds float64
		var n int
		for j, q := range g.points {
			if j > 0 {
				dx, dy := delta(g.points[j-1], q)
				path += math.Hypot(dx, dy)
			}
			if q.East != nil && q.North != nil {
				speeds += math.Hypot(*q.East, *q.North)
				n++
			}
		}
		t.Speed = path / t.Duration / knot
		gap := 0.0
		if n > 0 {
			avg := speeds / float64(n)
			t.Reported = &avg
			gap = math.Abs(avg - t.Speed)
		}
		dx, dy := delta(p, g.end())
		for _, h := range all {
			if h.conflict || len(h.points) < 2 {
				continue
			}
			if h.day() != g.day() && h.anonymous {
				a, b := delta(p, h.first)
				if math.Hypot(a, b) < 500 {
					t.Nearby++
				}
			}
			if !g.sameWindow(h) || h.first.Number == p.Number {
				continue
			}
			a, b := g, h
			if h.end().Time < p.Time {
				a, b = h, g
			}
			last, next := a.end(), b.first
			if next.Time <= last.Time || next.Time-last.Time > 60000 {
				continue
			}
			prev, after := a.points[len(a.points)-2], b.points[1]
			if !clean(prev, last) || !clean(next, after) {
				continue
			}
			u, v := velocity(prev, last), velocity(next, after)
			err := compare(last, next, u, v, measured(last, u), measured(next, v)).rule
			if err <= 1000 && (t.Error == nil || err < *t.Error) {
				t.Error = &err
			}
		}
		// Missing evidence is neutral. A zero TAIS altitude may be a placeholder.
		clearance, link := 0., 0.
		if p.Alt != nil && *p.Alt != 0 && t.Terrain != nil {
			clearance = (*p.Alt - float64(*t.Terrain)) / 1000
		}
		if t.Error != nil {
			link = 1 - *t.Error/1000
		}
		x = append(x, []float64{math.Log1p(t.Duration), math.Log1p(float64(len(g.points))), t.Coast, t.Speed, gap, math.Hypot(dx, dy) / max(1, path), clearance, math.Log1p(t.RunwayKM), math.Log1p(float64(t.Nearby)), link})
		items = append(items, t)
	}
	standardize(x)
	labels := cluster(x)
	count := map[int]int{}
	centers := map[int][]float64{}
	for i, k := range labels {
		items[i].Cluster = k
		count[k]++
		if centers[k] == nil {
			centers[k] = make([]float64, len(x[i]))
		}
		for j, v := range x[i] {
			centers[k][j] += v
		}
	}
	// Alternate clusters, starting with their most central examples.
	ranks := make([][]int, len(centers)+1)
	dist := make([]float64, len(x))
	for i, k := range labels {
		ranks[k] = append(ranks[k], i)
		for j, v := range x[i] {
			d := v - centers[k][j]/float64(count[k])
			dist[i] += d * d
		}
	}
	for k, indices := range ranks {
		if len(indices) == 0 {
			continue
		}
		fmt.Println("cluster", k, "tracks", len(indices))
		sort.SliceStable(indices, func(a, b int) bool { return dist[indices[a]] < dist[indices[b]] })
		for r, i := range indices {
			items[i].Rank = r
		}
	}
	sort.SliceStable(items, func(i, j int) bool {
		a, b := items[i], items[j]
		if a.Rank != b.Rank {
			return a.Rank < b.Rank
		}
		return a.Cluster < b.Cluster
	})
	annotations, err := priorLabels(prior, items)
	if err != nil {
		return err
	}
	original, err := json.Marshal(annotations)
	if err != nil {
		return err
	}
	write := func(name string, rows []item) error {
		data, err := json.Marshal(rows)
		if err != nil {
			return err
		}
		html := strings.Replace(page, "__DATA__", string(data), 1)
		html = strings.Replace(html, "const prior={};", "const prior="+string(original)+";", 1)
		return os.WriteFile(filepath.Join(dir, name), []byte(html), 0600)
	}
	if err = write("review.html", items); err != nil {
		return err
	}
	segments := slices.DeleteFunc(items, func(c item) bool { return len(c.Chains) == 0 })
	sort.SliceStable(segments, func(i, j int) bool { return len(segments[i].Chains[0].Segments) > len(segments[j].Chains[0].Segments) })
	fmt.Println(len(segments), "cases with paths", len(annotations), "prior annotations matched")
	return write("segments.html", segments)
}

func standardize(x [][]float64) {
	for j := range x[0] {
		var sum, sq float64
		for _, row := range x {
			sum += row[j]
			sq += row[j] * row[j]
		}
		avg := sum / float64(len(x))
		std := math.Sqrt(max(1e-10, sq/float64(len(x))-avg*avg))
		for _, row := range x {
			row[j] = max(-3, min(3, (row[j]-avg)/std))
		}
	}
}

type geography struct {
	Terrain             *int
	Airport             string
	RunwayKM, alignment float64
}

func locations(pop []*track) ([]geography, error) {
	var input bytes.Buffer
	for _, g := range pop {
		fmt.Fprintln(&input, g.first.Lon, g.first.Lat)
	}
	cmd := exec.Command("build/stars/stars_quality", "--terrain", "resources/terrain")
	cmd.Stdin = &input
	terrain, err := cmd.Output()
	if err != nil {
		return nil, err
	}
	scan := bufio.NewScanner(bytes.NewReader(terrain))
	airports, err := thresholds()
	if err != nil {
		return nil, err
	}

	out := make([]geography, len(pop))
	for i, g := range pop {
		t := &out[i]
		p := g.first
		t.RunwayKM = math.Inf(1)
		t.alignment = math.NaN()
		x, y := delta(p, g.end())
		heading := vector{x, y}
		if !scan.Scan() {
			return nil, fmt.Errorf("missing terrain response")
		}
		if scan.Text() != "unknown" {
			var h int
			if _, err = fmt.Sscan(scan.Text(), &h); err != nil {
				return nil, err
			}
			t.Terrain = &h
		}
		for id, ends := range airports {
			for _, e := range ends {
				dx, dy := delta(p, e.point)
				d := math.Hypot(dx, dy) / 1000
				if d < t.RunwayKM || d == t.RunwayKM && id < t.Airport {
					t.Airport = id
					t.RunwayKM = d
					t.alignment = math.NaN()
					if heading.speed() > 1 && e.axis.speed() > 1 {
						t.alignment = math.Abs((x*e.axis.x + y*e.axis.y) / (heading.speed() * e.axis.speed()))
					}
				}
			}
		}

		if math.IsInf(t.RunwayKM, 1) {
			return nil, fmt.Errorf("no runway data")
		}
	}
	return out, nil
}
