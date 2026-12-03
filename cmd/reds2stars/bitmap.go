package main

import (
	"encoding/binary"
	"fmt"
	"path/filepath"
)

const (
	fontMagic   = "STBMFONT"
	cursorMagic = "STBMCURS"
	version     = 1
)

// All on-disk integers are explicit 32-bit little-endian values. No Go struct
// layouts, pointers, native-sized ints, or SDL enum ordinals are serialized.
func put32(dst []byte, values ...uint32) []byte {
	for _, v := range values {
		dst = binary.LittleEndian.AppendUint32(dst, v)
	}
	return dst
}

type glyphRecord struct {
	code, x, y, width, height uint32
	offsetX, offsetY, advance int32
}

type fontAtlas struct {
	index, pixelHeight, pointSize, nominalWidth, lineHeight uint32
	width, height                                           uint32
	glyphs                                                  []glyphRecord
	pixels                                                  []byte
}

func makeAtlas(src *monoFont, index, pixelHeight int) (fontAtlas, error) {
	var a fontAtlas
	if src == nil || src.Width <= 0 || src.Width > 4096 || src.Height <= 0 || src.Height > 4096 ||
		src.PointSize <= 0 || src.PointSize > 4096 || pixelHeight <= 0 || pixelHeight > 4096 ||
		len(src.Glyphs) == 0 || len(src.Glyphs) > 256 {
		return a, fmt.Errorf("invalid font metrics or glyph count (expected 1..256 STARS slots)")
	}
	maxW, maxH := 1, 1
	for code, g := range src.Glyphs {
		w, h := g.Bounds[0], g.Bounds[1]
		if w < 0 || w > 32 || h < 0 || h > 4096 || len(g.Bitmap) != h || (w == 0) != (h == 0) {
			return a, fmt.Errorf("glyph %d: invalid %dx%d bitmap with %d rows", code, w, h, len(g.Bitmap))
		}
		for _, v := range []int{g.StepX, g.Offset[0], g.Offset[1]} {
			if v < -32768 || v > 32767 {
				return a, fmt.Errorf("glyph %d: metric out of range", code)
			}
		}
		// Bits outside Bounds are not pixels. The renderer reads only w bits.
		maxW, maxH = max(maxW, w), max(maxH, h)
	}
	cellW, cellH := maxW+2, maxH+2 // One transparent texel around each glyph.
	w, h := 16*cellW, ((len(src.Glyphs)+15)/16)*cellH
	a = fontAtlas{
		index: uint32(index), pixelHeight: uint32(pixelHeight), pointSize: uint32(src.PointSize),
		nominalWidth: uint32(src.Width), lineHeight: uint32(src.Height),
		width: uint32(w), height: uint32(h), pixels: make([]byte, w*h),
	}
	for code, g := range src.Glyphs {
		x, y := (code%16)*cellW+1, (code/16)*cellH+1
		a.glyphs = append(a.glyphs, glyphRecord{
			code: uint32(code), x: uint32(x), y: uint32(y), width: uint32(g.Bounds[0]), height: uint32(g.Bounds[1]),
			offsetX: int32(g.Offset[0]), offsetY: int32(src.Height - g.Offset[1] - g.Bounds[1]), advance: int32(g.StepX),
		})
		for row, bits := range g.Bitmap {
			for col := 0; col < g.Bounds[0]; col++ {
				if bits&(uint32(1)<<uint(31-col)) != 0 {
					a.pixels[(y+row)*w+x+col] = 255
				}
			}
		}
	}
	return a, nil
}

func encodeFonts(fonts []fontAtlas) []byte {
	dst := put32([]byte(fontMagic), version, uint32(len(fonts)))
	for _, f := range fonts {
		dst = put32(dst, f.index, f.pixelHeight, f.pointSize, f.nominalWidth, f.lineHeight,
			f.width, f.height, uint32(len(f.glyphs)), uint32(len(f.pixels)))
		for _, g := range f.glyphs {
			dst = put32(dst, g.code, g.x, g.y, g.width, g.height, uint32(g.offsetX), uint32(g.offsetY), uint32(g.advance))
		}
		dst = append(dst, f.pixels...)
	}
	return dst
}

func fontFiles(root string) ([]outputFile, error) {
	data, err := readLiterals(filepath.Join(root, "stars", "assets", "font.go"))
	if err != nil {
		return nil, err
	}
	var fonts map[string]*monoFont
	if err := data.decode("StarsFonts", &fonts); err != nil {
		return nil, err
	}
	mapping, err := readLiterals(filepath.Join(root, "stars", "font.go"))
	if err != nil {
		return nil, err
	}
	var outputs []outputFile
	for _, set := range []struct{ file, names, sizes string }{
		{"a", "fontSetAFontNames", "fontSetASizes"},
		{"b", "fontSetBFontNames", "fontSetBSizes"},
		{"oa", "fontSetAOutlineFontNames", "fontSetASizes"},
		{"ob", "fontSetBOutlineFontNames", "fontSetBSizes"},
	} {
		var names [6]string
		var sizes [6]int
		if err := mapping.decode(set.names, &names); err != nil {
			return nil, err
		}
		if err := mapping.decode(set.sizes, &sizes); err != nil {
			return nil, err
		}
		var atlases []fontAtlas
		for i, name := range names {
			a, err := makeAtlas(fonts[name], i, sizes[i])
			if err != nil {
				return nil, fmt.Errorf("%s: %w", name, err)
			}
			atlases = append(atlases, a)
		}
		outputs = append(outputs, outputFile{filepath.Join("bmp", set.file+".bin.zst"), encodeFonts(atlases), "6 font sizes"})
	}
	return outputs, nil
}

func encodeCursors(cursors []*cursorBitmap) ([]byte, error) {
	dst := put32([]byte(cursorMagic), version, uint32(len(cursors)))
	for index, c := range cursors {
		if c == nil || c.Width <= 0 || c.Height <= 0 || c.Width > 4096 || c.Height > 4096 || len(c.Pixels) != c.Width*c.Height {
			return nil, fmt.Errorf("cursor %d: invalid dimensions or pixel count", index)
		}
		if c.Hotspot[0] < 0 || c.Hotspot[0] >= c.Width || c.Hotspot[1] < 0 || c.Hotspot[1] >= c.Height {
			return nil, fmt.Errorf("cursor %s: hotspot outside bitmap", c.Name)
		}
		dst = put32(dst, uint32(index), uint32(c.Width), uint32(c.Height),
			uint32(c.Hotspot[0]), uint32(c.Hotspot[1]), uint32(c.Width*4), uint32(len(c.Pixels)*4))
		for _, p := range c.Pixels {
			// Source uint32 is 0xRRGGBBAA; writing it little-endian would swap
			// channels. The texture payload is always the bytes R, G, B, A.
			dst = append(dst, byte(p>>24), byte(p>>16), byte(p>>8), byte(p))
		}
	}
	return dst, nil
}

func cursorFiles(root string) ([]outputFile, error) {
	data, err := readLiterals(filepath.Join(root, "stars", "assets", "cursors.go"))
	if err != nil {
		return nil, err
	}
	var cursors map[string]*cursorBitmap
	if err := data.decode("StarsCursors", &cursors); err != nil {
		return nil, err
	}
	pointer, err := dcbCursor()
	if err != nil {
		return nil, fmt.Errorf("default_arrow.cur: %w", err)
	}
	dcb, err := encodeCursors([]*cursorBitmap{pointer})
	if err != nil {
		return nil, err
	}
	var keyboard []*cursorBitmap
	for i := 0; i < 5; i++ {
		keyboard = append(keyboard, cursors[fmt.Sprintf("keyboard_1_%d", i)])
	}
	keys, err := encodeCursors(keyboard)
	if err != nil {
		return nil, fmt.Errorf("keyboard_1: %w", err)
	}
	return []outputFile{
		{filepath.Join("cur", "dcb.bin.zst"), dcb, "1 DCB pointer"},
		{filepath.Join("cur", "keyboard.bin.zst"), keys, "5 crosshair sizes"},
	}, nil
}
