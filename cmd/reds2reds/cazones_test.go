package main

import (
	"encoding/json"
	"io"
	"os"
	"path/filepath"
	"testing"
)

func TestCAZones(t *testing.T) {
	dir := t.TempDir()
	put := func(path, data string) {
		path = filepath.Join(dir, "resources", path)
		if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
			t.Fatal(err)
		}
		if err := os.WriteFile(path, []byte(data), 0644); err != nil {
			t.Fatal(err)
		}
	}
	put("nav/us-airports.csv", "iata_code,icao_code\nJFK,KJFK\n")
	const file = "configs/stars/ZNY/N90.json"
	put(file, `{"facility":"N90","inhibitZones":{"ca":[{"type":"circle","id":"A","floor":0,"ceiling":3000,"center":"JFK","radius":3},{"type":"polygon","id":"B","floor":1,"ceiling":2,"vertices":["N40.30.00,W073.15.00","40,-74","41,-73"]}]}}`)
	f, err := caZones(dir)
	if err != nil {
		t.Fatal(err)
	}
	var result map[string][]struct {
		Center   string
		Vertices [][2]float64
	}
	if err = json.Unmarshal(f.data, &result); err != nil || result["N90"][0].Center != "KJFK" || result["N90"][1].Vertices[0] != [2]float64{-73.25, 40.5} {
		t.Fatal(result, err)
	}
	args := []string{"cazones", "-in", dir, "-out", dir}
	if err = run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	path := filepath.Join(dir, f.path)
	before, err := os.Stat(path)
	if err != nil {
		t.Fatal(err)
	}
	if err = run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	put(file, `{"facility":"N90","inhibitZones":{"ca":[{"id":"C","floor":0,"ceiling":1,"type":"polygon","holes":[[]],"vertices":[]}]}}`)
	if err = run(args, io.Discard, io.Discard); err == nil {
		t.Fatal("accepted holes")
	}
	after, err := os.Stat(path)
	if err != nil || !os.SameFile(before, after) {
		t.Fatal("overwrote last good output")
	}
	if _, err = coordinate("N40,garbage"); err == nil {
		t.Fatal("invalid coordinate accepted")
	}
}
