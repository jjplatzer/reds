package main

import (
	_ "embed"
	"encoding/binary"
	"fmt"
)

//go:embed default_arrow.cur
var dcbSource []byte

// Decode the single monochrome DIB in the supplied Windows cursor.
func dcbCursor() (*cursorBitmap, error) {
	b := dcbSource
	le := binary.LittleEndian
	if len(b) < 22 || le.Uint16(b) != 0 || le.Uint16(b[2:]) != 2 || le.Uint16(b[4:]) != 1 {
		return nil, fmt.Errorf("invalid cursor directory")
	}
	offset := int64(le.Uint32(b[18:]))
	length := int64(le.Uint32(b[14:]))
	if offset < 22 || length < 48 || offset+length > int64(len(b)) {
		return nil, fmt.Errorf("invalid cursor image length")
	}
	dib := b[offset : offset+length]
	w, h := int(b[6]), int(b[7])
	stride := (w + 31) / 32 * 4
	if w == 0 || h == 0 || le.Uint32(dib) != 40 || le.Uint32(dib[4:]) != uint32(w) || le.Uint32(dib[8:]) != uint32(2*h) ||
		le.Uint16(dib[12:]) != 1 || le.Uint16(dib[14:]) != 1 || le.Uint32(dib[16:]) != 0 || len(dib) != 48+2*h*stride {
		return nil, fmt.Errorf("expected an uncompressed monochrome cursor")
	}
	c := &cursorBitmap{Width: w, Height: h, Hotspot: [2]int{int(le.Uint16(b[10:])), int(le.Uint16(b[12:]))}, Pixels: make([]uint32, w*h)}
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			pos := (h-1-y)*stride + x/8
			mask := byte(0x80) >> (x % 8)
			index := 0
			if dib[48+pos]&mask != 0 {
				index = 1
			}
			if dib[48+h*stride+pos]&mask != 0 {
				if index != 0 {
					return nil, fmt.Errorf("inverting cursor pixels cannot be stored as RGBA")
				}
				continue
			}
			color := dib[40+4*index:]
			c.Pixels[y*w+x] = uint32(color[2])<<24 | uint32(color[1])<<16 | uint32(color[0])<<8 | 255
		}
	}
	return c, nil
}
