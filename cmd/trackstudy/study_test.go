package main

import (
	"bytes"
	"encoding/json"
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
	if err != nil || len(gs) != 2 || len(gs[0].points) != 1 || gs[0].coast != 1 || !gs[1].conflict {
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
