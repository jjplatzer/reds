//go:build libtiff

// Command dem2stars compiles USGS 1 arc-second 3DEP tiles for offline use.
package main

import (
	"encoding/binary"
	"fmt"
	"math"
	"os"
	"path/filepath"
	"regexp"
	"strconv"

	"github.com/klauspost/compress/zstd"
)

const (
	degree  = 3600
	block   = degree / 10
	missing = -32768
	header  = 16
)

type tile struct {
	name        string
	north, west int
}

var namePattern = regexp.MustCompile("^n[0-9]{2}[we][0-9]{3}$")

func parseTile(name string) (tile, error) {
	if !namePattern.MatchString(name) {
		return tile{}, fmt.Errorf("invalid USGS tile %q", name)
	}
	n, _ := strconv.Atoi(name[1:3])
	w, _ := strconv.Atoi(name[4:])
	if name[3] == 'w' {
		w = -w
	}
	if n < 1 || n > 90 || w < -180 || w >= 180 || name[3] == 'w' && w == 0 {
		return tile{}, fmt.Errorf("out of range %q", name)
	}
	return tile{name, n, w}, nil
}

// For partially missing cells the valid samples cannot bound the terrain.
func cell(src []int16, stride, step int) (int16, int16, int16) {
	lo, hi, sum := int16(32767), int16(missing), 0
	for y := range step {
		for _, h := range src[y*stride : y*stride+step] {
			if h == missing {
				return missing, missing, missing
			}
			lo = min(lo, h)
			hi = max(hi, h)
			sum += int(h)
		}
	}
	return int16(math.Round(float64(sum) / float64(step*step))), lo, hi
}

type metrics struct {
	bytes, samples, absolute int64
	errors                   [65536]int64
}

func (m *metrics) add(src []int16, stride, step int, mean int16) {
	if mean == missing {
		return
	}
	for y := range step {
		for _, z := range src[y*stride : y*stride+step] {
			d := int(mean) - int(z)
			if d < 0 {
				d = -d
			}
			m.errors[d]++
			m.samples++
			m.absolute += int64(d)
		}
	}
}

func (m *metrics) String() string {
	if m.samples == 0 {
		return "no valid samples"
	}
	var n int64
	for d, count := range m.errors {
		n += count
		if n*100 >= 95*m.samples {
			return fmt.Sprintf("%d bytes, %d samples, MAE %.2f ft, P95 %d ft", m.bytes, m.samples, float64(m.absolute)/float64(m.samples), d)
		}
	}
	panic("invalid histogram")
}

// One independent frame per tenth of a degree. Rows run north to south.
func encode(src []int16, stride, south, west, step int, stats *metrics) []byte {
	side := block / step
	data := make([]byte, header, header+side*side*6)
	copy(data, "RDEM")
	le := binary.LittleEndian
	le.PutUint16(data[4:], 1)
	le.PutUint16(data[6:], uint16(step))
	le.PutUint32(data[8:], uint32(south))
	le.PutUint32(data[12:], uint32(west))
	for y := range side {
		for x := range side {
			p := src[(y*stride+x)*step:]
			mean, lo, hi := cell(p, stride, step)
			if stats != nil {
				stats.add(p, stride, step, mean)
			}
			data = le.AppendUint16(data, uint16(mean))
			data = le.AppendUint16(data, uint16(lo))
			data = le.AppendUint16(data, uint16(hi))
		}
	}
	return data
}

func tilePath(out string, step, south, west int) string {
	return filepath.Join(out, fmt.Sprintf("v1/%d/%d/%d.zst", step, south, west))
}

func compile(out string, t tile, src []int16, step int, enc *zstd.Encoder, stats *metrics) (int64, error) {
	var total int64
	for y := range 10 {
		for x := range 10 {
			south, west := t.north*10-1-y, t.west*10+x
			raw := encode(src[(y*degree+x)*block:], degree, south, west, step, stats)
			packed := enc.EncodeAll(raw, nil)
			total += int64(len(packed))
			name := tilePath(out, step, south, west)
			if err := atomicWrite(name, packed); err != nil {
				return 0, err
			}
		}
	}
	if stats != nil {
		stats.bytes += total
	}
	return total, nil
}

func atomicWrite(name string, data []byte) error {
	dir := filepath.Dir(name)
	if err := os.MkdirAll(dir, 0755); err != nil {
		return err
	}
	f, err := os.CreateTemp(dir, ".dem-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	_, err = f.Write(data)
	if e := f.Close(); err == nil {
		err = e
	}
	if err != nil {
		return err
	}
	if err = os.Chmod(f.Name(), 0644); err != nil {
		return err
	}
	return os.Rename(f.Name(), name)
}
