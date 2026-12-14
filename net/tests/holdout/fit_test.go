package main

import (
	"math"
	"testing"
)

func TestConvexFit(t *testing.T) {
	var weights [5]vector
	weights[0][0] = 200
	weights[1][0] = -200
	p := probabilities(weights[:], vector{1})
	sum := 0.
	for _, w := range p {
		if !(w >= 0 && w <= 1) {
			t.Fatal(w)
		}
		sum += w
	}
	if math.Abs(sum-1) > 1e-12 {
		t.Fatal(sum)
	}
}
func TestThresholds(t *testing.T) {
	b := example{points: make([][24]residual, 2)}
	b.points[0][0].a = 25
	b.points[1][0].b = 60
	if b.maximum() != 60 || b.labels() != [8]float64{1, .5, .5, 0, 1, 1, 1, 0} {
		t.Fatal(b.labels())
	}
	var bin calibrationBin
	bin.add(.25, .5)
	if bin.loss != .3125 {
		t.Fatal(bin)
	}
}
func TestCalibrationCountsAircraft(t *testing.T) {
	var data []example
	for i := range 10 {
		b := example{id: string(rune('a' + i)), points: make([][24]residual, 1)}
		b.pred[8] = 1
		b.points[0][0].a = float64(i + 1)
		data = append(data, b)
	}
	m := fit{}
	if scale := m.calibrate(data); math.Abs(scale-1) > 1e-8 {
		t.Fatal(scale)
	}
	for i := range data {
		data[i].id = "same"
	}
	if !math.IsInf(m.calibrate(data), 1) {
		t.Fatal("overlap cannot manufacture independent clusters")
	}
}
func TestFrozenDays(t *testing.T) {
	days := map[string]string{}
	for _, s := range windows() {
		if set := days[s.day]; set != "" && set != s.set {
			t.Fatal(s)
		}
		days[s.day] = s.set
	}
}
