package main

import (
	"math"
	"testing"
)

func TestVelocityAvailability(t *testing.T) {
	zero := 0.
	p := report{Time: 1000, Lat: 40, Lon: -73}
	q := p
	q.Time += 10000
	q.Lat += 100. / 111120
	g := &track{first: p, points: []report{p, q}}
	x := fragment(g)
	if !math.IsNaN(x[5]) || !math.IsNaN(x[6]) || x[9] != 0 || x[10] != 0 {
		t.Fatal(x)
	}
	g.points[1].East = &zero
	if fragment(g)[9] != 0 {
		t.Fatal("partial vector treated as measured")
	}
	g.points[1].North = &zero
	x = fragment(g)
	if math.Abs(math.Expm1(x[5])-10) > 1e-6 || !math.IsNaN(x[6]) || x[9] != .5 || x[10] != 0 {
		t.Fatal(x)
	}
	g.first.East = &zero
	g.first.North = &zero
	g.points[0] = g.first
	x = fragment(g)
	if x[6] != 0 || x[9] != 1 || x[10] != 1 {
		t.Fatal(x)
	}
	e := features(g, graph{})
	if !math.IsNaN(e.x[fragmentSize+2]) || e.x[len(e.x)-1] != 0 {
		t.Fatal(e.x)
	}
}

func TestImputationUsesTrainingOnly(t *testing.T) {
	raw := []float64{math.NaN(), math.NaN()}
	train := []example{{x: []float64{2, math.NaN()}}, {x: []float64{4, math.NaN()}}, {x: raw}}
	test := []example{{x: raw}, {x: []float64{800, 200}}}
	impute(train, test)
	if test[0].x[0] != 3 || test[0].x[1] != 0 || train[2].x[0] != 3 || !math.IsNaN(raw[0]) {
		t.Fatal(train, test)
	}
}

func TestKinematics(t *testing.T) {
	p := report{Lat: 40, Lon: -73, Time: 1000}
	g := &track{first: p, points: []report{p}}
	for _, step := range []struct{ dt, x, y float64 }{{5, 50, 0}, {5, 0, 50}, {20, 200, 0}} {
		p.Lon += step.x / (111120 * math.Cos(p.Lat*math.Pi/180))
		p.Lat += step.y / 111120
		p.Time += int64(step.dt * 1000)
		g.points = append(g.points, p)
	}
	x := kinematics(g)
	if x[0] > 1e-5 || math.Abs(math.Expm1(x[1])-math.Sqrt(8)) > 1e-6 || math.Abs(math.Expm1(x[3])-18) > 1e-6 || x[4] != 1 || x[6] != 1./3 || x[7] <= 0 {
		t.Fatal(x)
	}
	if math.Abs(turn(vector{1, .01}, vector{1, -.01})) > 2 {
		t.Fatal("angle failed to wrap")
	}
}

func TestTwoPointResiduals(t *testing.T) {
	p := report{Lat: 40, Lon: -73}
	for i := 1; i <= 30; i++ {
		q := report{Time: int64(1234 * i), Lat: 40.004, Lon: -73.005}
		g := &track{first: p, points: []report{p, q}}
		if fragment(g)[7] != 0 || kinematics(g)[7] != 0 {
			t.Fatal("two detections fit a straight line exactly")
		}
	}
}

func TestGeography(t *testing.T) {
	zero, a, b := 0., 1200., 1300.
	h := 300
	g := &track{first: report{Time: 1000, Alt: &zero}, points: []report{{Time: 1000}, {Time: 11000, Alt: &b}}}
	geo := geography{Terrain: &h, RunwayKM: 1}
	x := domainFeatures(g, geo)
	if x[5] != 1 || !math.IsNaN(x[2]) || !math.IsNaN(x[3]) {
		t.Fatal(x)
	}
	g.first.Alt = &a
	x = domainFeatures(g, geo)
	if x[2] != 900 || x[3] != 600 {
		t.Fatal(x)
	}
	g.first.Alt = nil
	x = domainFeatures(g, geo)
	if x[4] != 1 || x[5] != 0 {
		t.Fatal(x)
	}
}

func TestContextDistance(t *testing.T) {
	e := example{x: make([]float64, fragmentSize)}
	var refs []example
	for _, m := range []float64{150, 300, 800} {
		r := example{lat: m / 111120, x: make([]float64, fragmentSize)}
		r.x[8] = 1000
		refs = append(refs, r)
	}
	x := contextFor([]example{e, refs[0]}, refs)(e)
	if x[3] != 2 || x[1] != math.Log1p(3) || x[4] != math.Log1p(1) || x[5] != math.Log1p(2) {
		t.Fatal(x)
	}
}
