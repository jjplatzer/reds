package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"image"
	"image/color"
	"math"
	"os"
	"strings"
	"testing"
)

func TestLayoutAspect(t *testing.T) {
	var a asset.Atlas
	if err := asset.ReadJSON("../../generated/fonts/gorton.json", &a); os.IsNotExist(err) {
		t.Skip("run make test to build the atlas")
	} else if err != nil {
		t.Fatal(err)
	}
	var l Layout
	if err := asset.ReadJSON("../../generated/fonts/stars.json", &l); err != nil {
		t.Fatal(err)
	}
	for _, k := range l.Keys {
		for _, g := range k.Legends {
			r, ok := a.Glyphs[g.ID]
			if !ok || math.Abs(g.InkSize[0]/g.InkSize[1]*float64(r.Rect[3])/float64(r.Rect[2])-1) > 1e-8 {
				t.Errorf("%s %s distorted", k.ID, g.ID)
			}
		}
	}
}

func TestCenteredBoard(t *testing.T) {
	var l Layout
	if err := asset.ReadJSON("../../assets/layout/stars.json", &l); err != nil {
		t.Fatal(err)
	}
	// Deliberately unequal glyph widths exercise per-line centering without FontForge.
	a := asset.Atlas{Glyphs: map[string]asset.Glyph{}}
	for i, r := range []rune(asset.Inventory) {
		a.Glyphs[asset.ID(r)] = asset.Glyph{Rect: [4]int{0, 0, 30 + i%15, 65}}
	}
	if err := build(&l, a); err != nil {
		t.Fatal(err)
	}
	count := 0
	singles := ""
	for _, k := range l.Keys {
		if len(k.Legends) == 0 {
			continue
		}
		count += len(k.Legends)
		check := func(gs []Legend, d int) {
			lo, hi := math.Inf(1), math.Inf(-1)
			for _, g := range gs {
				lo = math.Min(lo, g.InkCenter[d]-g.InkSize[d]/2)
				hi = math.Max(hi, g.InkCenter[d]+g.InkSize[d]/2)
			}
			if math.Abs(lo+hi-k.Size[d]) > 1e-8 {
				t.Errorf("%s off center on axis %d", k.ID, d)
			}
		}
		check(k.Legends, 1)
		if len(k.Composition) > 0 {
			check(k.Legends, 0)
			for i, m := range k.Composition {
				for d := 0; d < 2; d++ {
					if math.Abs(k.Legends[i].InkCenter[d]-k.Legends[0].InkCenter[d]-m.Offset[d]) > 1e-8 {
						t.Fatal(k.ID, "composition moved")
					}
				}
			}
			continue
		}
		h := .18
		if len(k.ID) == 1 && strings.Contains("AGHIJKNQRUVWXYZ", k.ID) {
			h = .20
			singles += k.ID
		}
		gs := k.Legends
		for j, row := range k.Lines {
			check(gs[:len(row)], 0)
			for i, g := range gs[:len(row)] {
				if g.InkSize[1] != h || math.Abs(g.InkCenter[1]-k.Legends[0].InkCenter[1]-float64(j)*(h+.04)) > 1e-8 {
					t.Error(k.ID, "height or baseline")
				}
				if i > 0 {
					prev := gs[i-1]
					if math.Abs(g.InkCenter[0]-prev.InkCenter[0]-(g.InkSize[0]+prev.InkSize[0])/2-.018) > 1e-8 {
						t.Error(k.ID, "tracking")
					}
				}
			}
			gs = gs[len(row):]
		}
	}
	if count != 265 || len(l.Keys) != 84 || singles != "AGHIJKNQRUVWXYZ" {
		t.Fatal(count, singles)
	}
}

// Keypad arrow and digit boxes may intersect. Check actual ink on a
// four-times supersampled grid at the calibration photograph's pitch.
func TestGeneratedInk(t *testing.T) {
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
	for _, k := range l.Keys {
		const pitch = 600
		overlaps := 0
		mask := image.NewGray(image.Rect(0, 0, int(k.Size[0]*pitch), int(k.Size[1]*pitch)))
		for _, g := range k.Legends {
			r := a.Glyphs[g.ID].Rect
			w, h := g.InkSize[0]*pitch, g.InkSize[1]*pitch
			x0, y0 := g.InkCenter[0]*pitch-w/2, g.InkCenter[1]*pitch-h/2
			for y := int(math.Ceil(y0 - .5)); float64(y)+.5 < y0+h; y++ {
				for x := int(math.Ceil(x0 - .5)); float64(x)+.5 < x0+w; x++ {
					tx := r[0] + int((float64(x)+.5-x0)/w*float64(r[2]))
					ty := r[1] + int((float64(y)+.5-y0)/h*float64(r[3]))
					if pixels[ty*a.Size[0]+tx] < 128 {
						continue
					}
					if !image.Pt(x, y).In(mask.Bounds().Inset(10)) {
						t.Fatalf("%s %s clipped ink at %d,%d", k.ID, g.ID, x, y)
					}
					if mask.GrayAt(x, y).Y != 0 {
						overlaps++
					}
					mask.SetGray(x, y, color.Gray{255})
				}
			}
		}
		// The original keypad 7 touches its arrow over 52 samples at 420.
		if overlaps > 0 && (k.ID != "NUM_7" || overlaps > 52) {
			t.Errorf("%s overlap %d", k.ID, overlaps)
		}
	}
}
