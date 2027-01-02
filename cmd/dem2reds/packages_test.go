//go:build libtiff

package main

import (
	"encoding/binary"
	"path/filepath"
	"testing"
)

func TestPackageGrid(t *testing.T) {
	grids, err := packageGrid(conusIDs)
	if err != nil {
		t.Fatal(err)
	}
	seen := map[string]bool{}
	for _, grid := range grids {
		for _, path := range grid {
			if path != "" {
				seen[path] = true
			}
		}
	}
	if len(seen) != 94900 {
		t.Fatalf("got %d distinct cells", len(seen))
	}
	g := grids["38_-78.rdem"]
	if g == nil || g[0] != "v1/3/380/-780.zst" || g[399] != "v1/3/399/-761.zst" {
		t.Fatal("incorrect package bounds")
	}
}

func TestPackageOffsets(t *testing.T) {
	dir := t.TempDir()
	grid := regionGrid{0: "first", 399: "last"}
	if _, err := packGrid(dir, &grid); err == nil {
		t.Fatal("missing input accepted")
	}
	for _, p := range []string{"first", "last"} {
		if err := atomicWrite(filepath.Join(dir, p), []byte(p)); err != nil {
			t.Fatal(err)
		}
	}
	b, err := packGrid(dir, &grid)
	if err != nil {
		t.Fatal(err)
	}
	offset := func(i int) uint32 { return binary.LittleEndian.Uint32(b[i*4:]) }
	if offset(0) != 1604 || offset(1) != offset(399) || int(offset(400)) != len(b) || string(b[offset(0):offset(1)]) != "first" || string(b[offset(399):]) != "last" {
		t.Fatal("bad offset table")
	}
}
