package main

import (
	"bytes"
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"testing"
	"time"

	"github.com/klauspost/compress/zstd"
)

func TestConfigPreservesAdaptation(t *testing.T) {
	var src configARTCC
	raw := `{"facility":{"id":"ZNY","childFacilities":[{"id":"N90","name":"New York","type":"Tracon","starsConfiguration":{"videoMapIds":["M2","M1","M2"],"futureSetting":{"precise":9007199254740993,"enabled":false,"nullable":null},"tcps":[{"id":"TCP1"}]},"positions":[{"id":"APP","frequency":132400000,"starsConfiguration":{"tcpId":"TCP1","newField":0}}],"childFacilities":[{"id":"JFK","positions":[{"id":"TWR","starsConfiguration":{"tcpId":"TCP1"}},{"id":"DEL"}]},{"id":"N91","starsConfiguration":{},"positions":[{"id":"OTHER","starsConfiguration":{}}]}]}]},"videoMaps":[{"id":"M1","unknown":false},{"id":"M2","unknown":null}]}`
	if err := json.Unmarshal([]byte(raw), &src); err != nil {
		t.Fatal(err)
	}
	selected := tracon{ID: "N90", ARTCC: "ZNY", VideoMapIDs: []string{"M2", "M1", "M2"}}
	data, err := encodeConfig(src, selected)
	if err != nil {
		t.Fatal(err)
	}
	var b configBundle
	if err := json.Unmarshal(data, &b); err != nil {
		t.Fatal(err)
	}
	if len(b.Positions) != 2 || b.Positions[0].Facility != "N90" || b.Positions[1].Facility != "JFK" || len(b.Maps) != 2 {
		t.Fatal(b)
	}
	if !bytes.Contains(b.STARS, []byte("9007199254740993")) || !bytes.Equal(b.STARS, src.Facility.Children[0].STARS) {
		t.Fatal("adaptation modified", string(b.STARS))
	}
	if !bytes.Equal(b.Maps[0], src.Maps[1]) || !bytes.Equal(b.Positions[0].Position, src.Facility.Children[0].Positions[0]) {
		t.Fatal("source metadata changed")
	}
	selected.VideoMapIDs = append(selected.VideoMapIDs, "missing")
	if _, err := encodeConfig(src, selected); err == nil {
		t.Fatal("missing map metadata accepted")
	}
}
func TestConfigExport(t *testing.T) {
	root, out := fixture(t), t.TempDir()
	// Config export must work without downloaded geometry.
	if err := os.RemoveAll(filepath.Join(root, "VideoMaps")); err != nil {
		t.Fatal(err)
	}
	args := []string{"-product", "config", "-in", root, "-out", out, "N90", "MAF"}
	if err := run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	files, err := os.ReadDir(out)
	if err != nil || len(files) != 2 {
		t.Fatal(files, err)
	}
	path := filepath.Join(out, "N90.json.zst")
	before, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	decoder, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer decoder.Close()
	data, err := decoder.DecodeAll(before, nil)
	if err != nil {
		t.Fatal(err)
	}
	var b configBundle
	if err := json.Unmarshal(data, &b); err != nil {
		t.Fatal(err)
	}
	if b.Version != 1 || b.Facility != "N90" || b.ARTCC != "ZNY" || len(b.Maps) != 2 {
		t.Fatal(b)
	}
	old := time.Unix(1000000000, 0)
	if err := os.Chtimes(path, old, old); err != nil {
		t.Fatal(err)
	}
	if err := run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	stat, err := os.Stat(path)
	if err != nil || !stat.ModTime().Equal(old) {
		t.Fatal("unchanged output rewritten", err)
	}
	if err := run([]string{"-product", "config", "-in", root, "-out", out, "N90", "RAP"}, io.Discard, io.Discard); err == nil {
		t.Fatal("excluded facility accepted")
	}
	after, _ := os.ReadFile(path)
	if !bytes.Equal(before, after) {
		t.Fatal("failed selection damaged output")
	}
	// Broken source fails without replacing the previously generated resource.
	putFile(t, filepath.Join(root, "ARTCCs", "ZNY.json"), []byte("broken"))
	if err := run(args, io.Discard, io.Discard); err == nil {
		t.Fatal("broken source accepted")
	}
	after, _ = os.ReadFile(path)
	if !bytes.Equal(before, after) {
		t.Fatal("failed extraction damaged output")
	}
}
