package main

import (
	"image"
	"sort"
)

type Component struct {
	Box  image.Rectangle
	Area int
}

// Connected components remove small texture noise; memory is bounded by crop.
func Components(m *image.Gray, minArea int) []Component {
	r := m.Bounds()
	w, h := r.Dx(), r.Dy()
	seen := make([]bool, w*h)
	var out []Component
	var q []int
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			i := y*w + x
			if seen[i] || m.GrayAt(x+r.Min.X, y+r.Min.Y).Y == 0 {
				continue
			}
			seen[i] = true
			q = append(q[:0], i)
			b := image.Rect(x+r.Min.X, y+r.Min.Y, x+r.Min.X+1, y+r.Min.Y+1)
			for k := 0; k < len(q); k++ {
				p := q[k]
				px, py := p%w, p/w
				b = b.Union(image.Rect(px+r.Min.X, py+r.Min.Y, px+r.Min.X+1, py+r.Min.Y+1))
				for dy := -1; dy <= 1; dy++ {
					for dx := -1; dx <= 1; dx++ {
						xx, yy := px+dx, py+dy
						if xx < 0 || xx >= w || yy < 0 || yy >= h {
							continue
						}
						j := yy*w + xx
						if !seen[j] && m.GrayAt(xx+r.Min.X, yy+r.Min.Y).Y != 0 {
							seen[j] = true
							q = append(q, j)
						}
					}
				}
			}
			if len(q) >= minArea {
				out = append(out, Component{b, len(q)})
			}
		}
	}
	sort.Slice(out, func(i, j int) bool { return out[i].Box.Min.X < out[j].Box.Min.X })
	return out
}
