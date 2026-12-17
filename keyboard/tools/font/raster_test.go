package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"image"
	"image/color"
	"math"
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

func TestPhotographicMarks(t *testing.T) {
	var g asset.Geometry
	if err := asset.ReadJSON("../../assets/fonts/symbol-outlines.json", &g); err != nil {
		t.Fatal(err)
	}
	mask := func(id, weight string) *image.Gray {
		seg, err := custom(g.Weights[weight][id])
		if err != nil {
			t.Fatal(err)
		}
		m, _, err := raster(seg, 64./2940)
		if err != nil {
			t.Fatal(err)
		}
		return m
	}
	bullet := mask("U+2022", "Medium")
	b := bullet.Bounds()
	if abs := math.Abs(float64(b.Dx() - b.Dy())); abs > 1 {
		t.Fatal(b)
	}
	for y := 0; y < b.Dy(); y++ {
		for x := 0; x < b.Dx(); x++ {
			d := math.Hypot((float64(x)+.5)/float64(b.Dx())-.5, (float64(y)+.5)/float64(b.Dy())-.5)
			a := bullet.GrayAt(x+b.Min.X, y+b.Min.Y).Y
			if d < .41 && a < 245 || d > .56 && a > 10 {
				t.Fatalf("bullet coverage at %d,%d = %d", x, y, a)
			}
		}
	}
	one := mask("U+0031", "Heavy")
	b = one.Bounds()
	var hook, stem int
	for x := 0; x < b.Dx(); x++ {
		for y := 0; y < b.Dy(); y++ {
			if one.GrayAt(b.Min.X+x, b.Min.Y+y).Y < 128 {
				continue
			}
			if y == b.Dy()/2 {
				stem++
			}
			if x < b.Dx()/3 {
				if y > b.Dy()/3 {
					t.Fatal("unexpected foot")
				}
				hook++
			}
		}
	}
	if b.Dx() < 23 || b.Dx() > 29 || hook < 35 || stem < 9 || stem > 13 {
		t.Fatalf("1 bounds %v, hook %d, stem %d", b, hook, stem)
	}
}

func TestCustomStroke(t *testing.T) {
	var g asset.Geometry
	if err := asset.ReadJSON("../../assets/fonts/symbol-outlines.json", &g); err != nil {
		t.Fatal(err)
	}
	for _, r := range "1↖↑↗←→↙↓↘" {
		id := asset.ID(r)
		o := offset(g.Weights["Heavy"][id], 140)
		seg, err := custom(o)
		if err != nil {
			t.Fatal(id, err)
		}
		m, _, err := raster(seg, 64./3220)
		if err != nil {
			t.Fatal(id, err)
		}
		// The hook and arrowheads must remain joined to their shafts.
		for j := m.Rect.Min.Y; j < m.Rect.Max.Y; j++ {
			for i := m.Rect.Min.X; i < m.Rect.Max.X; i++ {
				if m.GrayAt(i, j).Y < 128 {
					m.SetGray(i, j, color.Gray{})
				}
			}
		}
		if len(Components(m, 1)) != 1 {
			t.Errorf("%s fragmented at 700 units", id)
		}
	}
}

// The rectified IFR key has a 24 by 30.5 pixel plus with two 6.5 pixel
// strokes. Check the source proportions independently of atlas rounding.
func TestIFRPlus(t *testing.T) {
	var g asset.Geometry
	if err := asset.ReadJSON("../../assets/fonts/symbol-outlines.json", &g); err != nil {
		t.Fatal(err)
	}
	bars := g.Weights["Medium"]["U+002B"].Contours
	if len(bars) != 2 {
		t.Fatal("expected two rounded bars")
	}
	for i, c := range bars {
		s, err := custom(asset.Outline{Contours: [][]asset.Point{c}})
		if err != nil {
			t.Fatal(err)
		}
		bounds := s.Bounds()
		length, thickness := float64(bounds.Max.X-bounds.Min.X)/64, float64(bounds.Max.Y-bounds.Min.Y)/64
		if i == 1 {
			length, thickness = thickness, length
		}
		if math.Abs(thickness-315) > 1 || math.Abs(length-[]float64{24, 30.5}[i]*315/6.5) > 1 {
			t.Errorf("bar %d dimensions %g x %g", i, length, thickness)
		}
	}
}
