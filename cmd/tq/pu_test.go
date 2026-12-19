package main

import (
	"math"
	"slices"
	"testing"
)

func TestPUGradient(t *testing.T) {
	// Both sides of the clipping boundary, away from the kink.
	x := [][]float64{{1}, {-1}}
	for _, slope := range []float64{-2, 2} {
		w := []float64{slope, .1}
		grad := make([]float64, 2)
		risk := func(g []float64) float64 { return puGradient(x, []float64{1}, .3, w, g, make([]float64, 2)) }
		loss := risk(grad)
		if slope > 0 && math.Abs(loss-.3*softplus(-2.1)) > 1e-10 {
			t.Fatal("negative risk was not clipped", loss)
		}
		for j := range w {
			const step = 1e-5
			w[j] += step
			hi := risk(make([]float64, 2))
			w[j] -= 2 * step
			lo := risk(make([]float64, 2))
			w[j] += step
			if math.Abs((hi-lo)/(2*step)-grad[j]) > 1e-7 {
				t.Fatal(w, j, grad)
			}
		}
	}
	if softplus(1000) != 1000 || softplus(-1000) != 0 {
		t.Fatal("unstable logistic loss")
	}
}

func TestPUMatching(t *testing.T) {
	slow := example{x: []float64{math.Log(2), 0, math.Log1p(40 * knot)}}
	fast := example{x: []float64{math.Log(5), 0, math.Log1p(200 * knot)}}
	w, support := weights([]example{slow, fast, fast}, []example{slow, slow, slow, fast}, true)
	if support != 1 || !slices.Equal(w, []float64{.75, .125, .125}) {
		t.Fatal(w, support)
	}
	_, support = weights([]example{slow}, []example{slow, fast}, true)
	if support != .5 {
		t.Fatal(support)
	}
}

func TestPositiveMask(t *testing.T) {
	yes := true
	v := 20.
	p := report{Time: 1000, Address: "abcdef", ADSB: &yes, East: &v, North: &v, Lat: 40, Lon: -73}
	q := p
	q.Time += 5000
	q.Lat += .001
	g := &track{first: p, address: p.Address, acid: "ABC", adsb: true, points: []report{p, q}}
	e, ok := positiveFragment(g)
	if !ok {
		t.Fatal("missing proxy")
	}
	g.coast = 3
	g.acid = ""
	g.address = ""
	if !slices.Equal(e.x, motion(g).x) {
		t.Fatal("identity or coast leaked")
	}
	if _, ok = positiveFragment(g); ok {
		t.Fatal("anonymous example accepted")
	}
}
