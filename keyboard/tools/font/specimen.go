package main

import (
	"image"
	"image/color"
	"image/draw"
	"path/filepath"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"golang.org/x/image/font"
	"golang.org/x/image/font/basicfont"
	"golang.org/x/image/math/fixed"
)

// Labels are diagnostic only. Render the masks one atlas pixel per pixel.
func specimen(out string, atlas *image.Gray, a asset.Atlas) error {
	const w, h = 140, 124
	im := image.NewRGBA(image.Rect(0, 0, 7*w, 7*h))
	for i, r := range []rune(asset.Inventory) {
		id := asset.ID(r)
		g := a.Glyphs[id]
		x, y := i%7*w, i/7*h
		rect := image.Rect(x+1, y+1, x+w, y+h)
		draw.Draw(im, rect, image.NewUniform(color.Gray{242}), image.Point{}, draw.Src)
		p := image.Pt(x+(w-g.Rect[2])/2, y+(94-g.Rect[3])/2)
		draw.DrawMask(im, image.Rectangle{Min: p, Max: p.Add(image.Pt(g.Rect[2], g.Rect[3]))}, image.Black, image.Point{}, &image.Alpha{Pix: atlas.Pix, Stride: atlas.Stride, Rect: atlas.Rect}, image.Pt(g.Rect[0], g.Rect[1]), draw.Over)
		weight := g.Weight
		if weight == "" {
			weight = a.DefaultWeight
		}
		text := id + " " + weight
		label := font.Drawer{Dst: im, Src: image.NewUniform(color.Gray{88}), Face: basicfont.Face7x13, Dot: fixed.P(x+(w-len(text)*7)/2, y+111)}
		label.DrawString(text)
	}
	return asset.PNG(filepath.Join(out, "specimen.png"), im)
}
