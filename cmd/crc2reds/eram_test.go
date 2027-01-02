package main

import (
	"io"
	"path/filepath"
	"strings"
	"testing"

	"github.com/klauspost/compress/zstd"
)

func TestERAM(t *testing.T) {
	root, out := t.TempDir(), t.TempDir()
	const groups = `[{"name":"AREA","filterMenu":[{"id":"a"}],"bcgMenu":["LOW"],"videoMapIds":["B","A"]},{"name":"ALL","videoMapIds":["A"]}]`
	const src = `{"facility":{"id":"ZLA","eramConfiguration":{"geoMaps":` + groups + `}},"videoMaps":[{"id":"A","lastUpdatedAt":"now"},{"id":"B","lastUpdatedAt":"now"},{"id":"unused"}]}`
	center := filepath.Join(root, "ARTCCs/ZLA.json")
	putFile(t, center, []byte(src))
	for _, id := range []string{"A", "B"} {
		putFile(t, filepath.Join(root, "VideoMaps/ZLA", id+".geojson"), []byte(testGeoJSON))
	}
	if err := run([]string{"-product", "eram", "-in", root, "-out", out}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	dec, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer dec.Close()
	var b eramBundle
	if err := unpack(filepath.Join(out, "ZLA"+suffix), dec, &b); err != nil {
		t.Fatal(err)
	}
	if b.ARTCC != "ZLA" || b.Version != 1 || string(b.GeoMaps) != groups || len(b.VideoMaps) != 2 || b.VideoMaps[0].ID != "B" || b.VideoMaps[1].ID != "A" || !strings.Contains(string(b.VideoMaps[1].GeoJSON), "-73.12345678901234") {
		t.Fatal("lost menu, layer order or geometry")
	}
	before, err := readERAM(root, "ZLA")
	if err != nil {
		t.Fatal(err)
	}
	hash, err := before.sourceHash()
	if err != nil || hash == "" {
		t.Fatal(hash, err)
	}
	for _, change := range []string{strings.Replace(src, "LOW", "HIGH", 1), strings.Replace(src, "now", "later", 1)} {
		putFile(t, center, []byte(change))
		after, err := readERAM(root, "ZLA")
		if err != nil {
			t.Fatal(err)
		}
		if next, err := after.sourceHash(); err != nil || next == hash {
			t.Fatal("change missed", err)
		}
	}
	for _, bad := range []string{strings.Replace(src, `"B"`, `"missing"`, 1), strings.ReplaceAll(src, `"B"`, `"../bad"`), strings.Replace(src, groups, "null", 1)} {
		putFile(t, center, []byte(bad))
		if _, err := readERAM(root, "ZLA"); err == nil {
			t.Fatal("accepted invalid center", bad)
		}
	}
}
