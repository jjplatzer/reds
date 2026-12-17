package main

import (
	"fmt"
	"image"
	"image/color"
	"math"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/photo"
)

type box struct{ x, y, w, h float64 }

// Map photo pixel centers to the actual packed atlas, keeping fractional
// placement until sampling. Rounding a four-pixel I would bias its width.
func overlap(mask, tex *image.Gray, g asset.Glyph, b box) (hit, ink int) {
	for y := int(math.Ceil(b.y - .5)); float64(y)+.5 < b.y+b.h; y++ {
		ty := g.Rect[1] + int((float64(y)+.5-b.y)*float64(g.Rect[3])/b.h)
		for x := int(math.Ceil(b.x - .5)); float64(x)+.5 < b.x+b.w; x++ {
			tx := g.Rect[0] + int((float64(x)+.5-b.x)*float64(g.Rect[2])/b.w)
			if tex.GrayAt(tx, ty).Y > 127 {
				ink++
				if mask.GrayAt(x, y).Y > 127 {
					hit++
				}
			}
		}
	}
	return
}

func count(m *image.Gray, r image.Rectangle) int {
	n := 0
	for y := r.Min.Y; y < r.Max.Y; y++ {
		for x := r.Min.X; x < r.Max.X; x++ {
			if m.GrayAt(x, y).Y > 127 {
				n++
			}
		}
	}
	return n
}

// Search a single line transform. Tracking is shared by every pair and
// horizontal compression is penalized even when it would improve raw IoU.
func register(mask, tex *image.Gray, glyphs []asset.Glyph) ([]box, error) {
	var bounds image.Rectangle
	for _, c := range photo.Components(mask, 18) {
		if c.Box.Dy() >= 6 {
			bounds = bounds.Union(c.Box)
		}
	}
	if bounds.Empty() {
		return nil, fmt.Errorf("empty photo mask %v", mask.Bounds())
	}
	target := count(mask, mask.Bounds())
	cx, cy := float64(bounds.Min.X+bounds.Max.X)/2, float64(bounds.Min.Y+bounds.Max.Y)/2
	total := 0.
	for _, g := range glyphs {
		total += float64(g.Rect[2]) / float64(g.Rect[3])
	}
	best := math.Inf(-1)
	result := make([]box, len(glyphs))
	trial := make([]box, len(glyphs))
	for dh := -5; dh <= 4; dh++ {
		height := float64(bounds.Dy() + dh)
		if height < 5 {
			continue
		}
		for stretch := -3; stretch <= 3; stretch++ {
			if len(glyphs) == 1 && stretch != 0 {
				continue
			}
			factor := 1 + .02*float64(stretch)
			width := height * factor * total
			gaps := float64(len(glyphs) - 1)
			for gap := 1.; gap <= 9; gap += .5 {
				if gaps == 0 && gap > 1 {
					break
				}
				span := width + gap*gaps
				if gaps > 0 && math.Abs(span-float64(bounds.Dx())) > 9 {
					continue
				}
				for dx := -2; dx <= 2; dx++ {
					for dy := -2; dy <= 2; dy++ {
						x := cx + float64(dx) - span/2
						y := cy + float64(dy) - height/2
						hits, ink := 0, 0
						for i, g := range glyphs {
							w := height * factor * float64(g.Rect[2]) / float64(g.Rect[3])
							trial[i] = box{x, y, w, height}
							a, b := overlap(mask, tex, g, trial[i])
							hits += a
							ink += b
							x += w + gap
						}
						score := float64(hits)/float64(target+ink-hits) - 4*math.Pow(factor-1, 2)
						if score > best {
							best = score
							copy(result, trial)
						}
					}
				}
			}
		}
	}
	if best <= 0 {
		return nil, fmt.Errorf("no line fit at %v", bounds)
	}
	return result, nil
}
func threshold(im image.Image, r image.Rectangle, light bool, t uint8) *image.Gray {
	r = r.Intersect(im.Bounds())
	m := image.NewGray(r)
	for y := r.Min.Y; y < r.Max.Y; y++ {
		for x := r.Min.X; x < r.Max.X; x++ {
			v := color.GrayModel.Convert(im.At(x, y)).(color.Gray).Y
			if (light && v >= t) || (!light && v <= t) {
				m.SetGray(x, y, color.Gray{255})
			}
		}
	}
	return m
}
