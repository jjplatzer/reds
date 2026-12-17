package main

import (
	"fmt"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"golang.org/x/image/font"
	"golang.org/x/image/font/sfnt"
	"golang.org/x/image/math/fixed"
	"golang.org/x/image/vector"
	"image"
	"image/color"
	"math"
	"os"
)

type face struct {
	f *sfnt.Font
	b sfnt.Buffer
}

func load(p string) (*face, error) {
	b, e := os.ReadFile(p)
	if e != nil {
		return nil, e
	}
	f, e := sfnt.Parse(b)
	if e != nil {
		return nil, e
	}
	return &face{f: f}, nil
}
func (f *face) glyph(r rune) (sfnt.Segments, float64, error) {
	i, e := f.f.GlyphIndex(&f.b, r)
	if e != nil {
		return nil, 0, e
	}
	if i == 0 {
		return nil, 0, fmt.Errorf("missing %s", asset.ID(r))
	}
	ppem := fixed.I(int(f.f.UnitsPerEm()))
	a, e := f.f.GlyphAdvance(&f.b, i, ppem, font.HintingNone)
	if e != nil {
		return nil, 0, e
	}
	s, e := f.f.LoadGlyph(&f.b, i, ppem, nil)
	return s, float64(a) / 64, e
}

// All outlines are in font units with Y down. Custom contours use Y up in JSON.
func custom(o asset.Outline) (sfnt.Segments, error) {
	var s sfnt.Segments
	for _, c := range o.Contours {
		if len(c) < 3 {
			return nil, fmt.Errorf("degenerate contour")
		}
		for j, p := range c {
			op := sfnt.SegmentOpLineTo
			if j == 0 {
				op = sfnt.SegmentOpMoveTo
			}
			s = append(s, sfnt.Segment{Op: op, Args: [3]fixed.Point26_6{{X: fixed.Int26_6(math.Round(p[0] * 64)), Y: fixed.Int26_6(math.Round(-p[1] * 64))}}})
		}
	}
	return s, nil
}
func raster(s sfnt.Segments, scale float64) (*image.Gray, [4]float64, error) {
	if len(s) == 0 {
		return nil, [4]float64{}, fmt.Errorf("empty outline")
	}
	b := s.Bounds()
	x0, y0 := math.Floor(float64(b.Min.X)/64*scale)-1, math.Floor(float64(b.Min.Y)/64*scale)-1
	x1, y1 := math.Ceil(float64(b.Max.X)/64*scale)+1, math.Ceil(float64(b.Max.Y)/64*scale)+1
	w, h := int(x1-x0), int(y1-y0)
	if w < 1 || h < 1 || w > 2048 || h > 2048 {
		return nil, [4]float64{}, fmt.Errorf("invalid raster bounds %dx%d", w, h)
	}
	z := vector.NewRasterizer(w, h)
	pt := func(p fixed.Point26_6) (float32, float32) {
		return float32(float64(p.X)/64*scale - x0), float32(float64(p.Y)/64*scale - y0)
	}
	open := false
	for _, v := range s {
		a, b := pt(v.Args[0])
		switch v.Op {
		case sfnt.SegmentOpMoveTo:
			if open {
				z.ClosePath()
			}
			z.MoveTo(a, b)
			open = true
		case sfnt.SegmentOpLineTo:
			z.LineTo(a, b)
		case sfnt.SegmentOpQuadTo:
			c, d := pt(v.Args[1])
			z.QuadTo(a, b, c, d)
		case sfnt.SegmentOpCubeTo:
			c, d := pt(v.Args[1])
			e, f := pt(v.Args[2])
			z.CubeTo(a, b, c, d, e, f)
		default:
			return nil, [4]float64{}, fmt.Errorf("unknown segment")
		}
	}
	if open {
		z.ClosePath()
	}
	alpha := image.NewAlpha(image.Rect(0, 0, w, h))
	z.Draw(alpha, alpha.Bounds(), image.NewUniform(color.Alpha{255}), image.Point{})
	gray := image.NewGray(alpha.Bounds())
	copy(gray.Pix, alpha.Pix)
	r := asset.Ink(gray)
	if r.Empty() {
		return nil, [4]float64{}, fmt.Errorf("empty raster")
	}
	return gray.SubImage(r).(*image.Gray), [4]float64{x0 + float64(r.Min.X), y0 + float64(r.Min.Y), x0 + float64(r.Max.X), y0 + float64(r.Max.Y)}, nil
}
func rasterAll(h, m string, g asset.Geometry, all bool, capPx, width int) ([]asset.Bitmap, asset.Atlas, error) {
	a := asset.Atlas{Font: "GortonDigital", DefaultWeight: "Heavy", Texture: "gorton.r8", Format: "R8Unorm", CapHeight: capPx}
	a.Stroke = width
	if width > 420 {
		a.DefaultWeight = "ExtraHeavy"
	}
	heavy, e := load(h)
	if e != nil {
		return nil, a, e
	}
	a.UnitsPerEm = int(heavy.f.UnitsPerEm())
	var medium *face
	if m != "" {
		medium, e = load(m)
		if e != nil {
			return nil, a, e
		}
		if medium.f.UnitsPerEm() != heavy.f.UnitsPerEm() {
			return nil, a, fmt.Errorf("font em mismatch")
		}
	}
	s, _, e := heavy.glyph('I')
	if e != nil {
		return nil, a, e
	}
	b := s.Bounds()
	height := float64(b.Max.Y-b.Min.Y) / 64
	if height <= 0 {
		return nil, a, fmt.Errorf("invalid cap height")
	}
	scale := float64(capPx) / height
	a.PixelsPerUnit = scale
	_, adv, e := heavy.glyph(' ')
	if e != nil {
		return nil, a, e
	}
	a.SpaceAdvance = adv * scale
	var out []asset.Bitmap
	for _, r := range asset.Inventory {
		id, w := asset.ID(r), asset.Weight(r)
		var seg sfnt.Segments
		var advance float64
		o, ok := g.Weights[w][id]
		if !all && ok { // The stored contour inventory explicitly identifies custom glyphs.
			if w == "Heavy" && width > 420 {
				o = offset(o, float64(width-420)/2)
			}
			seg, e = custom(o)
			advance = o.Advance
		} else {
			f := heavy
			if w == "Medium" {
				f = medium
				if f == nil {
					return nil, a, fmt.Errorf("%s needs -medium or custom contours", id)
				}
			}
			seg, advance, e = f.glyph(r)
		}
		if e != nil {
			return nil, a, fmt.Errorf("%s: %w", id, e)
		}
		glyphScale := scale
		if w == "Medium" {
			glyphScale = float64(capPx) / 2940
		}
		im, bounds, e := raster(seg, glyphScale)
		if e != nil {
			return nil, a, fmt.Errorf("%s: %w", id, e)
		}
		meta := asset.Glyph{InkBounds: bounds, Advance: advance * glyphScale}
		if w != "Heavy" {
			meta.Weight = w
		}
		out = append(out, asset.Bitmap{ID: id, Mask: im, Glyph: meta})
	}
	return out, a, nil
}

// Move the sampled boundary of each solid Heavy contour outward in font
// units. Adjacent offset lines meet at the angle bisector. Cap the miter
// at sharp corners. Compound strokes of the hooked one retain their union.
func offset(o asset.Outline, radius float64) asset.Outline {
	for ci, c := range o.Contours {
		// At large offsets, unit-rounding noise between adjacent outline
		// samples produces long miter spikes. Merge subpixel runs before
		// estimating normals, preserving the existing 420–500 output.
		if radius > 40 {
			path := make([]asset.Point, 0, len(c))
			for _, p := range c {
				if len(path) > 0 {
					q := path[len(path)-1]
					if math.Hypot(p[0]-q[0], p[1]-q[1]) < radius/5 {
						continue
					}
				}
				path = append(path, p)
			}
			if len(path) > 3 {
				p, q := path[0], path[len(path)-1]
				if math.Hypot(p[0]-q[0], p[1]-q[1]) < radius/5 {
					path = path[:len(path)-1]
				}
				c = path
				o.Contours[ci] = c
			}
		}
		area := 0.
		normals := make([]asset.Point, len(c))
		for i, p := range c {
			q := c[(i+1)%len(c)]
			area += p[0]*q[1] - p[1]*q[0]
			x, y := q[1]-p[1], p[0]-q[0]
			if d := math.Hypot(x, y); d > 0 {
				normals[i] = asset.Point{x / d, y / d}
			}
		}
		for i := range c {
			a, b := normals[(i+len(c)-1)%len(c)], normals[i]
			m := math.Copysign(radius, area) / math.Max(.5, 1+a[0]*b[0]+a[1]*b[1])
			for j := range c[i] {
				c[i][j] += m * (a[j] + b[j])
			}
		}
	}
	o.Advance += 2 * radius
	return o
}
