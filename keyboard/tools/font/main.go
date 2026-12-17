// Command font builds the STARS atlas from the native stroke master.
package main

import (
	"fmt"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"os"
	"path/filepath"
)

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
func run() error {
	if len(os.Args) != 1 {
		return fmt.Errorf("usage: font")
	}
	const out = "../generated/fonts"
	const n, pad = 512, 2
	h, cleanup, e := compile()
	if e != nil {
		return e
	}
	defer cleanup()
	var geom asset.Geometry
	if e := asset.ReadJSON("../assets/fonts/symbol-outlines.json", &geom); e != nil {
		return e
	}
	items, a, e := rasterAll(h, geom)
	if e != nil {
		return e
	}
	im, g, e := asset.Pack(items, n, pad)
	if e != nil {
		return e
	}
	// Trim unused shelves. The GPU consumes the same bytes as the preview.
	height := 0
	for _, glyph := range g {
		height = max(height, glyph.Rect[1]+glyph.Rect[3]+pad)
	}
	for id, glyph := range g {
		glyph.UV[1] = float64(glyph.Rect[1]) / float64(height)
		glyph.UV[3] = float64(glyph.Rect[1]+glyph.Rect[3]) / float64(height)
		g[id] = glyph
	}
	im.Rect.Max.Y = height
	a.Size = [2]int{n, height}
	if e = asset.Write(filepath.Join(out, "gorton.r8"), im.Pix[:height*n]); e != nil {
		return e
	}
	a.Glyphs = g
	if e = specimen(out, im, a); e != nil {
		return e
	}
	if e = asset.WriteJSON(filepath.Join(out, "gorton.json"), a); e != nil {
		return e
	}
	fmt.Printf("%d glyphs, %dx%d, %d bytes R8\n", len(g), n, height, n*height)
	return nil
}
