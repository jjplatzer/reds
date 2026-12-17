package main

import (
	"fmt"
	"math"
	"os"
	"strings"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

// Read the dimensions used by capHeight rather than maintaining a second
// set of measurements. A missing definition must fail the asset build.
type profile struct{ radius, shoulder float64 }

func readProfile(path string) (profile, error) {
	src, err := os.ReadFile(path)
	if err != nil {
		return profile{}, err
	}
	var p profile
	for _, line := range strings.Split(string(src), "\n") {
		line = strings.TrimSpace(line)
		if strings.HasPrefix(line, "constant float capRadius = ") {
			if _, err := fmt.Sscanf(line, "constant float capRadius = %f;", &p.radius); err != nil {
				return p, err
			}
		}
		if strings.HasPrefix(line, "constant float shoulderEnd = ") {
			if _, err := fmt.Sscanf(line, "constant float shoulderEnd = %f;", &p.shoulder); err != nil {
				return p, err
			}
		}
	}
	if !(p.radius > 0 && p.shoulder > 0) {
		return profile{}, fmt.Errorf("missing Metal crown geometry")
	}
	return p, nil
}

const margin = .01 // pitch units beyond the end of the bevel

// Same rounded-box distance as Metal, in absolute distances from center.
func (p profile) contains(size [2]float64, x, y float64) bool {
	dx := x - size[0]/2 + p.radius
	dy := y - size[1]/2 + p.radius
	return math.Hypot(max(dx, 0), max(dy, 0))+min(max(dx, dy), 0) <= p.radius-p.shoulder-margin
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
			if !p.contains(k.Size, s*r[0], s*r[1]) {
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
