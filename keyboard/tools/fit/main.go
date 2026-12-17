// Command fit estimates numeral and bullet strokes and checks registered
// contours against the original photograph at the selected weight.
package main

import (
	"flag"
	"fmt"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/photo"
	"image"
	"image/color"
	"math"
	"os"
	"path/filepath"
	"sort"
)

type Result struct {
	ID     string     `json:"id"`
	Before float64    `json:"beforeIoU"`
	After  float64    `json:"afterIoU"`
	Bounds [4]float64 `json:"boundsInKey"`
	Scale  [2]float64 `json:"scale"`
}

func main() {
	if e := run(); e != nil {
		fmt.Fprintln(os.Stderr, e)
		os.Exit(1)
	}
}
func run() error {
	root := flag.String("root", "..", "keyboard directory")
	path := flag.String("image", "", "reference photo PNG/JPEG")
	out := flag.String("out", "", "report directory")
	refine := flag.Bool("refine", false, "also write candidate affine-refined geometry and measurements; never modifies originals")
	flag.Parse()
	if *path == "" {
		return fmt.Errorf("-image required")
	}
	if *out == "" {
		*out = filepath.Join(*root, "generated/fit")
	}
	dir := filepath.Join(*root, "assets/fonts")
	var g asset.Geometry
	var raw map[string]any
	if e := asset.ReadJSON(filepath.Join(dir, "symbol-outlines.json"), &g); e != nil {
		return e
	}
	if e := asset.ReadJSON(filepath.Join(dir, "measurements.json"), &raw); e != nil {
		return e
	}
	src, e := asset.Load(*path)
	if e != nil {
		return e
	}
	im, e := photo.Rectify(src)
	if e != nil {
		return e
	}
	if e := fitMarks(im, *out); e != nil {
		return e
	}
	measure, ok := raw["measurements"].(map[string]any)
	if !ok {
		return fmt.Errorf("measurements missing")
	}
	var chars []string
	for ch, v := range measure {
		m, ok := v.(map[string]any)
		if !ok {
			continue
		}
		id, _ := m["codepoint"].(string)
		if _, ok := g.Weights[weight(id)][id]; ok {
			chars = append(chars, ch)
		}
	}
	sort.Strings(chars)
	var report []Result
	for _, ch := range chars {
		m := measure[ch].(map[string]any)
		id := m["codepoint"].(string)
		box, e := numbers(m["ink_bounds_in_key"], 4)
		if e != nil {
			return e
		}
		cell, e := numbers(m["key_cell_col_row"], 2)
		if e != nil {
			return e
		}
		r := photo.Box(cell[0]+box[0], cell[1]+box[1], box[2]-box[0], box[3]-box[1])
		roi := r.Inset(-4).Intersect(im.Bounds())
		mask := photo.Mask(im, roi, false)
		o := g.Weights[weight(id)][id]
		bb := bounds(o)
		initial := score(mask, o, bb, r)
		best, bs := r, initial // Bounded search, no topology changes and no unbounded image allocation.
		for dy := -2; dy <= 2; dy++ {
			for dx := -2; dx <= 2; dx++ {
				for dh := -2; dh <= 2; dh++ {
					for dw := -2; dw <= 2; dw++ {
						if id == "U+2022" && dw != dh {
							continue
						}
						q := image.Rect(r.Min.X+dx, r.Min.Y+dy, r.Max.X+dx+dw, r.Max.Y+dy+dh)
						if q.Empty() || !q.In(roi) {
							continue
						}
						v := score(mask, o, bb, q)
						if v > bs+1e-9 {
							best, bs = q, v
						}
					}
				}
			}
		}
		a, b := photo.Units(best.Min), photo.Units(best.Max)
		norm := [4]float64{a[0] - cell[0], a[1] - cell[1], b[0] - cell[0], b[1] - cell[1]}
		sx, sy := float64(best.Dx())/float64(r.Dx()), float64(best.Dy())/float64(r.Dy())
		report = append(report, Result{id, initial, bs, norm, [2]float64{sx, sy}})
		photo.Stroke(im, r, color.NRGBA{255, 80, 40, 255})
		photo.Stroke(im, best, color.NRGBA{50, 240, 100, 255})
		if *refine {
			for _, weight := range g.Weights {
				v, ok := weight[id]
				if !ok {
					continue
				}
				b := bounds(v)
				cx, cy := b[0], (b[1]+b[3])/2
				for i := range v.Contours {
					for j, p := range v.Contours[i] {
						v.Contours[i][j] = asset.Point{cx + (p[0]-cx)*sx, cy + (p[1]-cy)*sy}
					}
				}
				v.Advance += (b[2] - b[0]) * (sx - 1)
				weight[id] = v
			}
			m["ink_bounds_in_key"] = norm
			m["ink_center_in_key"] = [2]float64{(norm[0] + norm[2]) / 2, (norm[1] + norm[3]) / 2}
			m["width_px"] = (norm[2] - norm[0]) * 100
			m["height_px"] = (norm[3] - norm[1]) * 100
			m["affine_registration_iou"] = bs
			m["affine_refined"] = true
			delete(m, "rendered_heavy_iou")
			delete(m, "fit_iou")
			delete(m, "centerline_paths_photo")
			delete(m, "stroke_units")
			delete(m, "width_over_cap")
			delete(m, "height_over_cap")
		}
		fmt.Printf("%s %.3f -> %.3f\n", id, initial, bs)
	}
	if e = asset.WriteJSON(filepath.Join(*out, "fit-report.json"), report); e != nil {
		return e
	}
	if e = asset.PNG(filepath.Join(*out, "comparison.png"), im); e != nil {
		return e
	}
	if *refine {
		delete(raw, "up_arrow_check")
		delete(raw, "font_metrics")
		raw["build_method"] = "v4 contours with candidate bounded affine registration; manual review required"
		if e = asset.WriteJSON(filepath.Join(*out, "symbol-outlines.json"), g); e != nil {
			return e
		}
		return asset.WriteJSON(filepath.Join(*out, "measurements.json"), raw)
	}
	return nil
}
func numbers(v any, n int) ([]float64, error) {
	a, ok := v.([]any)
	if !ok || len(a) != n {
		return nil, fmt.Errorf("invalid measurement vector")
	}
	out := make([]float64, n)
	for i, x := range a {
		var ok bool
		out[i], ok = x.(float64)
		if !ok {
			return nil, fmt.Errorf("invalid measurement number")
		}
	}
	return out, nil
}
func bounds(o asset.Outline) [4]float64 {
	b := [4]float64{math.Inf(1), math.Inf(1), math.Inf(-1), math.Inf(-1)}
	for _, c := range o.Contours {
		for _, p := range c {
			b[0] = math.Min(b[0], p[0])
			b[1] = math.Min(b[1], p[1])
			b[2] = math.Max(b[2], p[0])
			b[3] = math.Max(b[3], p[1])
		}
	}
	return b
}

// Signed winding test preserves the triangle's hole and all other contours.
func inside(o asset.Outline, x, y float64) bool {
	w := 0
	for _, c := range o.Contours {
		if len(c) < 3 {
			continue
		}
		p := c[len(c)-1]
		for _, q := range c {
			if (p[1] <= y && q[1] > y) || (q[1] <= y && p[1] > y) {
				cross := p[0] + (y-p[1])*(q[0]-p[0])/(q[1]-p[1])
				if cross > x {
					if q[1] > p[1] {
						w++
					} else {
						w--
					}
				}
			}
			p = q
		}
	}
	return w != 0
}
func score(m *image.Gray, o asset.Outline, b [4]float64, r image.Rectangle) float64 {
	a, u := 0, 0
	roi := m.Bounds()
	for y := roi.Min.Y; y < roi.Max.Y; y++ {
		for x := roi.Min.X; x < roi.Max.X; x++ {
			target := m.GrayAt(x, y).Y > 127
			pred := false
			if image.Pt(x, y).In(r) {
				xx := b[0] + (float64(x-r.Min.X)+.5)/float64(r.Dx())*(b[2]-b[0])
				yy := b[3] - (float64(y-r.Min.Y)+.5)/float64(r.Dy())*(b[3]-b[1])
				pred = inside(o, xx, yy)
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

func weight(id string) string {
	for _, r := range asset.Inventory {
		if asset.ID(r) == id {
			return asset.Weight(r)
		}
	}
	return ""
}
