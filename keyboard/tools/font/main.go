// Command font builds one grayscale atlas. OTF input may be the validated v4
// font, or a temporary native font compiled from an untouched stroke master.
package main

import (
	"flag"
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
	root := flag.String("root", "..", "keyboard directory")
	width := flag.Int("stroke", 480, "native stroke in font units (420–800)")
	heavy := flag.String("heavy", "", "existing Heavy OTF (recommended first build)")
	medium := flag.String("medium", "", "existing Medium OTF; optional with native mode")
	sfd := flag.String("sfd", "", "original, unmodified native stroke SFD")
	ff := flag.String("ff", "", "upstream stroke generator")
	geometry := flag.String("geometry", "", "symbol contour JSON")
	out := flag.String("out", "", "atlas output directory")
	capPx := flag.Int("cap", 64, "capital I ink height in pixels")
	size := flag.Int("size", 512, "initial square atlas size")
	pad := flag.Int("padding", 4, "zero-coverage padding per side")
	allOTF := flag.Bool("all-otf", false, "use symbols from validated final OTFs instead of JSON")
	flag.Parse()
	if *heavy != "" {
		// A supplied Heavy OTF already has a fixed stroke.
		explicit := false
		flag.Visit(func(f *flag.Flag) {
			if f.Name == "stroke" {
				explicit = true
			}
		})
		if !explicit {
			*width = 420
		}
	}
	if !validStroke(*width, *heavy != "") {
		return fmt.Errorf("stroke must be 420–800 and requires the native SFD for ExtraHeavy")
	}
	if *capPx < 8 || *capPx > 256 || *size < 64 || *size > 2048 || *pad < 1 || *pad > 32 {
		return fmt.Errorf("invalid cap/size/padding")
	}
	if *out == "" {
		*out = filepath.Join(*root, "generated/fonts")
	}
	if *geometry == "" {
		*geometry = filepath.Join(*root, "assets/fonts/symbol-outlines.json")
	}
	if *heavy == "" {
		if *allOTF {
			return fmt.Errorf("-all-otf requires -heavy and -medium")
		}
		if *sfd == "" || *ff == "" {
			return fmt.Errorf("provide -heavy or both -sfd and -ff (original unmodified sources)")
		}
		h, cleanup, e := compile(*sfd, *ff, *width)
		if e != nil {
			return e
		}
		defer cleanup()
		*heavy = h
	}
	var geom asset.Geometry
	if !*allOTF {
		if e := asset.ReadJSON(*geometry, &geom); e != nil {
			return e
		}
	}
	items, a, e := rasterAll(*heavy, *medium, geom, *allOTF, *capPx, *width)
	if e != nil {
		return e
	}
	for n := *size; n <= 2048; n *= 2 {
		im, g, e := asset.Pack(items, n, *pad)
		if e != nil {
			continue
		}
		// Trim unused shelves. The GPU consumes the same bytes as the preview.
		height := 0
		for _, glyph := range g {
			height = max(height, glyph.Rect[1]+glyph.Rect[3]+*pad)
		}
		for id, glyph := range g {
			glyph.UV[1] = float64(glyph.Rect[1]) / float64(height)
			glyph.UV[3] = float64(glyph.Rect[1]+glyph.Rect[3]) / float64(height)
			g[id] = glyph
		}
		im.Rect.Max.Y = height
		a.Size = [2]int{n, height}
		if e = asset.Write(filepath.Join(*out, "gorton.r8"), im.Pix[:height*n]); e != nil {
			return e
		}
		a.Glyphs = g
		if e = specimen(*out, im, a); e != nil {
			return e
		}
		if e = asset.PNG(filepath.Join(*out, "gorton.png"), im); e != nil {
			return e
		}
		if e = asset.WriteJSON(filepath.Join(*out, "gorton.json"), a); e != nil {
			return e
		}
		fmt.Printf("%d glyphs, %dx%d, %d bytes R8\n", len(g), n, height, n*height)
		return nil
	}
	return fmt.Errorf("glyphs do not fit within 2048x2048")
}

func validStroke(width int, prebuilt bool) bool {
	return width >= 420 && width <= 800 && (!prebuilt || width == 420)
}
