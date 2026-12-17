package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"testing"
)

func TestCustomRasterHole(t *testing.T) {
	s, e := custom(asset.Outline{Contours: [][]asset.Point{{{0, 0}, {100, 0}, {100, 100}, {0, 100}}, {{30, 30}, {30, 70}, {70, 70}, {70, 30}}}})
	if e != nil {
		t.Fatal(e)
	}
	m, _, e := raster(s, .5)
	if e != nil {
		t.Fatal(e)
	}
	r := m.Bounds()
	if r.Dx() != 50 || r.Dy() != 50 || m.GrayAt(r.Min.X+25, r.Min.Y+25).Y != 0 || m.GrayAt(r.Min.X+5, r.Min.Y+5).Y < 250 {
		t.Fatalf("bad hole or bounds %v", r)
	}
}
