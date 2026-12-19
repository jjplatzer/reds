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
	if len(rows) != 2 || rows[0][6] != 1 || rows[1][6] != 0 || rows[0][12] != 0 || rows[1][12] != math.Log1p(4)/3 || math.Abs(rows[1][1]-math.Asinh(1)) > 1e-8 {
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

func TestRotationInvariant(t *testing.T) {
	a, b := &track{}, &track{}
	for i, d := range []float64{0, 30, 90} {
		east, north := 1., 2.
		x, y := -north, east
		t := int64(1000 + i*3000)
		a.points = append(a.points, report{Time: t, Lat: d / 111120, North: &north, East: &east})
		b.points = append(b.points, report{Time: t, Lon: -d / 111120, North: &y, East: &x})
	}
	if !reflect.DeepEqual(observations(a), observations(b)) {
		t.Fatal(observations(a), observations(b))
	}
}
