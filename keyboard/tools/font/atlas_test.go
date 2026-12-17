package main

import (
	"image"
	"os"
	"testing"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

// Exercise the actual FontForge output when running make test.
func TestGeneratedAtlas(t *testing.T) {
	const dir = "../../generated/fonts/"
	var a asset.Atlas
	if err := asset.ReadJSON(dir+"gorton.json", &a); os.IsNotExist(err) {
		t.Skip("run make test in keyboard to generate the atlas")
	} else if err != nil {
		t.Fatal(err)
	}
	pixels, err := os.ReadFile(dir + a.Texture)
	w, h := a.Size[0], a.Size[1]
	if err != nil || len(pixels) != w*h || a.Format != "R8Unorm" || len(a.Glyphs) != 49 {
		t.Fatalf("invalid atlas %v %v", a.Size, err)
	}
	var used []image.Rectangle
	for _, r := range asset.Inventory {
		id := asset.ID(r)
		g := a.Glyphs[id]
		weight := g.Weight
		if weight == "" {
			weight = a.DefaultWeight
		}
		if weight != asset.Weight(r) {
			t.Errorf("%s weight %s", id, weight)
		}
		x, y := g.Rect[0], g.Rect[1]
		rect := image.Rect(x, y, x+g.Rect[2], y+g.Rect[3])
		if rect.Empty() || !rect.In(image.Rect(0, 0, w, h)) {
			t.Fatal(id, rect)
		}
		for _, other := range used {
			if rect.Overlaps(other) {
				t.Fatal(id, rect, other)
			}
		}
		used = append(used, rect)
		var ink byte
		for j := rect.Min.Y; j < rect.Max.Y; j++ {
			for _, p := range pixels[j*w+x : j*w+rect.Max.X] {
				ink |= p
			}
		}
		if ink == 0 {
			t.Error(id, "empty ink")
		}
	}
}
