package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"image"
	"image/color"
	"math"
	"os"
	"strings"
	"testing"
	"unicode/utf8"
)

func TestMeasuredBoard(t *testing.T) {
	var l Layout
	if err := asset.ReadJSON("../../assets/layout/stars.json", &l); err != nil {
		t.Fatal(err)
	}
	if err := validate(l); err != nil {
		t.Fatal(err)
	}
	if len(l.Keys) != 84 {
		t.Fatal(len(l.Keys))
	}
	n := 0
	labels := map[string]string{}
	ids := map[string]bool{}
	for _, k := range l.Keys {
		labels[k.ID] = label(k)
		for _, g := range k.Legends {
			ids[g.ID] = true
			n++
		}
	}
	if n != 265 || len(ids) != 49 || labels["MULTI_FUNC"] != "MULTI\nFUNC" || labels["NUM_1"] != "1↖" {
		t.Fatal(n, len(ids), labels)
	}
}

func TestSharedLine(t *testing.T) {
	// Two wide glyphs surround a narrow stroke. A stray bright column must
	// not independently expand the stroke.
	tex := image.NewGray(image.Rect(0, 0, 14, 20))
	for i := range tex.Pix {
		tex.Pix[i] = 255
	}
	mask := image.NewGray(image.Rect(0, 0, 50, 30))
	wide := asset.Glyph{Rect: [4]int{0, 0, 14, 20}}
	narrow := asset.Glyph{Rect: [4]int{0, 0, 3, 20}}
	for _, x := range []int{4, 22, 29} {
		w := 14
		if x == 22 {
			w = 4
		}
		for y := 5; y < 25; y++ {
			for j := x; j < x+w; j++ {
				mask.SetGray(j, y, color.Gray{255})
			}
		}
	}
	boxes, err := register(mask, tex, []asset.Glyph{wide, narrow, wide})
	if err != nil {
		t.Fatal(err)
	}
	a, b, c := boxes[0], boxes[1], boxes[2]
	if a.y != b.y || b.y != c.y || a.h != b.h || b.h != c.h || math.Abs(b.w/b.h*20/3-1) > .060001 || math.Abs((b.x-a.x-a.w)-(c.x-b.x-b.w)) > 1e-6 {
		t.Fatal(boxes)
	}
	if _, err := register(image.NewGray(mask.Bounds()), tex, []asset.Glyph{wide}); err == nil {
		t.Fatal("accepted empty mask")
	}
}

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
	if err := asset.ReadJSON("../../generated/fonts/stars.json", &l); err != nil {
		t.Fatal(err)
	}
	for _, k := range l.Keys {
		if len(k.Legends) == 0 {
			continue
		}
		check := func(glyphs []Legend, d int) {
			lo, hi := math.Inf(1), math.Inf(-1)
			for _, g := range glyphs {
				lo = math.Min(lo, g.InkCenter[d]-g.InkSize[d]/2)
				hi = math.Max(hi, g.InkCenter[d]+g.InkSize[d]/2)
			}
			if math.Abs(lo+hi-k.Size[d]) > 1e-8 {
				t.Errorf("%s off center on axis %d", k.ID, d)
			}
		}
		check(k.Legends, 1)
		if strings.HasPrefix(k.ID, "NUM_") {
			check(k.Legends, 0)
			continue
		}
		line := k.Legends
		for _, row := range strings.Split(label(k), "\n") {
			n := utf8.RuneCountInString(row)
			check(line[:n], 0)
			for i := 1; i < n; i++ {
				a, b := line[i-1], line[i]
				gap := b.InkCenter[0] - a.InkCenter[0] - (a.InkSize[0]+b.InkSize[0])/2
				if math.Abs(gap-.018) > 1e-8 || a.InkCenter[1] != b.InkCenter[1] || a.InkSize[1] != b.InkSize[1] {
					t.Error(k.ID, "inconsistent line")
				}
			}
			line = line[n:]
		}
	}
}

func TestKeypadTranslation(t *testing.T) {
	k := Key{ID: "NUM_1", Size: [2]float64{1, 1}, Legends: []Legend{
		{ID: "U+2196", InkCenter: [2]float64{.3, .4}, InkSize: [2]float64{.2, .2}},
		{ID: "U+0031", InkCenter: [2]float64{.51, .59}, InkSize: [2]float64{.09, .23}},
	}}
	centerCrown(&k, asset.Atlas{})
	for d, want := range []float64{.21, .19} {
		if math.Abs(k.Legends[1].InkCenter[d]-k.Legends[0].InkCenter[d]-want) > 1e-8 {
			t.Fatal("keypad components moved independently")
		}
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
