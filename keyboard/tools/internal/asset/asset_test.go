package asset

import (
	"image"
	"image/color"
	"reflect"
	"testing"
)

func TestInventory(t *testing.T) {
	seen := map[string]bool{}
	heavy, medium := 0, 0
	for _, r := range Inventory {
		id := ID(r)
		if seen[id] {
			t.Fatal(id)
		}
		seen[id] = true
		if Weight(r) == "ExtraHeavy" {
			heavy++
		} else {
			medium++
		}
	}
	if heavy != 45 || medium != 4 {
		t.Fatalf("%d %d", heavy, medium)
	}
	if ID('↖') != "U+2196" {
		t.Fatal("wrong unicode id")
	}
}
func TestPack(t *testing.T) {
	m := image.NewGray(image.Rect(3, 4, 8, 11))
	for y := 4; y < 11; y++ {
		for x := 3; x < 8; x++ {
			m.SetGray(x, y, color.Gray{255})
		}
	}
	items := []Bitmap{{ID: "U+0042", Mask: m}, {ID: "U+0041", Mask: m}}
	a, meta, e := Pack(items, 32, 2)
	if e != nil {
		t.Fatal(e)
	}
	b, meta2, e := Pack([]Bitmap{items[1], items[0]}, 32, 2)
	if e != nil || !reflect.DeepEqual(meta, meta2) || !reflect.DeepEqual(a.Pix, b.Pix) {
		t.Fatal("nondeterministic pack")
	}
	for _, g := range meta {
		x, y, w, h := g.Rect[0], g.Rect[1], g.Rect[2], g.Rect[3]
		if w != 5 || h != 7 || a.GrayAt(x, y).Y != 255 || a.GrayAt(x-1, y).Y != 0 || a.GrayAt(x+w, y).Y != 0 {
			t.Fatal("bad mask or padding")
		}
	}
	if _, _, e = Pack(items, 8, 2); e == nil {
		t.Fatal("expected overflow")
	}
}
