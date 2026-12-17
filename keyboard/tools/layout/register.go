package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/photo"
	"image"
	"image/color"
	"math"
)

// Small bounded search minimizes binary-mask mismatch against actual atlas ink.
func register(m *image.Gray, t image.Image, g asset.Glyph, b image.Rectangle) (image.Rectangle, float64) {
	best := b
	score := iou(m, t, g, b)
	for dy := -2; dy <= 2; dy++ {
		for dx := -2; dx <= 2; dx++ {
			for dw := -1; dw <= 1; dw++ {
				for dh := -1; dh <= 1; dh++ {
					q := image.Rect(b.Min.X+dx, b.Min.Y+dy, b.Max.X+dx+dw, b.Max.Y+dy+dh)
					if q.Empty() || !q.In(m.Bounds()) {
						continue
					}
					v := iou(m, t, g, q)
					if v > score {
						score = v
						best = q
					}
				}
			}
		}
	}
	return best, score
}
func iou(m *image.Gray, t image.Image, g asset.Glyph, b image.Rectangle) float64 {
	r := b.Inset(-3).Intersect(m.Bounds())
	a, u := 0, 0
	for y := r.Min.Y; y < r.Max.Y; y++ {
		for x := r.Min.X; x < r.Max.X; x++ {
			target := m.GrayAt(x, y).Y > 127
			pred := false
			if image.Pt(x, y).In(b) {
				tx := g.Rect[0] + (x-b.Min.X)*g.Rect[2]/b.Dx()
				ty := g.Rect[1] + (y-b.Min.Y)*g.Rect[3]/b.Dy()
				pred = color.GrayModel.Convert(t.At(tx, ty)).(color.Gray).Y > 127
			}
			if target || pred {
				u++
			}
			if target && pred {
				a++
			}
		}
	}
	if u == 0 {
		return 0
	}
	return float64(a) / float64(u)
}

// A threshold can split one worn legend into several small islands. For
// implausible boxes fit the whole word to the photographed ink envelope,
// sharing a baseline and using the selected atlas for relative widths.
func word(im image.Image, region image.Rectangle, chars []rune, a asset.Atlas) (*image.Gray, []image.Rectangle) {
	m := threshold(im, region, true, 170)
	var bounds image.Rectangle
	for _, c := range photo.Components(m, 12) {
		if c.Box.Dy() >= 10 {
			bounds = bounds.Union(c.Box)
		}
	}
	if bounds.Empty() {
		return nil, nil
	}
	total := 0.
	widths := make([]float64, len(chars))
	for i, r := range chars {
		g := a.Glyphs[asset.ID(r)]
		widths[i] = float64(g.Rect[2]) / float64(g.Rect[3])
		total += widths[i]
	}
	gap := float64(bounds.Dy()) * .09
	scale := (float64(bounds.Dx()) - gap*float64(len(chars)-1)) / total
	if scale <= 0 {
		return nil, nil
	}
	var boxes []image.Rectangle
	x := float64(bounds.Min.X)
	for _, w := range widths {
		right := x + w*scale
		boxes = append(boxes, image.Rect(int(math.Round(x)), bounds.Min.Y, int(math.Round(right)), bounds.Max.Y))
		x = right + gap
	}
	return m, boxes
}
