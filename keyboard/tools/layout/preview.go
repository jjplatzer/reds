package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"image"
	"image/color"
	"image/draw"
	"math"
	"path/filepath"
)

// A flat diagnostic rendering only, deliberately independent of the Metal
// materials and 3D geometry. Uses the actual selected atlas masks.
func writePreview(dir string, l Layout, a asset.Atlas, texture image.Image) error {
	const pitch = 120
	im := image.NewNRGBA(image.Rect(0, 0, int(math.Ceil(l.Enclosure.Size[0]*pitch)), int(math.Ceil(l.Enclosure.Size[1]*pitch))))
	fill := func(x, y, w, h float64, c color.NRGBA) {
		r := image.Rect(int(math.Round(x*pitch)), int(math.Round(y*pitch)), int(math.Round((x+w)*pitch)), int(math.Round((y+h)*pitch)))
		draw.Draw(im, r, image.NewUniform(c), image.Point{}, draw.Src)
	}
	fill(0, 0, l.Enclosure.Size[0], l.Enclosure.Size[1], color.NRGBA{75, 76, 71, 255})
	fill(l.Rotary.Position[0], l.Rotary.Position[1], l.Rotary.Size[0], l.Rotary.Size[1], color.NRGBA{25, 25, 25, 255})
	colors := map[string]color.NRGBA{"green": {12, 88, 55, 255}, "ivory": {230, 225, 209, 255}, "blue": {55, 161, 205, 255}, "yellow": {230, 185, 26, 255}, "red": {174, 39, 47, 255}}
	for _, k := range l.Keys {
		x, y := k.Position[0], k.Position[1]
		c := colors[k.Material]
		fill(x+.014, y+.014, k.Size[0]-.028, k.Size[1]-.028, c)
		for _, g := range k.Legends {
			meta := a.Glyphs[g.ID]
			ink := color.NRGBA{35, 35, 35, 255}
			if g.Color == "white" {
				ink = color.NRGBA{248, 248, 241, 255}
			}
			cx, cy := x+g.InkCenter[0], y+g.InkCenter[1]
			r := image.Rect(int(math.Round((cx-g.InkSize[0]/2)*pitch)), int(math.Round((cy-g.InkSize[1]/2)*pitch)), int(math.Round((cx+g.InkSize[0]/2)*pitch)), int(math.Round((cy+g.InkSize[1]/2)*pitch)))
			if r.Empty() {
				continue
			}
			for py := r.Min.Y; py < r.Max.Y; py++ {
				for px := r.Min.X; px < r.Max.X; px++ {
					tx := meta.Rect[0] + (px-r.Min.X)*meta.Rect[2]/r.Dx()
					ty := meta.Rect[1] + (py-r.Min.Y)*meta.Rect[3]/r.Dy()
					alpha := int(color.GrayModel.Convert(texture.At(tx, ty)).(color.Gray).Y)
					bg := im.NRGBAAt(px, py)
					mix := func(a, b uint8) uint8 { return uint8((int(a)*(255-alpha) + int(b)*alpha + 127) / 255) }
					im.SetNRGBA(px, py, color.NRGBA{mix(bg.R, ink.R), mix(bg.G, ink.G), mix(bg.B, ink.B), 255})
				}
			}
		}
	}
	return asset.PNG(filepath.Join(dir, "layout-reconstruction.png"), im)
}

// White is shared ink. Cyan shows the photograph alone and red shows
// excess atlas ink. Combine channels when adjacent symbol crops overlap.
func compareInk(dst *image.NRGBA, mask, tex *image.Gray, g asset.Glyph, b box, r image.Rectangle) {
	for y := r.Min.Y; y < r.Max.Y; y++ {
		for x := r.Min.X; x < r.Max.X; x++ {
			c := dst.NRGBAAt(x, y)
			if mask.GrayAt(x, y).Y > 127 {
				c.G, c.B = 255, 255
			}
			u, v := (float64(x)+.5-b.x)/b.w, (float64(y)+.5-b.y)/b.h
			if u >= 0 && u < 1 && v >= 0 && v < 1 && tex.GrayAt(g.Rect[0]+int(u*float64(g.Rect[2])), g.Rect[1]+int(v*float64(g.Rect[3]))).Y > 127 {
				c.R = 255
			}
			c.A = 255
			dst.SetNRGBA(x, y, c)
		}
	}
}
