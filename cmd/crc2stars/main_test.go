package main

import (
	"bytes"
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"reflect"
	"strings"
	"testing"

	"github.com/klauspost/compress/zstd"
)

const testGeoJSON = `{"type":"FeatureCollection","features":[
 {"type":"Feature","geometry":null,"properties":{"isTextDefaults":true,"size":2}},
 {"type":"Feature","geometry":{"type":"LineString","coordinates":[[-73.12345678901234,40.2],[-73.3,40.4]]},"properties":{"style":"ShortDashed"}},
 {"type":"Feature","geometry":{"type":"Polygon","coordinates":[[[-74,40],[-73,40],[-73,41],[-74,40]]]},"properties":{}},
 {"type":"Feature","geometry":{"type":"Point","coordinates":[-73,40]},"properties":{"text":["LABEL"],"xOffset":2}}
]}`

func putFile(t *testing.T, path string, data []byte) {
	t.Helper()
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(path, data, 0o644); err != nil {
		t.Fatal(err)
	}
}

func fixture(t *testing.T) string {
	t.Helper()
	root := t.TempDir()
	// M2 and M1 deliberately share a STARS number. M2 must stay first.
	// The child TRACON must not contribute maps to its parent's bundle.
	zny := `{"facility":{"id":"ZNY","type":"Artcc","childFacilities":[
 {"id":"N90","name":"New York TRACON","type":"Tracon","starsConfiguration":{"videoMapIds":["M2","M1","M2"]},"childFacilities":[
  {"id":"N91","type":"Tracon","starsConfiguration":{"videoMapIds":["M3"]}},
  {"id":"TWR","type":"Atct","starsConfiguration":{"videoMapIds":["M3"]}}]},
 {"id":"ABE","type":"AtctTracon","starsConfiguration":{"videoMapIds":["M3"]}},
 {"id":"MAF","type":"AtctRapcon","starsConfiguration":{"videoMapIds":["M3"]}},
 {"id":"RAP","type":"AtctRapcon","starsConfiguration":{"videoMapIds":["M3"]}},
 {"id":"NON","type":"Tracon"},
 {"id":"EMPTY","type":"Tracon","starsConfiguration":{"videoMapIds":[]}}]},
 "videoMaps":[
 {"id":"M1","name":"First","starsId":7},
 {"id":"M2","name":"Second","shortName":"BASE","starsId":7,"starsBrightnessCategory":"B","starsAlwaysVisible":true,"tdmOnly":true},
 {"id":"M3","name":"Child"},
 {"id":"UNUSED","name":"Not referenced"}]}`
	zbw := `{"facility":{"id":"ZBW","type":"Artcc","childFacilities":[
 {"id":"A90","type":"Tracon","starsConfiguration":{"videoMapIds":["M1"]}}]},
 "videoMaps":[{"id":"M1","name":"Other ARTCC","starsId":1}]}`
	putFile(t, filepath.Join(root, "ARTCCs", "ZNY.json"), append([]byte{0xef, 0xbb, 0xbf}, []byte(zny)...))
	putFile(t, filepath.Join(root, "ARTCCs", "ZBW.json"), []byte(zbw))
	putFile(t, filepath.Join(root, "ARTCCs", "._ZNY.json"), []byte("ignored macOS metadata"))
	for _, artcc := range []string{"ZNY", "ZBW"} {
		for _, id := range []string{"M1", "M2", "M3"} {
			putFile(t, filepath.Join(root, "VideoMaps", artcc, id+".geojson"), append([]byte{0xef, 0xbb, 0xbf}, []byte(testGeoJSON)...))
		}
	}
	return root
}

func readBundle(t *testing.T, path string) mapBundle {
	t.Helper()
	compressed, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	decoder, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer decoder.Close()
	raw, err := decoder.DecodeAll(compressed, nil)
	if err != nil {
		t.Fatal(err)
	}
	var bundle mapBundle
	if err := json.Unmarshal(raw, &bundle); err != nil {
		t.Fatal(err)
	}
	return bundle
}

func TestSelectedExport(t *testing.T) {
	root, out := fixture(t), t.TempDir()
	args := []string{"-in", root, "-out", out, "-tracons", "n90, A90", "N90"}
	if err := run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	entries, err := os.ReadDir(out)
	if err != nil || len(entries) != 2 {
		t.Fatalf("expected only two selected bundles, got %v, %v", entries, err)
	}
	n90Path := filepath.Join(out, "N90.json.zst")
	n90 := readBundle(t, n90Path)
	if n90.Version != 1 || n90.TRACON != "N90" || n90.ARTCC != "ZNY" || n90.Name != "New York TRACON" {
		t.Fatalf("incorrect bundle header: %+v", n90)
	}
	if len(n90.VideoMaps) != 2 || n90.VideoMaps[0].ID != "M2" || n90.VideoMaps[1].ID != "M1" {
		t.Fatalf("incorrect membership/order: %+v", n90.VideoMaps)
	}
	m := n90.VideoMaps[0]
	if m.ShortName != "BASE" || m.STARSID == nil || *m.STARSID != 7 || m.BrightnessCategory != "B" || !m.STARSAlwaysVisible || !m.TDMOnly {
		t.Fatalf("lost map metadata: %+v", m)
	}
	if n90.VideoMaps[1].BrightnessCategory != "A" {
		t.Fatal("missing brightness category should default to A")
	}
	var compact bytes.Buffer
	if err := json.Compact(&compact, []byte(testGeoJSON)); err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(m.GeoJSON, compact.Bytes()) {
		t.Fatalf("GeoJSON properties, geometry or precision changed: %s", m.GeoJSON)
	}
	a90 := readBundle(t, filepath.Join(out, "A90.json.zst"))
	if a90.ARTCC != "ZBW" || len(a90.VideoMaps) != 1 || a90.VideoMaps[0].Name != "Other ARTCC" {
		t.Fatalf("map resolved from wrong ARTCC: %+v", a90)
	}
	before, _ := os.ReadFile(n90Path)
	if err := run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	after, _ := os.ReadFile(n90Path)
	if !bytes.Equal(before, after) {
		t.Fatal("repeated export changed compressed bytes")
	}
}

func TestAllCivilianTRACONs(t *testing.T) {
	root, out := fixture(t), t.TempDir()
	if err := run([]string{"-in", root, "-out", out}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	entries, err := os.ReadDir(out)
	if err != nil {
		t.Fatal(err)
	}
	var names []string
	for _, e := range entries {
		names = append(names, e.Name())
	}
	if !reflect.DeepEqual(names, []string{"A90.json.zst", "ABE.json.zst", "EMPTY.json.zst", "MAF.json.zst", "N90.json.zst", "N91.json.zst"}) {
		t.Fatalf("wrong facilities exported: %v", names)
	}
	if empty := readBundle(t, filepath.Join(out, "EMPTY.json.zst")); empty.VideoMaps == nil || len(empty.VideoMaps) != 0 {
		t.Fatal("empty map lists must be encoded as [], not null")
	}
	if child := readBundle(t, filepath.Join(out, "N91.json.zst")); len(child.VideoMaps) != 1 || child.VideoMaps[0].STARSID != nil {
		t.Fatal("nullable STARS number was not preserved")
	}
}

func TestInvalidSelectionWritesNothing(t *testing.T) {
	for _, id := range []string{"UNKNOWN", "RAP", "../N90", "N90,-out"} {
		t.Run(id, func(t *testing.T) {
			out := filepath.Join(t.TempDir(), "output")
			err := run([]string{"-in", fixture(t), "-out", out, "A90", id}, io.Discard, io.Discard)
			if err == nil {
				t.Fatal("expected selection error")
			}
			if _, err := os.Stat(out); !os.IsNotExist(err) {
				t.Fatalf("invalid selection created output directory: %v", err)
			}
		})
	}
}

func TestBadSourcePreservesExistingBundle(t *testing.T) {
	for _, tc := range []struct{ name, payload, want string }{
		{"missing", "", "read"},
		{"invalid JSON", "{", "decode GeoJSON"},
		{"concatenated JSON", testGeoJSON + testGeoJSON, "decode GeoJSON"},
		{"wrong root", `{"type":"Point","coordinates":[0,0]}`, "FeatureCollection"},
		{"null features", `{"type":"FeatureCollection","features":null}`, "features array"},
	} {
		t.Run(tc.name, func(t *testing.T) {
			root, out := fixture(t), t.TempDir()
			path := filepath.Join(root, "VideoMaps", "ZNY", "M1.geojson")
			if tc.payload == "" {
				if err := os.Remove(path); err != nil {
					t.Fatal(err)
				}
			} else {
				putFile(t, path, []byte(tc.payload))
			}
			target := filepath.Join(out, "N90.json.zst")
			putFile(t, target, []byte("previous bundle"))
			err := run([]string{"-in", root, "-out", out, "N90"}, io.Discard, io.Discard)
			if err == nil || !strings.Contains(err.Error(), tc.want) || !strings.Contains(err.Error(), "N90 (ZNY)") {
				t.Fatalf("expected contextual error containing %q, got %v", tc.want, err)
			}
			got, _ := os.ReadFile(target)
			if string(got) != "previous bundle" {
				t.Fatal("existing output damaged")
			}
		})
	}
}

func TestMetadataErrors(t *testing.T) {
	for _, tc := range []struct {
		name, want string
		change     func(*tracon)
	}{
		{"unknown map", "no ARTCC metadata", func(f *tracon) { f.VideoMapIDs = []string{"UNKNOWN"} }},
		{"invalid map path", "invalid referenced", func(f *tracon) { f.VideoMapIDs = []string{"../M1"} }},
		{"invalid brightness", "unknown brightness", func(f *tracon) {
			m := f.Metadata["M1"]
			m.STARSBrightnessCategory = "C"
			f.Metadata["M1"] = m
		}},
	} {
		t.Run(tc.name, func(t *testing.T) {
			root := fixture(t)
			catalog, err := readCatalog(root)
			if err != nil {
				t.Fatal(err)
			}
			f := catalog["N90"]
			tc.change(&f)
			if _, _, err := encodeBundle(root, f); err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("expected %q, got %v", tc.want, err)
			}
		})
	}
	root := fixture(t)
	putFile(t, filepath.Join(root, "ARTCCs", "ZZZ.json"), []byte(`{"facility":{"id":"ZZZ","type":"Artcc","childFacilities":[{"id":"N90","type":"Tracon","starsConfiguration":{}}]}}`))
	if _, err := readCatalog(root); err == nil || !strings.Contains(err.Error(), "duplicate TRACON N90") {
		t.Fatalf("expected duplicate facility error, got %v", err)
	}
}

func TestExplicitCombinedTRACON(t *testing.T) {
	root, out := fixture(t), t.TempDir()
	if err := run([]string{"-in", root, "-out", out, "ABE"}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	bundle := readBundle(t, filepath.Join(out, "ABE.json.zst"))
	if bundle.TRACON != "ABE" || len(bundle.VideoMaps) != 1 || bundle.VideoMaps[0].ID != "M3" {
		t.Fatalf("incorrect combined facility bundle: %+v", bundle)
	}
}

func TestExplicitMAFException(t *testing.T) {
	root, out := fixture(t), t.TempDir()
	if err := run([]string{"-in", root, "-out", out, "maf"}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	bundle := readBundle(t, filepath.Join(out, "MAF.json.zst"))
	if bundle.TRACON != "MAF" || len(bundle.VideoMaps) != 1 || bundle.VideoMaps[0].ID != "M3" {
		t.Fatalf("incorrect MAF bundle: %+v", bundle)
	}
}
