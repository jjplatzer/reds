package main

import (
	"fmt"
	"image"
	"math"
	"path/filepath"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/photo"
)

// Fit in rectified pixels. Each segment has circular caps. Same-winding
// contours give a solid union at the shoulder of the numeral.
func capsule(x, y, u, v, r float64) []asset.Point {
	angle := math.Atan2(v-y, u-x)
	var path []asset.Point
	for i := 0; i <= 32; i++ {
		a := angle + math.Pi*(float64(i)/32+.5)
		path = append(path, asset.Point{x + r*math.Cos(a), y + r*math.Sin(a)})
	}
	for i := 0; i <= 32; i++ {
		a := angle + math.Pi*(float64(i)/32-.5)
		path = append(path, asset.Point{u + r*math.Cos(a), v + r*math.Sin(a)})
	}
	return path
}

// Rectified crops exclude the adjoining arrow. The crop locates the
// observation only. Fit the stem, hook reach, rise and diameter to its mask.
func fitMarks(im image.Image, dir string) error {
	var capPixels float64
	outlines := map[string]asset.Outline{}
	measurements := map[string]any{}
	for _, mark := range []struct {
		id           string
		cell, lo, hi image.Point
	}{
		{"U+0031", image.Pt(7, 2), image.Pt(69, 78), image.Pt(92, 116)},
		{"U+2022", image.Pt(9, 0), image.Pt(75, 56), image.Pt(100, 84)},
	} {
		origin := photo.Box(float64(mark.cell.X), float64(mark.cell.Y), 1, 1).Min
		mask := photo.Mask(im, image.Rectangle{Min: mark.lo, Max: mark.hi}.Add(origin), false)
		rect := asset.Ink(mask)
		if rect.Empty() {
			return fmt.Errorf("no ink for %s", mark.id)
		}
		best := -1.
		var shape asset.Outline
		consider := func(contours ...[]asset.Point) {
			o := asset.Outline{Contours: contours}
			v := score(mask, o, bounds(o), rect)
			if v > best {
				best, shape = v, o
			}
		}
		if mark.id == "U+2022" {
			consider(capsule(0, 0, 0, 0, 1))
		} else {
			for reach := 5.; reach <= 10; reach += .5 {
				for rise := 2.; rise <= 7; rise += .5 {
					for radius := 2.; radius <= 3.5; radius += .25 {
						top := float64(rect.Dy()) - radius
						consider(capsule(0, radius, 0, top, radius), capsule(0, top, -reach, top-rise, radius))
					}
				}
			}
		}
		if best < .75 {
			return fmt.Errorf("%s low stroke IoU %.3f", mark.id, best)
		}
		// Match the native Heavy cap height (2520 centerline plus 420 stroke).
		b := bounds(shape)
		if mark.id == "U+0031" {
			capPixels = float64(rect.Dy())
		}
		scale := 2940 / (b[3] - b[1])
		if mark.id == "U+2022" {
			scale *= float64(rect.Dx()+rect.Dy()) / 2 / capPixels
			// Preserve the centerline diameter when switching from Heavy to Medium.
			scale -= (420 - 315) / (b[3] - b[1])
		}
		for _, c := range shape.Contours {
			for i, p := range c {
				c[i] = asset.Point{math.Round(210 + (p[0]-b[0])*scale), math.Round(-210 + (p[1]-b[1])*scale)}
			}
		}
		shape.LeftBearing = 210
		shape.Advance = math.Round((b[2]-b[0])*scale) + 420
		outlines[mark.id] = shape
		r := rect.Sub(origin)
		measurements[mark.id] = map[string]any{"codepoint": mark.id, "key_cell_col_row": [2]int{mark.cell.X, mark.cell.Y}, "ink_bounds_in_key": [4]float64{float64(r.Min.X) / photo.Pitch, float64(r.Min.Y) / photo.Pitch, float64(r.Max.X) / photo.Pitch, float64(r.Max.Y) / photo.Pitch}, "fit_iou": best}
		fmt.Println(mark.id, r, best)
	}
	if err := asset.WriteJSON(filepath.Join(dir, "marks.json"), outlines); err != nil {
		return err
	}
	return asset.WriteJSON(filepath.Join(dir, "mark-measurements.json"), measurements)
}
