package main

import (
	"math"
	"os"
	"testing"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

func TestRoundedCrown(t *testing.T) {
	p, err := readProfile("../../ios/Keyboard/Keyboard.metal")
	if err != nil {
		t.Fatal(err)
	}
	k := Key{Size: [2]float64{1, 1}}
	half := .5 - p.shoulder - margin
	if p.contains(k.Size, half, half) {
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
	want := (.5 - p.radius + (p.radius-p.shoulder-margin)/math.Sqrt2) / .3
	if got := p.fit(&k, rows); math.Abs(got-want) > 1e-10 {
		t.Fatalf("corner scale %g want %g", got, want)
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
	p, err := readProfile("../../ios/Keyboard/Keyboard.metal")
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
							closest = min(closest, p.radius-p.shoulder-margin-math.Hypot(max(0, dx-k.Size[0]/2+p.radius), max(0, dy-k.Size[1]/2+p.radius)))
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
