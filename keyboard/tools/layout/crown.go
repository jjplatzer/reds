package main

import (
	"fmt"
	"math"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

// The symmetric Metal shoulders put the crown center at the key midpoint.
func centerCrown(k *Key, a asset.Atlas) error {
	const tracking, leading = .018, .04
	k.Legends = []Legend{}
	add := func(id string, h float64, center [2]float64) error {
		r := a.Glyphs[id].Rect
		if h <= 0 || r[2] <= 0 || r[3] <= 0 {
			return fmt.Errorf("invalid glyph %s", id)
		}
		w := h * float64(r[2]) / float64(r[3])
		k.Legends = append(k.Legends, Legend{id, center, [2]float64{w, h}, k.Ink})
		return nil
	}
	if len(k.Composition) > 0 {
		if len(k.Lines) > 0 {
			return fmt.Errorf("mixed text and composition")
		}
		for _, m := range k.Composition {
			if err := add(m.ID, m.Height, m.Offset); err != nil {
				return err
			}
		}
		// Translate all members together to retain arrow-to-digit offsets.
		center(k.Legends, 0, k.Size[0])
		center(k.Legends, 1, k.Size[1])
		return nil
	}
	h := .18
	if len(k.Lines) == 1 && len(k.Lines[0]) == 1 {
		h = .20
	}
	y := (k.Size[1] - float64(len(k.Lines)-1)*(h+leading)) / 2
	for _, row := range k.Lines {
		if len(row) == 0 {
			return fmt.Errorf("empty line")
		}
		start := len(k.Legends)
		x := 0.
		for _, id := range row {
			if err := add(id, h, [2]float64{x, y}); err != nil {
				return err
			}
			g := &k.Legends[len(k.Legends)-1]
			g.InkCenter[0] += g.InkSize[0] / 2
			x += g.InkSize[0] + tracking
		}
		center(k.Legends[start:], 0, k.Size[0])
		y += h + leading
	}
	return nil
}

func center(gs []Legend, d int, size float64) {
	lo, hi := math.Inf(1), math.Inf(-1)
	for _, g := range gs {
		lo = math.Min(lo, g.InkCenter[d]-g.InkSize[d]/2)
		hi = math.Max(hi, g.InkCenter[d]+g.InkSize[d]/2)
	}
	shift := (size - lo - hi) / 2
	for i := range gs {
		gs[i].InkCenter[d] += shift
	}
}
