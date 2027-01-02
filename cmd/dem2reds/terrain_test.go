//go:build libtiff

package main

import (
	"bytes"
	"encoding/binary"
	"math"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/klauspost/compress/zstd"
)

func TestGrid(t *testing.T) {
	for _, name := range []string{"n01w000", "n92w123", "n23e180", "../bad", "N40W078"} {
		if _, err := parseTile(name); err == nil {
			t.Fatal(name)
		}
	}
	src := make([]int16, block*block)
	src[0], src[1], src[block*2+2] = -12, 6, 15
	src[3] = missing
	src[block*block-1] = 36
	for _, step := range []int{1, 3, 6} {
		raw := encode(src, block, 380, -780, step, nil)
		if len(raw) != header+6*(block/step)*(block/step) || !bytes.Equal(raw, encode(src, block, 380, -780, step, nil)) {
			t.Fatal(step)
		}
		if step == 3 {
			want := []int16{1, -12, 15, missing, missing, missing}
			for i, v := range want {
				if int16(binary.LittleEndian.Uint16(raw[header+i*2:])) != v {
					t.Fatal(i)
				}
			}
			if binary.LittleEndian.Uint16(raw[len(raw)-2:]) != 36 {
				t.Fatal("last pixel")
			}
		}
	}
}

// A synthetic GeoTIFF with one repeated 512x512 tile, sufficient to exercise
// real libtiff decoding and overlap cropping without shipping a large fixture.
func fixture(pad int) []byte {
	const start = 4096
	b := make([]byte, start+512*512*4)
	le := binary.LittleEndian
	copy(b, "II")
	le.PutUint16(b[2:], 42)
	le.PutUint32(b[4:], 8)
	cursor, data := 10, 512
	field := func(tag, typ, n, v int) {
		le.PutUint16(b[cursor:], uint16(tag))
		le.PutUint16(b[cursor+2:], uint16(typ))
		le.PutUint32(b[cursor+4:], uint32(n))
		le.PutUint32(b[cursor+8:], uint32(v))
		cursor += 12
	}
	for _, tag := range []int{256, 257} {
		field(tag, 4, 1, degree+2*pad)
	}
	field(258, 3, 1, 32)
	field(259, 3, 1, 1)
	field(262, 3, 1, 1)
	field(277, 3, 1, 1)
	field(322, 4, 1, 512)
	field(323, 4, 1, 512)
	for _, tag := range []int{324, 325} {
		field(tag, 4, 64, data)
		v := start
		if tag == 325 {
			v = 512 * 512 * 4
		}
		for range 64 {
			le.PutUint32(b[data:], uint32(v))
			data += 4
		}
	}
	field(339, 3, 1, 3)
	field(33550, 12, 3, data)
	field(33922, 12, 6, data+24)
	for _, v := range []float64{1. / degree, 1. / degree, 0, 0, 0, 0, -78 - float64(pad)/degree, 39 + float64(pad)/degree, 0} {
		le.PutUint64(b[data:], math.Float64bits(v))
		data += 8
	}
	field(34735, 3, 12, data)
	for _, v := range []uint16{1, 1, 0, 2, 1025, 0, 1, 1, 2048, 0, 1, 4269} {
		le.PutUint16(b[data:], v)
		data += 2
	}
	field(42113, 2, 8, data)
	copy(b[data:], "-999999")
	le.PutUint16(b[8:], uint16((cursor-10)/12))
	i := start + 4*(pad*512+pad)
	le.PutUint32(b[i:], math.Float32bits(30.48))
	le.PutUint32(b[i+4:], math.Float32bits(-999999))
	le.PutUint32(b[i+8:], math.Float32bits(-3.048))
	le.PutUint32(b[i+12:], math.Float32bits(float32(math.NaN())))
	return b
}

type response []byte

func (r response) RoundTrip(req *http.Request) (*http.Response, error) {
	w := httptest.NewRecorder()
	w.Write(r)
	return w.Result(), nil
}

func TestSource(t *testing.T) {
	for _, pad := range []int{2, 6} {
		dir := t.TempDir()
		target, _ := parseTile("n39w078")
		path := filepath.Join(dir, "USGS_1_n39w078.tif")
		data := fixture(pad)
		client := &http.Client{Transport: response(data)}
		src, _, err := acquire(client, dir, target, true)
		client.Transport = response(nil)
		if err != nil {
			t.Fatal(err)
		}
		if src[0] != 100 || src[1] != missing || src[2] != -10 || src[3] != missing {
			t.Fatal(src[:4])
		}
		if _, _, err = acquire(client, dir, target, true); err != nil {
			t.Fatal(err)
		}
		wrong, _ := parseTile("n40w078")
		if _, err = readDEM(path, wrong); err == nil {
			t.Fatal("wrong tie point")
		}
		if err = os.WriteFile(path, []byte("broken"), 0600); err != nil {
			t.Fatal(err)
		}
		if _, _, err = acquire(client, dir, target, true); err == nil || !strings.Contains(err.Error(), "checksum mismatch") {
			t.Fatal(err)
		}
	}
}

func TestInvalidDownload(t *testing.T) {
	dir := t.TempDir()
	target, _ := parseTile("n39w078")
	client := &http.Client{Transport: response(fixture(6)[:128])}
	if _, _, err := acquire(client, dir, target, true); err == nil {
		t.Fatal("truncated input accepted")
	}
	entries, err := os.ReadDir(dir)
	if err != nil || len(entries) > 0 {
		t.Fatal("bad download persisted", entries, err)
	}
}

func TestCompile(t *testing.T) {
	enc, err := zstd.NewWriter(nil, zstd.WithEncoderConcurrency(1))
	if err != nil {
		t.Fatal(err)
	}
	defer enc.Close()
	dir := t.TempDir()
	src := make([]int16, degree*degree)
	src[0] = 90
	tile, _ := parseTile("n39w078")
	if _, err = compile(dir, tile, src, 3, enc, nil); err != nil {
		t.Fatal(err)
	}
	f, err := os.ReadFile(filepath.Join(dir, "v1/3/389/-780.zst"))
	if err != nil {
		t.Fatal(err)
	}
	dec, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer dec.Close()
	raw, err := dec.DecodeAll(f, nil)
	if err != nil || !bytes.Equal(raw, encode(src, degree, 389, -780, 3, nil)) {
		t.Fatal(err)
	}
}
