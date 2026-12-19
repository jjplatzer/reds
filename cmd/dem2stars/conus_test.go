//go:build libtiff

package main

import (
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/klauspost/compress/zstd"
)

func TestFootprint(t *testing.T) {
	ids := strings.Fields(conusIDs)
	if len(ids) != 949 {
		t.Fatalf("got %d CONUS sources", len(ids))
	}
	var prior string
	set := map[string]bool{}
	for _, id := range ids {
		grid, err := parseTile(id)
		if err != nil || grid.west < -125 || grid.west > -67 || grid.north < 25 || grid.north > 50 || id <= prior {
			t.Fatalf("invalid or out of order %s", id)
		}
		set[id] = true
		prior = id
	}
	// Key West, Cape Flattery, Northwest Angle, Eastport, DC and Denver.
	for _, id := range []string{"n25w082", "n49w125", "n50w096", "n45w067", "n39w078", "n40w105"} {
		if !set[id] {
			t.Errorf("missing %s", id)
		}
	}
	if set["n38w075"] {
		t.Error("unexpected offshore source")
	}
}

func TestRegionRecovery(t *testing.T) {
	cache, out := t.TempDir(), t.TempDir()
	target, _ := parseTile("n39w078")
	client := &http.Client{Transport: response(fixture(6))}
	enc, err := zstd.NewWriter(nil, zstd.WithEncoderConcurrency(1))
	if err != nil {
		t.Fatal(err)
	}
	defer enc.Close()
	build := func() {
		if err := region(client, cache, out, target, enc); err != nil {
			t.Fatal(err)
		}
		if !complete(out, target) {
			t.Fatal("unverified region")
		}
	}
	build()
	entries, err := os.ReadDir(cache)
	if err != nil || len(entries) != 1 || entries[0].Name() != "USGS_1_n39w078.tif.sha256" {
		t.Fatal("unexpected source cache contents", entries, err)
	}
	path := tilePath(out, 3, 380, -771)
	if err := os.WriteFile(path, []byte("truncated"), 0644); err != nil {
		t.Fatal(err)
	}
	if complete(out, target) {
		t.Fatal("damaged file admitted")
	}
	build()
	if err := os.Remove(path); err != nil {
		t.Fatal(err)
	}
	if complete(out, target) {
		t.Fatal("missing file admitted")
	}
	// An explicit regional download owned by the user must survive repair.
	input := filepath.Join(cache, "USGS_1_n39w078.tif")
	if err := os.WriteFile(input, fixture(6), 0600); err != nil {
		t.Fatal(err)
	}
	client.Transport = response(nil)
	build()
	if _, err := os.Stat(input); err != nil {
		t.Fatal(err)
	}
	if err := os.Remove(record(out, target)); err != nil {
		t.Fatal(err)
	}
	if complete(out, target) {
		t.Fatal("region without completion record admitted")
	}
}
