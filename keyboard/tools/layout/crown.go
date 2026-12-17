package main

import (
	"fmt"
	"math"
	"path/filepath"
	"strings"
	"unicode/utf8"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

// capHeight in Keyboard.metal has symmetric shoulders on both axes.
// The crown center therefore coincides with the local key midpoint.
func centerCrown(k *Key, atlas asset.Atlas) {
	if len(k.Legends) == 0 {
		return
	}
	const capHeight, tracking, leading = .18, .018, .04 // key pitches
	text := label(*k)
	if strings.HasPrefix(k.ID, "NUM_") || text == "△" || text == "*" || text == "•" {
		// Preserve the measured keypad composition by applying a single
		// translation to both members. Standalone symbols retain their size.
		if text == "•" {
			scale := .23 / float64(atlas.Glyphs["U+0031"].Rect[3])
			r := atlas.Glyphs["U+2022"].Rect
			k.Legends[0].InkSize = [2]float64{float64(r[2]) * scale, float64(r[3]) * scale}
		}
		for d := 0; d < 2; d++ {
			lo, hi := math.Inf(1), math.Inf(-1)
			for _, g := range k.Legends {
				lo = math.Min(lo, g.InkCenter[d]-g.InkSize[d]/2)
				hi = math.Max(hi, g.InkCenter[d]+g.InkSize[d]/2)
			}
			shift := (k.Size[d] - lo - hi) / 2
			for i := range k.Legends {
				k.Legends[i].InkCenter[d] += shift
			}
		}
		return
	}
	rows := strings.Split(text, "\n")
	y := (k.Size[1] - float64(len(rows)-1)*(capHeight+leading)) / 2
	remaining := k.Legends
	for _, row := range rows {
		n := utf8.RuneCountInString(row)
		line := remaining[:n]
		remaining = remaining[n:]
		span := float64(n-1) * tracking
		for i, g := range line {
			r := atlas.Glyphs[g.ID].Rect
			w := capHeight * float64(r[2]) / float64(r[3])
			line[i].InkSize = [2]float64{w, capHeight}
			span += w
		}
		x := (k.Size[0] - span) / 2
		for i, g := range line {
			line[i].InkCenter = [2]float64{x + g.InkSize[0]/2, y}
			x += g.InkSize[0] + tracking
		}
		y += capHeight + leading
	}
}

// A build never needs the photograph. Retain the calibrated compositions
// and heights and re-center each line with the new native ink widths.
func reflowBoard(root, path, out string) error {
	var l Layout
	var a asset.Atlas
	if err := asset.ReadJSON(filepath.Join(root, "assets/layout/stars.json"), &l); err != nil {
		return err
	}
	if err := asset.ReadJSON(path, &a); err != nil {
		return err
	}
	for i := range l.Keys {
		k := &l.Keys[i]
		for j, g := range k.Legends {
			r := a.Glyphs[g.ID].Rect
			if r[2] <= 0 || r[3] <= 0 {
				return fmt.Errorf("invalid atlas glyph %s", g.ID)
			}
			k.Legends[j].InkSize[0] = g.InkSize[1] * float64(r[2]) / float64(r[3])
		}
		centerCrown(k, a)
	}
	if err := validate(l); err != nil {
		return err
	}
	return asset.WriteJSON(filepath.Join(out, "stars.json"), l)
}
