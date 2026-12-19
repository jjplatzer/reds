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
	address, acid             string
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
		if r.Status == "drop" {
			if g != nil {
				g.drop = r.Receipt
				g.observe(r)
			}
			delete(open, key)
			continue
		}
		if r.Time <= 0 || r.Blocked || r.Status != "active" && r.Status != "coasting" {
			delete(open, key)
			continue
		}
		if g != nil && r.Time < g.last {
			continue
		}
		if g == nil || r.New && r.Time > g.last {
			if r.Status != "active" {
				continue
			}
			g = &track{first: r, anonymous: true}
			tracks = append(tracks, g)
			open[key] = g
		}
		g.observe(r)
		g.last = r.Time
		if r.Status == "coasting" {
			g.coast++
			continue
		}
		if r.Lat == 0 || r.Lon == 0 {
			g.conflict = true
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
	if len(os.Args) != 3 {
		log.Fatal("usage: trackstudy TEST-DATE OUTPUT-DIRECTORY < reports.jsonl")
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
	if err = review(tracks, dir); err != nil {
		log.Fatal(err)
	}
}
