// Package photo rectifies the calibrated STARS reference. Coordinates are in
// standard key pitches, Y down, with the lower grid's upper-left as (0,0).
package photo

import (
	"fmt"
	"image"
	"image/color"
	"math"
	"sort"
)

const Pitch = 150
const X0 = -2
const Y0 = -5
const X1 = 12
const Y1 = 8

var corners = [4][2]float64{{87. / 624, 261. / 624}, {529. / 624, 260. / 624}, {530. / 624, 526. / 624}, {86. / 624, 526. / 624}}

// Homography maps lower-grid units to normalized photograph coordinates.
func Homography() [8]float64 {
	dst := [4][2]float64{{0, 0}, {10, 0}, {10, 6}, {0, 6}}
	var a [8][9]float64
	for i, p := range dst {
		x, y := p[0], p[1]
		u, v := corners[i][0], corners[i][1]
		a[2*i] = [9]float64{x, y, 1, 0, 0, 0, -u * x, -u * y, u}
		a[2*i+1] = [9]float64{0, 0, 0, x, y, 1, -v * x, -v * y, v}
	}
	for i := 0; i < 8; i++ {
		k := i
		for j := i + 1; j < 8; j++ {
			if math.Abs(a[j][i]) > math.Abs(a[k][i]) {
				k = j
			}
		}
		a[i], a[k] = a[k], a[i]
		d := a[i][i]
		for l := i; l < 9; l++ {
			a[i][l] /= d
		}
		for j := 0; j < 8; j++ {
			if i == j {
				continue
			}
			d = a[j][i]
			for l := i; l < 9; l++ {
				a[j][l] -= d * a[i][l]
			}
		}
	}
	var h [8]float64
	for i := range h {
		h[i] = a[i][8]
	}
	return h
}
func Rectify(src image.Image) (*image.NRGBA, error) {
	r := src.Bounds()
	if math.Abs(float64(r.Dx())/float64(r.Dy())-1) > .02 {
		return nil, fmt.Errorf("calibration expects original square STARS photo")
	}
	h := Homography()
	im := image.NewNRGBA(image.Rect(0, 0, (X1-X0)*Pitch, (Y1-Y0)*Pitch))
	for y := 0; y < im.Bounds().Dy(); y++ {
		for x := 0; x < im.Bounds().Dx(); x++ {
			u, v := float64(x)/Pitch+X0, float64(y)/Pitch+Y0
			z := h[6]*u + h[7]*v + 1
			sx := (h[0]*u+h[1]*v+h[2])/z*float64(r.Dx()) + float64(r.Min.X)
			sy := (h[3]*u+h[4]*v+h[5])/z*float64(r.Dy()) + float64(r.Min.Y)
			im.SetNRGBA(x, y, sample(src, sx, sy))
		}
	}
	return im, nil
}
func sample(im image.Image, x, y float64) color.NRGBA {
	ix, iy := int(math.Floor(x)), int(math.Floor(y))
	a, b := x-float64(ix), y-float64(iy)
	var c [3]float64
	for j := 0; j < 2; j++ {
		for i := 0; i < 2; i++ {
			p := image.Pt(ix+i, iy+j)
			if !p.In(im.Bounds()) {
				continue
			}
			q := color.NRGBAModel.Convert(im.At(p.X, p.Y)).(color.NRGBA)
			w := []float64{1 - a, a}[i] * []float64{1 - b, b}[j]
			c[0] += w * float64(q.R)
			c[1] += w * float64(q.G)
			c[2] += w * float64(q.B)
		}
	}
	return color.NRGBA{uint8(c[0] + .5), uint8(c[1] + .5), uint8(c[2] + .5), 255}
}
func Pixel(x, y float64) image.Point {
	return image.Pt(int(math.Round((x-X0)*Pitch)), int(math.Round((y-Y0)*Pitch)))
}
func Units(p image.Point) [2]float64 {
	return [2]float64{float64(p.X)/Pitch + X0, float64(p.Y)/Pitch + Y0}
}
func Box(x, y, w, h float64) image.Rectangle {
	return image.Rectangle{Min: Pixel(x, y), Max: Pixel(x+w, y+h)}
}

// Otsu threshold; light=true for white legends on green/red keys.
func Mask(im image.Image, r image.Rectangle, light bool) *image.Gray {
	r = r.Intersect(im.Bounds())
	out := image.NewGray(r)
	var hist [256]int
	for y := r.Min.Y; y < r.Max.Y; y++ {
		for x := r.Min.X; x < r.Max.X; x++ {
			v := color.GrayModel.Convert(im.At(x, y)).(color.Gray).Y
			if !light {
				v = 255 - v
			}
			out.SetGray(x, y, color.Gray{v})
			hist[v]++
		}
	}
	n := r.Dx() * r.Dy()
	sum := 0.
	for i, c := range hist {
		sum += float64(i * c)
	}
	var a int
	var s, best float64
	threshold := 0
	for i, c := range hist {
		a += c
		s += float64(i * c)
		if a == 0 || a == n {
			continue
		}
		d := s/float64(a) - (sum-s)/float64(n-a)
		score := float64(a) * float64(n-a) * d * d
		if score > best {
			best = score
			threshold = i
		}
	}
	for i, v := range out.Pix {
		if int(v) > threshold {
			out.Pix[i] = 255
		} else {
			out.Pix[i] = 0
		}
	}
	return out
}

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
func Stroke(im *image.NRGBA, r image.Rectangle, c color.NRGBA) {
	r = r.Intersect(im.Bounds())
	if r.Empty() {
		return
	}
	for x := r.Min.X; x < r.Max.X; x++ {
		im.SetNRGBA(x, r.Min.Y, c)
		im.SetNRGBA(x, r.Max.Y-1, c)
	}
	for y := r.Min.Y; y < r.Max.Y; y++ {
		im.SetNRGBA(r.Min.X, y, c)
		im.SetNRGBA(r.Max.X-1, y, c)
	}
}
