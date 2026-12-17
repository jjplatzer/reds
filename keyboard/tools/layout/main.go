// Command layout measures the known STARS key legends from the reference photo.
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
	"strings"
)

type Legend struct {
	ID        string     `json:"id"`
	InkCenter [2]float64 `json:"inkCenter"`
	InkSize   [2]float64 `json:"inkSize"`
	Color     string     `json:"color"`
}
type Key struct {
	ID       string     `json:"id"`
	Position [2]float64 `json:"position"`
	Size     [2]float64 `json:"size"`
	Material string     `json:"material"`
	Legends  []Legend   `json:"legends"`
}
type Layout struct {
	PhotoOrigin [2]float64 `json:"photoOrigin"`
	Version     int        `json:"version"`
	Name        string     `json:"name"`
	Units       string     `json:"units"`
	Enclosure   struct {
		Size [2]float64 `json:"size"`
	} `json:"enclosure"`
	Rotary struct {
		Position [2]float64 `json:"position"`
		Size     [2]float64 `json:"size"`
	} `json:"rotary"`
	Keys []Key `json:"keys"`
}
type Report struct {
	Key        string  `json:"key"`
	Glyph      string  `json:"glyph"`
	IoU        float64 `json:"iou"`
	Distortion float64 `json:"aspectDistortion"`
}
type measure struct {
	Measurements map[string]struct {
		Bounds [4]float64 `json:"ink_bounds_in_key"`
	} `json:"measurements"`
}

func main() {
	if e := run(); e != nil {
		fmt.Fprintln(os.Stderr, e)
		os.Exit(1)
	}
}
func run() error {
	root := flag.String("root", "..", "keyboard directory")
	path := flag.String("image", "", "original reference photo")
	out := flag.String("out", "", "layout output directory")
	atlasPath := flag.String("atlas", "", "packed atlas metadata")
	measurePath := flag.String("measurements", "", "photo measurements JSON")
	reflow := flag.Bool("reflow", false, "apply atlas metrics to the centered board without a photograph")
	flag.Parse()
	if *reflow {
		return reflowBoard(*root, *atlasPath, *out)
	}
	if *path == "" {
		return fmt.Errorf("-image is required")
	}
	if *out == "" {
		*out = filepath.Join(*root, "generated/diagnostics")
	}
	if *measurePath == "" {
		*measurePath = filepath.Join(*root, "assets/fonts/measurements.json")
	}
	var m measure
	if e := asset.ReadJSON(*measurePath, &m); e != nil {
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
	var atlas asset.Atlas
	var texture *image.Gray
	if *atlasPath == "" {
		return fmt.Errorf("-atlas required")
	}
	if e = asset.ReadJSON(*atlasPath, &atlas); e != nil {
		return e
	}
	pixels, e := os.ReadFile(filepath.Join(filepath.Dir(*atlasPath), atlas.Texture))
	if e != nil {
		return e
	}
	w, h := atlas.Size[0], atlas.Size[1]
	if atlas.Format != "R8Unorm" || w < 1 || h < 1 || w > 2048 || h > 2048 || len(pixels) != w*h {
		return fmt.Errorf("atlas image and metadata dimensions differ")
	}
	texture = &image.Gray{Pix: pixels, Stride: w, Rect: image.Rect(0, 0, w, h)}
	for _, r := range asset.Inventory {
		g, ok := atlas.Glyphs[asset.ID(r)]
		if !ok || g.Rect[2] <= 0 || g.Rect[3] <= 0 || !image.Rect(g.Rect[0], g.Rect[1], g.Rect[0]+g.Rect[2], g.Rect[1]+g.Rect[3]).In(texture.Bounds()) {
			return fmt.Errorf("missing or invalid atlas glyph %s", asset.ID(r))
		}
	}
	var l Layout
	if e := asset.ReadJSON(filepath.Join(*root, "assets/layout/stars.json"), &l); e != nil {
		return e
	}
	if e := validate(l); e != nil {
		return e
	}
	origin := l.PhotoOrigin
	ox, oy := -origin[0], -origin[1]
	var report []Report
	comparison := image.NewNRGBA(im.Bounds())
	for index, k := range l.Keys {
		text := label(k)
		if text == "" {
			continue
		}
		x, y := k.Position[0]+ox, k.Position[1]+oy
		origin := photo.Box(x, y, 1, 1).Min
		light := k.Legends[0].Color == "white"
		ink := k.Legends[0].Color
		k.Legends = []Legend{}
		fit := func(line string, mask *image.Gray) error {
			var glyphs []asset.Glyph
			for _, r := range line {
				glyphs = append(glyphs, atlas.Glyphs[asset.ID(r)])
			}
			boxes, err := register(mask, texture, glyphs)
			if err != nil {
				return fmt.Errorf("%s %q: %w", k.ID, line, err)
			}
			// Partition at the midpoint of each inter-letter gap. Count all missed
			// target ink, including pixels outside the predicted glyph rectangle.
			r := mask.Bounds()
			for i, ch := range []rune(line) {
				b, g := boxes[i], glyphs[i]
				r.Max.X = mask.Bounds().Max.X
				if i+1 < len(boxes) {
					r.Max.X = int(math.Round((b.x + b.w + boxes[i+1].x) / 2))
				}
				hit, n := overlap(mask, texture, g, b)
				score := float64(hit) / float64(n+count(mask, r)-hit)
				distortion := b.w/b.h*float64(g.Rect[3])/float64(g.Rect[2]) - 1
				if math.IsNaN(score) || score < .40 || math.Abs(distortion) > .060001 {
					return fmt.Errorf("%s %s poor registration (IoU %.3f, distortion %.3f)", k.ID, asset.ID(ch), score, distortion)
				}
				report = append(report, Report{k.ID, asset.ID(ch), score, distortion})
				compareInk(comparison, mask, texture, g, b, r)
				r.Min.X = r.Max.X
				center := [2]float64{(b.x + b.w/2 - float64(origin.X)) / photo.Pitch, (b.y + b.h/2 - float64(origin.Y)) / photo.Pitch}
				k.Legends = append(k.Legends, Legend{asset.ID(ch), center, [2]float64{b.w / photo.Pitch, b.h / photo.Pitch}, ink})
			}
			return nil
		}
		symbol := func(ch rune) image.Rectangle {
			q := m.Measurements[asset.ID(ch)].Bounds
			return photo.Box(x+q[0], y+q[1], q[2]-q[0], q[3]-q[1])
		}
		rr := []rune(text)
		if len(rr) == 2 && isArrow(rr[1]) {
			ab := symbol(rr[1])
			if e := fit(string(rr[1]), photo.Mask(im, ab, false)); e != nil {
				return e
			}
			// Use a fixed crop of the blue face so re-registration is independent
			// of the previous digit's fit. Exclude the measured arrow footprint.
			region := photo.Box(x+.31, y+.30, .46, .51)
			if rr[0] == '1' {
				region = symbol(rr[0]).Inset(-2)
			}
			mask := threshold(im, region, false, 95)
			for p := ab.Min.Y; p < ab.Max.Y; p++ {
				for q := ab.Min.X; q < ab.Max.X; q++ {
					mask.SetGray(q, p, color.Gray{})
				}
			}
			if e := fit(string(rr[0]), mask); e != nil {
				return e
			}
		} else if len(rr) == 1 && (rr[0] == '△' || rr[0] == '*' || rr[0] == '•') {
			if e := fit(text, photo.Mask(im, symbol(rr[0]).Inset(-4), false)); e != nil {
				return e
			}
		} else {
			lines := strings.Split(text, "\n")
			center := .48 + .028*math.Max(0, y)
			if y < -1.1 {
				center = .44
			}
			width := math.Min(k.Size[0]-.20, float64(len(rr))*.28+.35)
			if k.Material == "blue" {
				width = .46
			}
			left := x + (k.Size[0]-width)/2
			region := photo.Box(left, y+center-.27, width, .54)
			t := uint8(115)
			if light {
				t = 175
			}
			if k.Material == "blue" {
				t = 95
			}
			mask := threshold(im, region, light, t)
			if len(lines) == 1 {
				if e := fit(text, mask); e != nil {
					return e
				}
			} else {
				// Locate the whitespace valley rather than clipping descenders or
				// the second row to a nominal key-pitch boundary.
				mid := (region.Min.Y + region.Max.Y) / 2
				split, least := mid, math.MaxInt
				for j := mid - 8; j <= mid+8; j++ {
					cost := count(mask, image.Rect(region.Min.X, j, region.Max.X, j+1))*10 + int(math.Abs(float64(j-mid)))
					if cost < least {
						least, split = cost, j
					}
				}
				for i, line := range lines {
					r := region
					if i == 0 {
						r.Max.Y = split
					} else {
						r.Min.Y = split
					}
					if e := fit(line, mask.SubImage(r).(*image.Gray)); e != nil {
						return e
					}
				}
			}
		}
		l.Keys[index] = k
	}
	if e := validate(l); e != nil {
		return e
	}
	if len(l.Keys) != 84 || len(report) != 265 {
		return fmt.Errorf("expected 84 keys and 265 placements")
	}
	if e = asset.WriteJSON(filepath.Join(*out, "layout-fit.json"), report); e != nil {
		return e
	}
	if e = asset.PNG(filepath.Join(*out, "ink-comparison.png"), comparison); e != nil {
		return e
	}
	ri := 0
	for _, k := range l.Keys {
		x, y := k.Position[0]+ox, k.Position[1]+oy
		photo.Stroke(im, photo.Box(x, y, k.Size[0], k.Size[1]), color.NRGBA{0, 220, 220, 255})
		for _, g := range k.Legends {
			c := color.NRGBA{255, 80, 30, 255}
			if report[ri].IoU >= .7 {
				c = color.NRGBA{30, 245, 80, 255}
			}
			ri++
			photo.Stroke(im, photo.Box(x+g.InkCenter[0]-g.InkSize[0]/2, y+g.InkCenter[1]-g.InkSize[1]/2, g.InkSize[0], g.InkSize[1]), c)
		}
	}
	if e = asset.PNG(filepath.Join(*out, "layout-overlay.png"), im); e != nil {
		return e
	}
	// Keep the photo-fit diagnostics separate from the centered trial.
	for i := range l.Keys {
		centerCrown(&l.Keys[i], atlas)
	}
	if e := validate(l); e != nil {
		return e
	}
	if e = asset.WriteJSON(filepath.Join(*out, "stars.json"), l); e != nil {
		return e
	}
	if e = writePreview(*out, l, atlas, texture); e != nil {
		return e
	}
	fmt.Printf("%d keys, %d legends (review layout-fit.json)\n", len(l.Keys), len(report))
	return nil
}
