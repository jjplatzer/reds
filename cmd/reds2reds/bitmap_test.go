package main

import (
	"bytes"
	"encoding/binary"
	"io"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"

	"github.com/klauspost/compress/zstd"
)

func testFile(t *testing.T, path, data string) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, []byte(data), 0o644); err != nil {
		t.Fatal(err)
	}
}

func fixture(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	testFile(t, filepath.Join(root, "stars", "assets", "font.go"), `package assets
var StarsFonts = map[string]*renderer.MonoBitmapFont{
 "test": {PointSize:20, Width:5, Height:7, Glyphs:[]renderer.MonoBitmapGlyph{
  0: {Name:"space",StepX:5},
  1: {Name:"asymmetric",StepX:4,Bounds:[2]int{3,2},Offset:[2]int{-1,1},Bitmap:[]uint32{0xA0000000,0x40000000}},
 }},
}`)
	testFile(t, filepath.Join(root, "stars", "font.go"), `package stars
var (
 fontSetASizes = [6]int{7,8,9,10,11,12}
 fontSetBSizes = [6]int{13,14,15,16,17,18}
 fontSetAFontNames = [6]string{"test","test","test","test","test","test"}
 fontSetBFontNames = fontSetAFontNames
 fontSetAOutlineFontNames = fontSetAFontNames
 fontSetBOutlineFontNames = fontSetAFontNames
)
`)
	testFile(t, filepath.Join(root, "stars", "assets", "cursors.go"), `package assets
var DcbCursor = &renderer.CursorBitmap{Name:"pointer",Width:2,Height:1,Hotspot:[2]int{1,0},Pixels:[]uint32{0x11223344,0x000000FF}}
var StarsCursors = map[string]*renderer.CursorBitmap{
 "dcb_cursor_0":DcbCursor,
 "dcb_cursor_1": {Name:"unused",Width:1,Height:1,Pixels:[]uint32{0xFFFFFFFF}},
 "keyboard_1_0":DcbCursor,"keyboard_1_1":DcbCursor,"keyboard_1_2":DcbCursor,"keyboard_1_3":DcbCursor,"keyboard_1_4":DcbCursor,
 "keyboard_1_5":nil, "keyboard_2_0":nil,
}`)
	return root
}

func readBundle(t *testing.T, path string) []byte {
	t.Helper()
	data, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	z, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer z.Close()
	raw, err := z.DecodeAll(data, nil)
	if err != nil {
		t.Fatal(err)
	}
	return raw
}

func u32(data []byte, at int) uint32 { return binary.LittleEndian.Uint32(data[at : at+4]) }

func TestExportFormatAndPixels(t *testing.T) {
	root, out := fixture(t), t.TempDir()
	args := []string{"-in", root, "-out", out}
	if err := run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	for _, name := range []string{"a", "b", "oa", "ob"} {
		data := readBundle(t, filepath.Join(out, "bmp", "stars", name+".bin.zst"))
		if string(data[:8]) != "STBMFONT" || u32(data, 8) != 1 || u32(data, 12) != 6 {
			t.Fatal("wrong font header")
		}
		offset := 16
		for i := 0; i < 6; i++ {
			wantSize := 7 + i
			if name == "b" || name == "ob" {
				wantSize += 6
			}
			wantHeader := []uint32{uint32(i), uint32(wantSize), 20, 5, 7, 80, 4, 2, 320}
			for j, want := range wantHeader {
				if got := u32(data, offset+j*4); got != want {
					t.Fatalf("%s size %d header word %d: got %d want %d", name, i, j, got, want)
				}
			}
			offset += 36
			// Empty glyphs still carry spacing. OffsetY is the top-origin offset.
			wantGlyphs := []uint32{0, 1, 1, 0, 0, 0, 7, 5, 1, 6, 1, 3, 2, 0xffffffff, 4, 4}
			for j, want := range wantGlyphs {
				if got := u32(data, offset+j*4); got != want {
					t.Fatalf("glyph word %d: got %d want %d", j, got, want)
				}
			}
			offset += 64
			pixels := make([]byte, 320)
			pixels[80+6], pixels[80+8], pixels[160+7] = 255, 255, 255
			if !bytes.Equal(data[offset:offset+320], pixels) {
				t.Fatal("glyph orientation, bit order, or transparent padding changed")
			}
			offset += 320
		}
		if offset != len(data) {
			t.Fatal("unexpected trailing font data")
		}
	}
	for _, tc := range []struct {
		name  string
		count int
	}{{"dcb", 1}, {"keyboard", 5}} {
		data := readBundle(t, filepath.Join(out, "cur", tc.name+".bin.zst"))
		if string(data[:8]) != "STBMCURS" || u32(data, 8) != 1 || int(u32(data, 12)) != tc.count {
			t.Fatal("wrong cursor header or exported unused cursors")
		}
		offset := 16
		if tc.name == "dcb" {
			if u32(data, 20) != 10 || u32(data, 24) != 16 || u32(data, 28) != 1 || u32(data, 32) != 1 || len(data) != 44+10*16*4 {
				t.Fatal("wrong left_ptr geometry")
			}
			pixels := data[44:]
			if !bytes.Equal(pixels[:4], []byte{0, 0, 0, 255}) || !bytes.Equal(pixels[8:12], []byte{0, 0, 0, 0}) || !bytes.Equal(pixels[44:48], []byte{255, 255, 255, 255}) {
				t.Fatal("expected black outline, transparent background and white tip")
			}
			continue
		}
		for i := 0; i < tc.count; i++ {
			for j, want := range []uint32{uint32(i), 2, 1, 1, 0, 8, 8} {
				if u32(data, offset+j*4) != want {
					t.Fatal("wrong cursor dimensions/hotspot/stride")
				}
			}
			offset += 28
			if !bytes.Equal(data[offset:offset+8], []byte{0x11, 0x22, 0x33, 0x44, 0, 0, 0, 255}) {
				t.Fatal("cursor channel order changed or black outline became transparent")
			}
			offset += 8
		}
		if offset != len(data) {
			t.Fatal("unexpected trailing cursor data")
		}
	}
	before, err := os.ReadFile(filepath.Join(out, "bmp", "stars", "a.bin.zst"))
	if err != nil {
		t.Fatal(err)
	}
	if err := run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	after, err := os.ReadFile(filepath.Join(out, "bmp", "stars", "a.bin.zst"))
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(before, after) {
		t.Fatal("export is not deterministic")
	}
}

func TestCommandsAndFailurePreserveOutputs(t *testing.T) {
	root, out := fixture(t), t.TempDir()
	if err := run([]string{"fonts", "-in", root, "-out", out}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(out, "cur")); !os.IsNotExist(err) {
		t.Fatal("fonts command wrote cursors")
	}
	target := filepath.Join(out, "bmp", "stars", "a.bin.zst")
	before, _ := os.ReadFile(target)
	// Failure in cursor validation must not replace an existing font bundle.
	testFile(t, filepath.Join(root, "stars", "assets", "cursors.go"), "package assets\nvar StarsCursors = map[string]*renderer.CursorBitmap{}")
	if err := run([]string{"-in", root, "-out", out}, io.Discard, io.Discard); err == nil {
		t.Fatal("missing cursor accepted")
	}
	after, _ := os.ReadFile(target)
	if !bytes.Equal(before, after) {
		t.Fatal("failed conversion modified existing font")
	}
	for _, args := range [][]string{{"bad"}, {"fonts", "-out", ""}, {"fonts", "extra"}} {
		if err := run(args, io.Discard, io.Discard); err == nil {
			t.Fatalf("accepted %v", args)
		}
	}
	root, out = fixture(t), t.TempDir()
	if err := os.Remove(filepath.Join(root, "stars", "assets", "font.go")); err != nil {
		t.Fatal(err)
	}
	if err := run([]string{"cursors", "-in", root, "-out", out}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(out, "bmp")); !os.IsNotExist(err) {
		t.Fatal("cursors command wrote fonts")
	}
}

func TestInvalidBitmaps(t *testing.T) {
	for _, g := range []monoGlyph{
		{Bounds: [2]int{33, 1}, Bitmap: []uint32{0}},
		{Bounds: [2]int{3, 2}, Bitmap: []uint32{0}},
		{Bounds: [2]int{-1, 0}},
		{Offset: [2]int{0, 100000}},
	} {
		if _, err := makeAtlas(&monoFont{PointSize: 1, Width: 1, Height: 2, Glyphs: []monoGlyph{g}}, 0, 2); err == nil {
			t.Fatalf("accepted bad glyph %+v", g)
		}
	}
	for _, c := range []*cursorBitmap{nil, {Width: 2, Height: 1, Pixels: []uint32{0}}, {Width: 1, Height: 1, Hotspot: [2]int{1, 0}, Pixels: []uint32{0}}} {
		if _, err := encodeCursors([]*cursorBitmap{c}); err == nil {
			t.Fatal("accepted invalid cursor")
		}
	}
}

func TestLiteralReader(t *testing.T) {
	path := filepath.Join(t.TempDir(), "literal.go")
	testFile(t, path, `package assets
var Numbers = []uint32{2:0b101,0xFFFFFFFF,0:0}
var Signed = [2]int{-2,+3}
var Cycle = Cycle
var Dynamic = make([]uint32, 3)
var Duplicate = []uint32{0:1,0:2}
var Huge = []uint32{65536:1}
var Overflow = []uint32{0x100000000}
var Unknown = &renderer.CursorBitmap{NewField:1}
`)
	l, err := readLiterals(path)
	if err != nil {
		t.Fatal(err)
	}
	var values []uint32
	if err := l.decode("Numbers", &values); err != nil {
		t.Fatal(err)
	}
	if !reflect.DeepEqual(values, []uint32{0, 0, 5, 0xffffffff}) {
		t.Fatalf("wrong sparse indexes: %v", values)
	}
	var signed [2]int
	if err := l.decode("Signed", &signed); err != nil || signed != [2]int{-2, 3} {
		t.Fatalf("signed literals: %v, %v", signed, err)
	}
	for _, name := range []string{"Missing", "Cycle", "Dynamic", "Duplicate", "Huge", "Overflow"} {
		if err := l.decode(name, &values); err == nil || !strings.Contains(err.Error(), path) {
			t.Fatalf("expected contextual error for %s, got %v", name, err)
		}
	}
	var cursor *cursorBitmap
	if err := l.decode("Unknown", &cursor); err == nil {
		t.Fatal("unknown field accepted")
	}
}
