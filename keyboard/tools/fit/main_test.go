package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"testing"
)

func TestWindingHole(t *testing.T) {
	o := asset.Outline{Contours: [][]asset.Point{{{0, 0}, {10, 0}, {10, 10}, {0, 10}}, {{3, 3}, {3, 7}, {7, 7}, {7, 3}}}}
	if !inside(o, 1, 1) || inside(o, 5, 5) || inside(o, -1, -1) {
		t.Fatal("wrong winding")
	}
}
