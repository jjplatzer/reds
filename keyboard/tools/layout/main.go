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
	Key    string   `json:"key"`
	Glyph  string   `json:"glyph"`
	Method string   `json:"method"`
	IoU    *float64 `json:"iou,omitempty"`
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
	atlasPath := flag.String("atlas", "", "optional gorton.json (enables mask IoU and registration)")
	measurePath := flag.String("measurements", "", "photo measurements JSON")
	flag.Parse()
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
	var texture image.Image
	if *atlasPath != "" {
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
	fallback := 0
	for index, k := range l.Keys {
		text := label(k)
		x0, y0 := k.Position[0]+ox, k.Position[1]+oy
		light := len(k.Legends) > 0 && k.Legends[0].Color == "white"
		ink := "charcoal"
		if light {
			ink = "white"
		}
		seed := k.Legends
		k.Legends = []Legend{}
		var add = func(r rune, b image.Rectangle, method string, mask *image.Gray) {
			if b.Empty() {
				return
			}
			var score *float64
			if texture != nil && mask != nil {
				if g, ok := atlas.Glyphs[asset.ID(r)]; ok {
					var v float64
					b, v = register(mask, texture, g, b)
					score = &v // position adjustment applied below using returned rectangle
				}
			}
			u, v := photo.Units(b.Min), photo.Units(b.Max)
			k.Legends = append(k.Legends, Legend{asset.ID(r), [2]float64{(u[0]+v[0])/2 - x0, (u[1]+v[1])/2 - y0}, [2]float64{v[0] - u[0], v[1] - u[1]}, ink})
			report = append(report, Report{k.ID, asset.ID(r), method, score})
			if method == "fallback" {
				fallback++
			}
		}
		// Keep the original measured symbol placement, isolate digits separately.
		rr := []rune(text)
		if len(rr) == 2 && isArrow(rr[1]) {
			q := m.Measurements[asset.ID(rr[1])].Bounds
			ab := photo.Box(x0+q[0], y0+q[1], q[2]-q[0], q[3]-q[1])
			add(rr[1], ab, "v4-symbol-fit", nil)
			// Restrict each digit to a manually calibrated local window; the
			// blue key bevel otherwise looks like dark ink on the left edge.
			c := seed[1].InkCenter
			r := photo.Box(x0+c[0]-.17, y0+c[1]-.17, .34, .34)
			mask := threshold(im, r, false, 95)
			for y := ab.Min.Y; y < ab.Max.Y; y++ {
				for x := ab.Min.X; x < ab.Max.X; x++ {
					if image.Pt(x, y).In(mask.Bounds()) {
						mask.SetGray(x, y, color.Gray{})
					}
				}
			}
			b, ok := one(mask)
			method := "segmented"
			if !ok || b.Dy() < 12 || b.Dx() > 40 || b.Dy() > 45 {
				b = photo.Box(x0+c[0]-.09, y0+c[1]-.12, .18, .24)
				method = "fallback"
			}
			add(rr[0], b, method, mask)
		} else if len(rr) == 1 && (rr[0] == '△' || rr[0] == '*') {
			q := m.Measurements[asset.ID(rr[0])].Bounds
			add(rr[0], photo.Box(x0+q[0], y0+q[1], q[2]-q[0], q[3]-q[1]), "v4-symbol-fit", nil)
		} else if text != "" {
			lines := strings.Split(text, "\n")
			for j, line := range lines {
				// Near-overhead photograph: top-face projections drift slightly by row.
				center := .46 + .028*math.Max(0, y0)
				if y0 < -1.1 {
					center = .43
				}
				if y0 < 0 && y0 > -1.1 {
					center = .47
				}
				half := .19
				if len(lines) == 2 {
					center += (float64(j) - .5) * .23
					half = .12
				}
				w := k.Size[0] - .20
				x := x0 + .10
				if k.Size[0] > 1 {
					w = math.Min(k.Size[0]-.20, float64(len(line))*.28+.35)
					x = x0 + (k.Size[0]-w)/2
				}
				region := photo.Box(x, y0+center-half, w, 2*half)
				chars := []rune(line)
				mask, boxes, ok := extract(im, region, light, chars)
				method := "segmented"
				if !ok {
					pm, pb, pok := projected(im, region, light, chars)
					if pok {
						mask, boxes, ok = pm, pb, pok
						method = "projection-split"
					}
				}
				if !ok {
					method = "fallback"
					boxes = make([]image.Rectangle, len(chars))
					cw := math.Min(.16, (k.Size[0]-.25)/float64(len(chars)))
					for n := range chars {
						boxes[n] = photo.Box(x0+k.Size[0]/2+(float64(n)-float64(len(chars))/2)*cw, y0+center-.10, cw*.83, .20)
					}
				}
				if texture != nil && light && len(chars) > 1 {
					for i, b := range boxes {
						if b.Dy() < 22 || (b.Dx() < 10 && chars[i] != 'I' && chars[i] != '1') {
							if m, bb := word(im, region, chars, atlas); m != nil {
								mask, boxes, method = m, bb, "word-fit"
							}
							break
						}
					}
				}
				for n, r := range chars {
					add(r, boxes[n], method, mask)
				}
			}
		}
		l.Keys[index] = k
	}
	if e := validate(l); e != nil {
		return e
	}
	if len(l.Keys) != 84 {
		return fmt.Errorf("expected 84 keys")
	}
	if e = asset.WriteJSON(filepath.Join(*out, "stars.json"), l); e != nil {
		return e
	}
	if e = asset.WriteJSON(filepath.Join(*out, "layout-fit.json"), report); e != nil {
		return e
	}
	if texture != nil {
		if e = writePreview(*out, l, atlas, texture); e != nil {
			return e
		}
	}
	ri := 0
	for _, k := range l.Keys {
		x, y := k.Position[0]+ox, k.Position[1]+oy
		photo.Stroke(im, photo.Box(x, y, k.Size[0], k.Size[1]), color.NRGBA{0, 220, 220, 255})
		for _, g := range k.Legends {
			c := color.NRGBA{255, 80, 30, 255}
			switch report[ri].Method {
			case "projection-split":
				c = color.NRGBA{240, 40, 220, 255}
			case "v4-symbol-fit":
				c = color.NRGBA{30, 245, 80, 255}
			case "fallback":
				c = color.NRGBA{255, 0, 0, 255}
			}
			ri++
			photo.Stroke(im, photo.Box(x+g.InkCenter[0]-g.InkSize[0]/2, y+g.InkCenter[1]-g.InkSize[1]/2, g.InkSize[0], g.InkSize[1]), c)
		}
	}
	if e = asset.PNG(filepath.Join(*out, "layout-overlay.png"), im); e != nil {
		return e
	}
	fmt.Printf("%d keys, %d legends, %d fallback placements (review overlay)\n", len(l.Keys), len(report), fallback)
	return nil
}
