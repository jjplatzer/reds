package main

import (
	"strings"
	"testing"
)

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
