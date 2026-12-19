package main

import (
	"math"
	"reflect"
	"testing"
)

func TestPretrainingPartition(t *testing.T) {
	refs := []example{{id: "a", site: "A80"}, {id: "b", site: "MIA"}, {id: "c", site: "N90"}}
	data := []example{{id: "review", site: "MIA", label: 1}}
	rows := map[string]sequence{"a": {{1}, {1}}, "b": {{2}, {2}}, "c": {{3}, {3}}, "review": {{4}, {4}}}
	train, query, err := partition(rows, refs, data, "MIA")
	if err != nil || !reflect.DeepEqual(train, []sequence{rows["a"], rows["c"]}) || !reflect.DeepEqual(query, []sequence{rows["review"]}) {
		t.Fatal(train, query, err)
	}
	if _, _, err := partition(rows, refs, refs[:1], "MIA"); err == nil {
		t.Fatal("accepted a reviewed example for pretraining")
	}
}

func TestEncoderObservations(t *testing.T) {
	zero := 0.
	p := report{Lat: 40, Lon: -73, Time: 1000, East: &zero, North: &zero}
	q := report{Lat: 40 + 120./111120, Lon: -73, Time: 5000}
	g := &track{points: []report{p, q}}
	rows := observations(g)
	if len(rows) != 2 || rows[0][5] != 1 || rows[1][5] != 0 || rows[0][4] != 0 || rows[1][4] != math.Log1p(4)/3 || math.Abs(rows[1][1]-math.Asinh(1)) > 1e-8 {
		t.Fatal(rows)
	}
	for i := range 20 {
		q.Time += int64(i + 1)
		g.points = append(g.points, q)
	}
	if len(observations(g)) != 16 {
		t.Fatal("unbounded input")
	}
}
