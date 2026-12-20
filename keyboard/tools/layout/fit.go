package main

import (
	"fmt"
	"math"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

type profile struct {
	Size   [2]float64 `json:"size"`
	Radius float64    `json:"radius"`
	Bow    float64    `json:"bow"`
}

const margin = .01 // pitch units beyond the end of the bevel

// Match Metal's bowed sides. Each edge recedes quadratically from its midpoint.
func (p profile) contains(x, y float64) bool {
	u, v := 2*x/p.Size[0], 2*y/p.Size[1]
	dx := x + p.Bow*v*v - p.Size[0]/2 + p.Radius
	dy := y + p.Bow*u*u - p.Size[1]/2 + p.Radius
	return math.Hypot(max(dx, 0), max(dy, 0))+min(max(dx, dy), 0) <= p.Radius-margin
}

// A convex, symmetric crown only needs the furthest x and y of each
// occupied atlas row. Linear filtering extends a texel by half a pixel on
// either side, clipped to the glyph quad. The atlas has zero-filled gutters.
func inkRows(k Key, a asset.Atlas, pixels []byte) ([][2]float64, error) {
	var rows [][2]float64
	for _, g := range k.Legends {
		r := a.Glyphs[g.ID].Rect
		x, y, w, h := r[0], r[1], r[2], r[3]
		if x < 0 || y < 0 || w <= 0 || h <= 0 || x+w > a.Size[0] || y+h > a.Size[1] {
			return nil, fmt.Errorf("invalid atlas bounds for %s", g.ID)
		}
		extent := func(d, lo, hi, n int) float64 {
			center := g.InkCenter[d] - k.Size[d]/2
			unit := g.InkSize[d] / float64(n)
			return max(-center+g.InkSize[d]/2-unit*max(0, float64(lo)-.5), center+g.InkSize[d]/2-unit*max(0, float64(n-hi)-.5))
		}
		start := len(rows)
		for j := 0; j < h; j++ {
			off := (y+j)*a.Size[0] + x
			row := pixels[off : off+w]
			l, r := 0, w
			for l < w && row[l] == 0 {
				l++
			}
			if l == w {
				continue
			}
			for row[r-1] == 0 {
				r--
			}
			rows = append(rows, [2]float64{extent(0, l, r, w), extent(1, j, j+1, h)})
		}
		if len(rows) == start {
			return nil, fmt.Errorf("empty atlas glyph %s", g.ID)
		}
	}
	return rows, nil
}

func (p profile) fit(k *Key, rows [][2]float64) float64 {
	fits := func(s float64) bool {
		for _, r := range rows {
			if !p.contains(s*r[0], s*r[1]) {
				return false
			}
		}
		return true
	}
	if fits(1) {
		return 1
	}
	// The centered composition shrinks monotonically inside a convex face.
	lo, hi := 0., 1.
	for range 48 {
		mid := (lo + hi) / 2
		if fits(mid) {
			lo = mid
		} else {
			hi = mid
		}
	}
	// Scale about the crown center, including tracking and line spacing.
	for i := range k.Legends {
		g := &k.Legends[i]
		for d := range k.Size {
			c := k.Size[d] / 2
			g.InkCenter[d] = c + (g.InkCenter[d]-c)*lo
			g.InkSize[d] *= lo
		}
	}
	return lo
}
