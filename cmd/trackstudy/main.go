// Command trackstudy runs private, offline track association and clustering studies.
package main

import (
	"encoding/json"
	"fmt"
	"io"
	"log"
	"math"
	"os"
	"time"
)

type report struct {
	Site, Number, Address, Status, Beacon, Acid string
	Start, Time, Receipt                        int64
	New, Blocked, Plan                          bool
	ADSB                                        *bool
	East, North, Alt                            *float64
	Lat, Lon                                    float64
}

type track struct {
	first                     report
	points                    []report
	address, acid, previous   string
	last, drop                int64
	anonymous, conflict, adsb bool
	coast                     int
}

func (g *track) end() report { return g.points[len(g.points)-1] }
func (g *track) identified() bool {
	return !g.conflict && g.adsb && len(g.address) == 6 && g.address != "ffffff" && g.acid != ""
}
func (g *track) day() string { return time.Unix(g.first.Start, 0).UTC().Format(time.DateOnly) }
func (g *track) sameWindow(h *track) bool {
	return g.first.Site == h.first.Site && g.first.Start == h.first.Start
}

func read(in io.Reader) ([]*track, error) {
	d := json.NewDecoder(in)
	var tracks []*track
	open := map[string]*track{}
	dropped := map[string]int64{}
	for {
		var r report
		if err := d.Decode(&r); err == io.EOF {
			break
		} else if err != nil {
			return nil, err
		}
		if r.Site == "" || r.Number == "" || r.Start <= 0 {
			return nil, fmt.Errorf("missing window or number")
		}
		key := fmt.Sprint(r.Site, "/", r.Start, "/", r.Number)
		g := open[key]
		if r.Time <= dropped[key] || g != nil && r.Time < g.last {
			continue
		}
		if r.Status == "drop" {
			dropped[key] = r.Time
			if g != nil {
				g.drop = r.Receipt
				g.observe(r)
			}
			delete(open, key)
			continue
		}
		if r.Receipt-r.Time > 30000 || r.Lat == 0 || r.Lon == 0 {
			continue
		}
		if r.Blocked || r.Status != "active" && r.Status != "coasting" {
			delete(open, key)
			continue
		}
		// Mirror the playback generation boundary without a recovery proof.
		// Never infer an acquisition when a reused number lacks a new flag.
		if g == nil || r.Time > g.last && (r.New || r.Receipt-g.last > 30000 || r.Address != "" && g.previous != "" && r.Address != g.previous) {
			delete(open, key)
			if r.Status != "active" {
				continue
			}
			g = &track{first: r, anonymous: true}
			tracks = append(tracks, g)
			open[key] = g
		}
		g.observe(r)
		g.last = r.Time
		g.previous = r.Address
		if r.Status == "coasting" {
			g.coast++
			continue
		}

		if len(g.points) == 0 || r.Time > g.end().Time {
			g.points = append(g.points, r)
		}
	}
	return tracks, nil
}

func (g *track) observe(r report) {
	if r.Address != "" && r.Address != "000000" {
		if g.address != "" && g.address != r.Address {
			g.conflict = true
		}
		g.address = r.Address
	}
	if r.Acid != "" {
		if g.acid != "" && g.acid != r.Acid {
			g.conflict = true
		}
		g.acid = r.Acid
	}
	g.adsb = g.adsb || r.ADSB != nil && *r.ADSB
	g.anonymous = g.anonymous && !r.Plan && r.Beacon == "" && r.Address == "000000" && r.ADSB != nil && !*r.ADSB && !r.Blocked
}

func delta(p, q report) (float64, float64) {
	return (q.Lon - p.Lon) * 111120 * math.Cos(p.Lat*math.Pi/180), (q.Lat - p.Lat) * 111120
}

func main() {
	if len(os.Args) > 1 && (os.Args[1] == "classify" || os.Args[1] == "pu" || os.Args[1] == "tcn") {
		if len(os.Args) != 4 {
			log.Fatal("usage: trackstudy (classify|pu|tcn) PRIOR.json SEGMENT-REVIEW.json < reports.jsonl")
		}
		if err := classify(os.Stdin, os.Args[2], os.Args[3], os.Args[1]); err != nil {
			log.Fatal(err)
		}
		return
	}
	if len(os.Args) != 3 && len(os.Args) != 4 {
		log.Fatal("usage: trackstudy TEST-DATE OUTPUT-DIRECTORY [PRIOR.json] < reports.jsonl")
	}
	day, dir := os.Args[1], os.Args[2]
	if _, err := time.Parse(time.DateOnly, day); err != nil {
		log.Fatal(err)
	}
	tracks, err := read(os.Stdin)
	if err != nil {
		log.Fatal(err)
	}
	if err = os.MkdirAll(dir, 0700); err != nil {
		log.Fatal(err)
	}
	if err = associate(tracks, day); err != nil {
		log.Fatal(err)
	}
	var prior string
	if len(os.Args) == 4 {
		prior = os.Args[3]
	}
	if err = review(tracks, dir, prior); err != nil {
		log.Fatal(err)
	}
}
