package main

import (
	"compress/gzip"
	"os"
	"strings"
	"testing"
)

func TestClockSummary(t *testing.T) {
	f, err := os.CreateTemp(t.TempDir(), "timing")
	if err != nil {
		t.Fatal(err)
	}
	z := gzip.NewWriter(f)
	if _, err := z.Write([]byte("clock 500 1 0 1 -1 0\nclock 300 0 0 0 90 1\nclock 40 0 1 0 100 0\nstate 4 2 3 1 0 2 1\n")); err != nil {
		t.Fatal(err)
	}
	if err := z.Close(); err != nil {
		t.Fatal(err)
	}
	if err := f.Close(); err != nil {
		t.Fatal(err)
	}
	r := result{causes: map[string]int{}, series: map[string]series{}}
	r.load(f.Name())
	if len(r.series["clockAge"]) != 2 || len(r.series["clockPendingAge"]) != 0 ||
		r.series["clockNewAge"][0] != 90 || r.series["clockDropAdvance"][0] != 40 ||
		r.causes["advanced"] != 2 || r.causes["positionDiff"] != 1 ||
		r.causes["watermark"] != 1 || r.causes["trialOnly"] != 3 || r.causes["ownerDiff"] != 0 {
		t.Fatal(r)
	}
}

func TestWitnessRequiresCleanMotion(t *testing.T) {
	points := []position{{0, 0, 40, true}, {1000, .001, 40, true}, {3000, .003, 40, true}}
	e := evidence{cache: map[string][]position{"abc123": points}}
	if !e.moving("abc123", 5, 1000, .001, 40) {
		t.Fatal("missed clean chain")
	}
	if e.moving("abc123", 5, 1000, 1, 40) {
		t.Fatal("wrong endpoint accepted")
	}
	points[2].ok = false
	if e.moving("abc123", 5, 1000, .001, 40) {
		t.Fatal("crossed source barrier")
	}
	points[2] = position{3000, .001, 40, true}
	if e.moving("abc123", 5, 1000, .001, 40) {
		t.Fatal("stationary evidence accepted")
	}
}
func TestPairedClusters(t *testing.T) {
	a := result{ids: map[string][2]int{"11/a": {100, 10}, "12/b": {80, 70}}}
	b := result{ids: map[string][2]int{"11/a": {50, 2}, "12/c": {100, 90}}}
	if !strings.HasPrefix(paired(a, b), "1 6.000 ") {
		t.Fatal(paired(a, b))
	}
	if paired(a, result{}) != "NA" {
		t.Fatal("missing comparison treated as zero")
	}
}
