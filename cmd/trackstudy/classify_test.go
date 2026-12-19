package main

import (
	"encoding/json"
	"math"
	"strings"
	"testing"
)

func TestReviewedGroups(t *testing.T) {
	var j judgments
	if err := json.Unmarshal([]byte(`{"segments":[{"id":"a","original":{"label":"Clutter"},"revised":"Aircraft"}],
 "associations":[{"from":"a","to":"middle","decision":"Same"},{"from":"middle","to":"b","decision":"Same"}]}`), &j); err != nil {
		t.Fatal(err)
	}
	prior := map[string]annotation{"a": {Label: "Clutter"}, "b": {Label: "Aircraft"}, "c": {Label: "Clutter"}, "d": {Label: "Vehicle"}, "e": {Label: "Uncertain"}}
	samples := []example{{id: "b"}, {id: "c"}, {id: "d"}, {id: "e"}, {id: "a"}}
	got, err := j.labeled(samples, prior)
	if err != nil || len(got) != 2 || got[0].id != "a" || got[0].label != 1 || got[1].label != 0 {
		t.Fatal(got, err)
	}
	prior["b"] = annotation{Label: "Clutter"}
	if _, err = j.labeled(samples, prior); err == nil {
		t.Fatal("accepted conflicting labels")
	}
}

func TestOverlappingWindows(t *testing.T) {
	in := `{"site":"A80","number":"1","start":600}
{"site":"A80","number":"1","start":900}`
	if err := windows(strings.NewReader(in), func([]*track) error { return nil }); err == nil {
		t.Fatal("overlapping archive inputs")
	}
}

func TestLogisticAndMetrics(t *testing.T) {
	train := []example{{x: []float64{-1, 2}}, {x: []float64{1, 2}, label: 1}}
	test := append([]example{}, train...)
	scores := logistic(train, append(test, example{x: []float64{1e6, 42}}))
	if scores[0] >= .5 || scores[1] <= .5 || scores[1] != logistic(train, test)[1] {
		t.Fatal(scores)
	}
	var r results
	r.add(test, []float64{.5, .5})
	if r.wins != .5 || r.pairs != 1 || r.loss != .5 {
		t.Fatal(r)
	}
}

func TestMotionAndContext(t *testing.T) {
	p := report{Time: 1000, Lat: 40, Lon: -73}
	q := p
	q.Time += 10000
	q.Lat += 100. / 111120
	g := &track{first: p, points: []report{p, q}}
	e := features(g, graph{})
	if math.Abs(math.Expm1(e.x[3])-10) > 1e-6 || e.linked {
		t.Fatal(e)
	}
	extra := contextFor([]example{e}, []example{e})(e)
	if extra[0] != 0 || extra[3] != 0 {
		t.Fatal(extra)
	}
}
