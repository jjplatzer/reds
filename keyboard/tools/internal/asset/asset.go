// Package asset contains shared build-time schemas. All image bounds are half-open.
package asset

import (
	"encoding/json"
	"fmt"
	_ "golang.org/x/image/webp"
	"image"
	"image/color"
	_ "image/jpeg"
	"image/png"
	"os"
	"path/filepath"
	"sort"
)

type Point [2]float64
type Outline struct {
	Contours    [][]Point `json:"contours"`
	Advance     float64   `json:"advance"`
	LeftBearing float64   `json:"left_bearing"`
}
type Geometry struct {
	ReferenceWeight int                           `json:"reference_weight"`
	CapHeight       float64                       `json:"cap_height"`
	Weights         map[string]map[string]Outline `json:"weights"`
}
type Glyph struct {
	Weight    string     `json:"weight,omitempty"`
	Rect      [4]int     `json:"rect"`
	UV        [4]float64 `json:"uv"`
	InkBounds [4]float64 `json:"inkBounds"`
	Advance   float64    `json:"advance"`
}
type Atlas struct {
	Font          string           `json:"font"`
	DefaultWeight string           `json:"defaultWeight"`
	Stroke        int              `json:"stroke"`
	Texture       string           `json:"texture"`
	Format        string           `json:"format"`
	Size          [2]int           `json:"size"`
	CapHeight     int              `json:"capHeight"`
	UnitsPerEm    int              `json:"unitsPerEm"`
	PixelsPerUnit float64          `json:"pixelsPerUnit"`
	SpaceAdvance  float64          `json:"spaceAdvance"`
	Glyphs        map[string]Glyph `json:"glyphs"`
}
type Bitmap struct {
	ID    string
	Mask  *image.Gray
	Glyph Glyph
}

const Inventory = "ABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789+/•*△↖↑↗←→↙↓↘"

func ID(r rune) string { return fmt.Sprintf("U+%04X", r) }
func Weight(r rune) string {
	if r == '*' || r == '△' || r == '•' {
		return "Medium"
	}
	return "Heavy"
}
func ReadJSON(path string, out any) error {
	b, e := os.ReadFile(path)
	if e != nil {
		return e
	}
	return json.Unmarshal(b, out)
}
func WriteJSON(path string, v any) error {
	b, e := json.MarshalIndent(v, "", "  ")
	if e != nil {
		return e
	}
	return Write(path, append(b, '\n'))
}
func Write(path string, b []byte) error {
	if e := os.MkdirAll(filepath.Dir(path), 0755); e != nil {
		return e
	}
	f, e := os.CreateTemp(filepath.Dir(path), ".tmp-*")
	if e != nil {
		return e
	}
	defer os.Remove(f.Name())
	_, e = f.Write(b)
	ce := f.Close()
	if e != nil {
		return e
	}
	if ce != nil {
		return ce
	}
	return os.Rename(f.Name(), path)
}
func PNG(path string, im image.Image) error {
	if e := os.MkdirAll(filepath.Dir(path), 0755); e != nil {
		return e
	}
	f, e := os.CreateTemp(filepath.Dir(path), ".png-*")
	if e != nil {
		return e
	}
	defer os.Remove(f.Name())
	e = png.Encode(f, im)
	ce := f.Close()
	if e != nil {
		return e
	}
	if ce != nil {
		return ce
	}
	return os.Rename(f.Name(), path)
}
func Load(path string) (image.Image, error) {
	f, e := os.Open(path)
	if e != nil {
		return nil, e
	}
	defer f.Close()
	im, _, e := image.Decode(f)
	if e != nil {
		return nil, fmt.Errorf("decode %s: %w (use PNG or JPEG; a .png filename alone does not establish its format)", path, e)
	}
	return im, nil
}
func Ink(im *image.Gray) image.Rectangle {
	r := im.Bounds()
	x0, y0, x1, y1 := r.Max.X, r.Max.Y, r.Min.X, r.Min.Y
	for y := r.Min.Y; y < r.Max.Y; y++ {
		for x := r.Min.X; x < r.Max.X; x++ {
			if im.GrayAt(x, y).Y > 0 {
				if x < x0 {
					x0 = x
				}
				if y < y0 {
					y0 = y
				}
				if x+1 > x1 {
					x1 = x + 1
				}
				if y+1 > y1 {
					y1 = y + 1
				}
			}
		}
	}
	if x1 <= x0 || y1 <= y0 {
		return image.Rectangle{}
	}
	return image.Rect(x0, y0, x1, y1)
}

// Pack uses deterministic height-sorted shelves. Padding is not included in UVs.
func Pack(items []Bitmap, size, pad int) (*image.Gray, map[string]Glyph, error) {
	if size <= 0 || pad < 0 {
		return nil, nil, fmt.Errorf("invalid atlas dimensions")
	}
	items = append([]Bitmap(nil), items...)
	sort.Slice(items, func(i, j int) bool {
		a, b := items[i], items[j]
		if a.Mask.Bounds().Dy() != b.Mask.Bounds().Dy() {
			return a.Mask.Bounds().Dy() > b.Mask.Bounds().Dy()
		}
		return a.ID < b.ID
	})
	im := image.NewGray(image.Rect(0, 0, size, size))
	out := map[string]Glyph{}
	x, y, h := pad, pad, 0
	for _, it := range items {
		r := it.Mask.Bounds()
		w, gh := r.Dx(), r.Dy()
		if w <= 0 || gh <= 0 || w+2*pad > size {
			return nil, nil, fmt.Errorf("invalid glyph %s", it.ID)
		}
		if x+w+pad > size {
			x = pad
			y += h + 2*pad
			h = 0
		}
		if y+gh+pad > size {
			return nil, nil, fmt.Errorf("atlas %d too small at %s", size, it.ID)
		}
		if _, ok := out[it.ID]; ok {
			return nil, nil, fmt.Errorf("duplicate %s", it.ID)
		}
		for j := 0; j < gh; j++ {
			for i := 0; i < w; i++ {
				im.SetGray(x+i, y+j, color.Gray{it.Mask.GrayAt(r.Min.X+i, r.Min.Y+j).Y})
			}
		}
		g := it.Glyph
		g.Rect = [4]int{x, y, w, gh}
		g.UV = [4]float64{float64(x) / float64(size), float64(y) / float64(size), float64(x+w) / float64(size), float64(y+gh) / float64(size)}
		out[it.ID] = g
		x += w + 2*pad
		if gh > h {
			h = gh
		}
	}
	return im, out, nil
}
