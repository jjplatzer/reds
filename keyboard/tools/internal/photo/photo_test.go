package photo

import (
	"image"
	"image/color"
	"math"
	"testing"
)

func TestHomography(t *testing.T) {
	h := Homography()
	for i, p := range [4][2]float64{{0, 0}, {10, 0}, {10, 6}, {0, 6}} {
		x, y := p[0], p[1]
		z := h[6]*x + h[7]*y + 1
		u, v := (h[0]*x+h[1]*y+h[2])/z, (h[3]*x+h[4]*y+h[5])/z
		if math.Abs(u-corners[i][0]) > 1e-10 || math.Abs(v-corners[i][1]) > 1e-10 {
			t.Fatal("calibration mismatch")
		}
	}
}
func TestComponents(t *testing.T) {
	m := image.NewGray(image.Rect(10, 20, 20, 30))
	for y := 22; y < 25; y++ {
		for x := 12; x < 14; x++ {
			m.SetGray(x, y, color.Gray{255})
		}
	}
	m.SetGray(18, 28, color.Gray{255})
	c := Components(m, 2)
	if len(c) != 1 || c[0].Area != 6 || c[0].Box != image.Rect(12, 22, 14, 25) {
		t.Fatalf("%+v", c)
	}
}
