package main

import (
	"bytes"
	"encoding/json"
	"math"
	"os"
	"testing"
)

func TestGeneration(t *testing.T) {
	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	r := report{Site: "N90", Start: 1, Number: "23", Time: 1000, New: true, Status: "active", Lat: 40, Lon: -73, Address: "abcdef"}
	emit := func() {
		if err := enc.Encode(r); err != nil {
			t.Fatal(err)
		}
	}
	emit()
	emit()
	r.New = false
	r.Time += 1000
	r.Status = "coasting"
	emit()
	r.Status = "drop"
	emit()
	r.Status = "active"
	r.Time += 1000
	r.New = true
	emit()
	r.New = false
	r.Address = "123456"
	r.Time += 1000
	emit()
	gs, err := read(&buf)
	if err != nil || len(gs) != 3 || len(gs[0].points) != 1 || gs[0].coast != 1 || gs[1].address == gs[2].address {
		t.Fatalf("generation failure %v %v", gs, err)
	}
}

func TestAbstention(t *testing.T) {
	rows := []*pair{{match: true, rule: 5, ml: .99}, {rule: 600, ml: .94}}
	for _, ml := range []bool{false, true} {
		if selectPair(rows, ml, false) != rows[0] || selectPair(rows, ml, true) != nil || selectPair(append(rows, rows[0]), ml, false) != nil {
			t.Fatal("failed selection, removal or tie", ml)
		}
	}
}

func TestClusters(t *testing.T) {
	var x [][]float64
	for _, center := range []float64{0, 100} {
		for j := range 10 {
			x = append(x, []float64{center + float64(j), 1})
		}
	}
	x = append(x, []float64{1000, 1})
	standardize(x)
	labels := cluster(x)
	if labels[20] != 0 || labels[0] == labels[10] {
		t.Fatal(labels)
	}
	for i, k := range labels[:20] {
		if k == 0 || k != labels[i/10*10] {
			t.Fatal(labels)
		}
	}
}

func TestHeldOutAddress(t *testing.T) {
	makeTrack := func(start int64, address string) *track {
		g := &track{first: report{Start: start}, address: address, acid: address, adsb: true}
		for j := range 1000 {
			g.points = append(g.points, report{Time: int64(j+1) * 5000, Lat: 40 + float64(j)*.001, Lon: -73})
		}
		return g
	}
	train, test := makeQueries([]*track{makeTrack(1, "a00001"), makeTrack(86401, "a00001"), makeTrack(86401, "a00002")}, "1970-01-02")
	if len(train) != 3 || len(test) != 3 {
		t.Fatal(len(train), len(test))
	}
	for _, q := range test {
		if len(q.pairs) != 1 || !q.pairs[0].match {
			t.Fatal("shared address entered test")
		}
	}
}

func TestReusedNumberWithoutAcquisition(t *testing.T) {
	var buf bytes.Buffer
	enc := json.NewEncoder(&buf)
	r := report{Site: "PCT", Start: 1, Number: "2637", New: true, Status: "active", Lat: 37, Lon: -79, Time: 1000, Receipt: 13000}
	emit := func() {
		if err := enc.Encode(r); err != nil {
			t.Fatal(err)
		}
	}
	emit()
	r.Time = 208596
	r.Receipt = 220000
	r.New = false
	r.Lat = 39
	r.Lon = -76
	emit()
	r.Time += 4663
	r.Receipt += 4663
	emit()
	r.Status = "drop"
	emit()
	r.Status = "active"
	emit() // duplicate after drop
	gs, err := read(&buf)
	if err != nil || len(gs) != 2 || len(gs[0].points) != 1 || len(gs[1].points) != 2 || gs[1].first.New || gs[0].drop != 0 {
		t.Fatal(gs, err)
	}
}

func TestReviewGraph(t *testing.T) {
	speed, north := 30., 0.
	fragment := func(num string, t int64) *track {
		p := report{Site: "N90", Start: 1, Number: num, Lat: 40, Lon: -73 + float64(t)/1000*speed*knot/(111120*math.Cos(40*math.Pi/180)), Time: t, Receipt: t + 1000, East: &speed, North: &north}
		return &track{first: p, last: t, drop: t + 2000, points: []report{p}, anonymous: true}
	}
	a, b, c := fragment("1", 1000), fragment("2", 71000), fragment("3", 141000)
	paths := makeGraph([]*track{c, a, b}).paths(b)
	if len(paths) != 3 || len(paths[0].Segments) != 3 || paths[0].Segments[0].ID != a.id() || paths[0].Segments[2].ID != c.id() || paths[0].RMS > .001 || math.Abs(paths[0].Speed-30) > .001 {
		t.Fatal(paths)
	}
	for _, change := range []func(*track){
		func(h *track) { h.first.Start++ }, func(h *track) { h.first.Site = "SCT" }, func(h *track) { h.anonymous = false }, func(h *track) { h.conflict = true }, func(h *track) { h.first.Number = "1" }, func(h *track) { h.first.Receipt = a.drop - 1 }, func(h *track) { h.first.Time = a.last }, func(h *track) { h.first.Time = a.last + 120001 },
	} {
		h := *b
		change(&h)
		if len(makeGraph([]*track{a, &h}).paths(a)) != 0 {
			t.Fatalf("invalid candidate %+v", h)
		}
	}
}

func TestPriorRequiresSamePoints(t *testing.T) {
	file := t.TempDir() + "/prior.json"
	if err := os.WriteFile(file, []byte(`[{"id":"case","label":"Aircraft","points":[[1,2,3]]}]`), 0600); err != nil {
		t.Fatal(err)
	}
	c := item{ID: "case", Points: [][3]float64{{1, 2, 3}}}
	labels, err := priorLabels(file, []item{c})
	if err != nil || labels["case"].Label != "Aircraft" {
		t.Fatal(labels, err)
	}
	c.Points[0][2]++
	labels, err = priorLabels(file, []item{c})
	if err != nil || len(labels) > 0 {
		t.Fatal(labels, err)
	}
}
