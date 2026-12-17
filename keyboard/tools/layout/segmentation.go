package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/photo"
	"image"
	"image/color"
	"math"
	"sort"
)

func one(m *image.Gray) (image.Rectangle, bool) {
	c := photo.Components(m, 8)
	if len(c) == 0 {
		return image.Rectangle{}, false
	}
	sort.Slice(c, func(i, j int) bool { return c[i].Area > c[j].Area })
	return c[0].Box, true
}

// A polarity-aware absolute threshold is more reliable than Otsu when text
// occupies a small fraction of a crop. Search thresholds, prefer components
// with realistic dimensions and common baseline. No OCR is used.
func threshold(im image.Image, r image.Rectangle, light bool, t uint8) *image.Gray {
	r = r.Intersect(im.Bounds())
	m := image.NewGray(r)
	for y := r.Min.Y; y < r.Max.Y; y++ {
		for x := r.Min.X; x < r.Max.X; x++ {
			v := color.GrayModel.Convert(im.At(x, y)).(color.Gray).Y
			if (light && v >= t) || (!light && v <= t) {
				m.SetGray(x, y, color.Gray{255})
			}
		}
	}
	return m
}
func extract(im image.Image, r image.Rectangle, light bool, chars []rune) (*image.Gray, []image.Rectangle, bool) {
	var best []image.Rectangle
	var mask *image.Gray
	bestScore := -1e9
	ts := []uint8{80, 95, 110, 125, 140}
	if light {
		ts = []uint8{155, 175, 195, 215, 230}
	}
	for _, t := range ts {
		m := threshold(im, r, light, t)
		cs := photo.Components(m, 9)
		var clean []photo.Component
		for _, c := range cs {
			b := c.Box
			if b.Dy() < 12 || b.Dx() < 3 || b.Dx() > 90 || b.Dy() > 45 || b.Min.X <= r.Min.X+1 || b.Max.X >= r.Max.X-1 || b.Min.Y <= r.Min.Y || b.Max.Y >= r.Max.Y {
				continue
			}
			clean = append(clean, c)
		}
		if len(clean) < len(chars) {
			continue
		}
		sort.Slice(clean, func(i, j int) bool { return clean[i].Area > clean[j].Area })
		clean = clean[:len(chars)]
		sort.Slice(clean, func(i, j int) bool { return clean[i].Box.Min.X < clean[j].Box.Min.X })
		boxes := make([]image.Rectangle, len(chars))
		score := 0.
		for i, c := range clean {
			b := c.Box
			boxes[i] = b
			score -= math.Abs(float64(b.Dy())-27) * .35
			score -= math.Abs(float64(b.Min.Y+b.Max.Y-r.Min.Y-r.Max.Y)) / 2 * .4
			if i > 0 {
				gap := b.Min.X - boxes[i-1].Max.X
				score -= math.Abs(float64(gap)-3) * .65
				score -= math.Abs(float64(b.Max.Y-boxes[i-1].Max.Y)) * .8
			}
			if chars[i] == 'I' || chars[i] == '1' {
				score -= math.Max(0, float64(b.Dx()-11))
			} else {
				score -= math.Max(0, float64(9-b.Dx()))
			}
			if b.Dx() > b.Dy()*2 {
				score -= 30
			}
		}
		if score > bestScore {
			bestScore = score
			best = boxes
			mask = m
		}
	}
	if best != nil {
		return mask, best, true
	}
	return threshold(im, r, light, ts[2]), nil, false
}

// projected splits touching letters using a bounded dynamic program. The
// objective penalizes ink at cuts and departures from approximate glyph widths.
// This is an initialization, not a proof of character identity.
func projected(im image.Image, r image.Rectangle, light bool, chars []rune) (*image.Gray, []image.Rectangle, bool) {
	var best []image.Rectangle
	var bestMask *image.Gray
	bestCost := math.Inf(1)
	ts := []uint8{80, 95, 110, 125, 140}
	if light {
		ts = []uint8{155, 175, 195, 215, 230}
	}
	for _, t := range ts {
		m := threshold(im, r, light, t)
		cs := photo.Components(m, 9)
		clean := image.NewGray(r)
		for _, c := range cs {
			b := c.Box
			if b.Dy() < 7 || b.Dy() > r.Dy() || b.Dx() > r.Dx()-3 || b.Min.X <= r.Min.X || b.Max.X >= r.Max.X {
				continue
			}
			for y := b.Min.Y; y < b.Max.Y; y++ {
				for x := b.Min.X; x < b.Max.X; x++ {
					clean.SetGray(x, y, m.GrayAt(x, y))
				}
			}
		}
		ink := asset.Ink(clean)
		if ink.Empty() || ink.Dy() < 12 || ink.Dy() > 42 || ink.Dx() < len(chars)*4 {
			continue
		}
		w := ink.Dx()
		col := make([]int, w)
		for x := 0; x < w; x++ {
			for y := ink.Min.Y; y < ink.Max.Y; y++ {
				if clean.GrayAt(ink.Min.X+x, y).Y > 0 {
					col[x]++
				}
			}
		}
		widths := make([]float64, len(chars))
		total := 0.
		for i, c := range chars {
			v := .68
			if c == 'I' || c == '1' {
				v = .28
			}
			if c == 'M' || c == 'W' {
				v = .88
			}
			widths[i] = v
			total += v
		}
		dp := make([][]float64, len(chars)+1)
		prev := make([][]int, len(chars)+1)
		for i := range dp {
			dp[i] = make([]float64, w+1)
			prev[i] = make([]int, w+1)
			for j := range dp[i] {
				dp[i][j] = math.Inf(1)
			}
		}
		dp[0][0] = 0
		for i := 1; i <= len(chars); i++ {
			expected := float64(w) * widths[i-1] / total
			for j := 1; j <= w; j++ {
				if i == len(chars) && j != w {
					continue
				}
				for k := 0; k < j; k++ {
					if math.IsInf(dp[i-1][k], 1) {
						continue
					}
					d := float64(j - k)
					if d < 3 || d > expected*2.1+4 {
						continue
					}
					cut := 0.
					if j < w {
						cut = float64(col[j-1]+col[j]) * .7
					}
					c := dp[i-1][k] + math.Pow((d-expected)/math.Max(4, expected*.35), 2) + cut
					if c < dp[i][j] {
						dp[i][j] = c
						prev[i][j] = k
					}
				}
			}
		}
		cost := dp[len(chars)][w]
		if math.IsInf(cost, 1) {
			continue
		}
		boxes := make([]image.Rectangle, len(chars))
		j := w
		valid := true
		for i := len(chars); i > 0; i-- {
			k := prev[i][j]
			b := asset.Ink(clean.SubImage(image.Rect(ink.Min.X+k, ink.Min.Y, ink.Min.X+j, ink.Max.Y)).(*image.Gray))
			if b.Empty() || b.Dy() < 9 {
				valid = false
				break
			}
			boxes[i-1] = b
			j = k
		}
		if !valid {
			continue
		}
		cost += math.Abs(float64(ink.Dy())-27) * .6
		cost += math.Abs(float64(ink.Min.Y+ink.Max.Y-r.Min.Y-r.Max.Y)) * .25
		if cost < bestCost {
			bestCost = cost
			best = boxes
			bestMask = clean
		}
	}
	if best == nil {
		return nil, nil, false
	}
	return bestMask, best, true
}
