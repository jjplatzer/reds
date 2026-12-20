package main

import (
	"math"
	"os"
	"testing"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

func TestRoundedCrown(t *testing.T) {
	p := profile{Size: [2]float64{.6, .6}, Radius: .1}
	k := Key{Size: [2]float64{1, 1}}
	half := p.Size[0]/2 - margin
	if p.contains(half, half) {
		t.Fatal("square corner accepted")
	}
	// Transparent corners of the quad must not force a smaller scale.
	k.Legends = []Legend{{ID: "test", InkCenter: [2]float64{.5, .5}, InkSize: [2]float64{.6, .6}}}
	a := asset.Atlas{Size: [2]int{5, 5}, Glyphs: map[string]asset.Glyph{"test": {Rect: [4]int{0, 0, 5, 5}}}}
	pixels := make([]byte, 25)
	pixels[12] = 255
	rows, err := inkRows(k, a, pixels)
	if err != nil || p.fit(&k, rows) != 1 {
		t.Fatal("transparent padding changed scale", err)
	}
	pixels[0] = 1
	rows, err = inkRows(k, a, pixels)
	if err != nil {
		t.Fatal(err)
	}
	want := (p.Size[0]/2 - p.Radius + (p.Radius-margin)/math.Sqrt2) / .3
	if got := p.fit(&k, rows); math.Abs(got-want) > 1e-10 {
		t.Fatalf("corner scale %g want %g", got, want)
	}
}

func TestBowedCrown(t *testing.T) {
	p := profile{Size: [2]float64{.68, .66}, Radius: .09, Bow: .02}
	// Halfway up a side, the inset grows by a quarter of the bow.
	x := p.Size[0]/2 - margin
	y := p.Size[1] / 4
	if !p.contains(x-.001, 0) || p.contains(x-.004, y) || !p.contains(x-.006, y) {
		t.Fatal("legend fit does not follow the horizontal bow")
	}
	x, y = p.Size[0]/4, p.Size[1]/2-margin
	if !p.contains(0, y-.001) || p.contains(x, y-.004) || !p.contains(x, y-.006) {
		t.Fatal("legend fit does not follow the vertical bow")
	}
}

func TestEveryLegendFitsCrown(t *testing.T) {
	const dir = "../../generated/fonts/"
	var l Layout
	var a asset.Atlas
	if err := asset.ReadJSON(dir+"stars.json", &l); os.IsNotExist(err) {
		t.Skip("run make test")
	} else if err != nil {
		t.Fatal(err)
	}
	if err := asset.ReadJSON(dir+"gorton.json", &a); err != nil {
		t.Fatal(err)
	}
	pixels, err := os.ReadFile(dir + a.Texture)
	if err != nil {
		t.Fatal(err)
	}
	var nominal Layout
	if err := asset.ReadJSON("../../assets/layout/stars.json", &nominal); err != nil {
		t.Fatal(err)
	}
	if err := build(&nominal, a); err != nil {
		t.Fatal(err)
	}
	if len(l.Keys) != len(nominal.Keys) {
		t.Fatal("wrong key count")
	}
	for i, k := range l.Keys {
		src := nominal.Keys[i]
		p := k.Crown
		if p != src.Crown {
			t.Fatal(k.ID, "wrong crown")
		}
		if k.ID != src.ID || len(k.Legends) != len(src.Legends) {
			t.Fatal(k.ID, "composition mismatch")
		}
		if len(k.Legends) == 0 {
			continue
		}
		scale := k.Legends[0].InkSize[0] / src.Legends[0].InkSize[0]
		if scale <= 0 || scale > 1 {
			t.Fatal(k.ID, scale)
		}
		// Independently check all four corners of every nonzero texel's
		// bilinear footprint against the inset rounded rectangle.
		closest := math.Inf(1)
		for j, g := range k.Legends {
			old := src.Legends[j]
			if scale == 1 && g != old {
				t.Fatal(k.ID, "changed at unit scale")
			}
			for d := 0; d < 2; d++ {
				c := k.Size[d] / 2
				if math.Abs(g.InkCenter[d]-c-(old.InkCenter[d]-c)*scale) > 1e-10 || math.Abs(g.InkSize[d]-old.InkSize[d]*scale) > 1e-10 {
					t.Fatal(k.ID, "nonuniform fit")
				}
			}
			r := a.Glyphs[g.ID].Rect
			for y := 0; y < r[3]; y++ {
				for x := 0; x < r[2]; x++ {
					if pixels[(r[1]+y)*a.Size[0]+r[0]+x] == 0 {
						continue
					}
					for _, u := range []float64{max(0, float64(x)-.5), min(float64(r[2]), float64(x)+1.5)} {
						for _, v := range []float64{max(0, float64(y)-.5), min(float64(r[3]), float64(y)+1.5)} {
							dx := math.Abs(g.InkCenter[0] - k.Size[0]/2 + g.InkSize[0]*(u/float64(r[2])-.5))
							dy := math.Abs(g.InkCenter[1] - k.Size[1]/2 + g.InkSize[1]*(v/float64(r[3])-.5))
							w, h := p.Size[0]/2, p.Size[1]/2
							xEdge := w - p.Bow*math.Pow(dy/h, 2)
							yEdge := h - p.Bow*math.Pow(dx/w, 2)
							closest = min(closest, p.Radius-margin-math.Hypot(max(0, dx-xEdge+p.Radius), max(0, dy-yEdge+p.Radius)))
						}
					}
				}
			}
		}
		if closest < -1e-10 || (scale < 1 && closest > 1e-10) {
			t.Errorf("%s excess clearance %g at scale %g", k.ID, closest, scale)
		}
	}
}
