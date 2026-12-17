package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/photo"
	"image"
	"image/color"
	"os"
	"strings"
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
		expected := asset.Weight(r)
		if expected == "Heavy" && a.Stroke > 420 {
			expected = "ExtraHeavy"
		}
		if weight != expected {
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
		checkCounters(t, r, &image.Gray{Pix: pixels, Stride: w, Rect: image.Rect(0, 0, w, h)}, rect)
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

// Count enclosed white components at half coverage, ignoring pinholes.
func checkCounters(t *testing.T, r rune, texture *image.Gray, rect image.Rectangle) {
	t.Helper()
	n := strings.Count("ABDOPQR04689△", string(r))
	if r == 'B' || r == '8' {
		n = 2
	}
	if n == 0 {
		return
	}
	white := image.NewGray(rect)
	for y := rect.Min.Y; y < rect.Max.Y; y++ {
		for x := rect.Min.X; x < rect.Max.X; x++ {
			if texture.GrayAt(x, y).Y < 128 {
				white.SetGray(x, y, color.Gray{255})
			}
		}
	}
	got := 0
	for _, c := range photo.Components(white, 25) {
		if c.Box.In(rect.Inset(1)) {
			got++
		}
	}
	if got != n {
		t.Errorf("%s counters %d want %d", asset.ID(r), got, n)
	}
}
