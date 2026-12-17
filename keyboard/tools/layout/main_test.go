package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"image"
	"image/color"
	"math"
	"os"
	"testing"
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
	if err := asset.ReadJSON("../../assets/layout/stars.json", &l); err != nil {
		t.Fatal(err)
	}
	for _, k := range l.Keys {
		for _, g := range k.Legends {
			r, ok := a.Glyphs[g.ID]
			if !ok || math.Abs(g.InkSize[0]/g.InkSize[1]*float64(r.Rect[3])/float64(r.Rect[2])-1) > .060001 {
				t.Errorf("%s %s distorted", k.ID, g.ID)
			}
		}
	}
}
