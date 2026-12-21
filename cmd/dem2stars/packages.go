//go:build libtiff

package main

import (
	"crypto/sha256"
	"encoding/binary"
	"fmt"
	"os"
	"path/filepath"
	"slices"
	"strings"
)

// Each package spans two degrees. Index the original compressed frames
// from southwest to northeast. Equal offsets mark cells outside coverage.
type regionGrid [400]string

func packageGrid(ids string) (map[string]*regionGrid, error) {
	grids := make(map[string]*regionGrid)
	for _, id := range strings.Fields(ids) {
		t, err := parseTile(id)
		if err != nil {
			return nil, err
		}
		south, west := (t.north-1)&^1, t.west&^1
		name := fmt.Sprintf("%d_%d.rdem", south, west)
		if grids[name] == nil {
			grids[name] = new(regionGrid)
		}
		for y := range 10 {
			for x := range 10 {
				row, col := (t.north-1-south)*10+y, (t.west-west)*10+x
				grids[name][20*row+col] = tilePath("", 3, (t.north-1)*10+y, t.west*10+x)
			}
		}
	}
	return grids, nil
}

func packGrid(root string, grid *regionGrid) ([]byte, error) {
	data := make([]byte, 401*4)
	for i, path := range grid {
		binary.LittleEndian.PutUint32(data[i*4:], uint32(len(data)))
		if path == "" {
			continue
		}
		frame, err := os.ReadFile(filepath.Join(root, path))
		if err != nil {
			return nil, err
		}
		if len(frame) == 0 || len(frame) > 90000 {
			return nil, fmt.Errorf("invalid frame size for %s", path)
		}
		data = append(data, frame...)
	}
	binary.LittleEndian.PutUint32(data[400*4:], uint32(len(data)))
	return data, nil
}

func packages(root, dest string, names []string) error {
	grids, err := packageGrid(conusIDs)
	if err != nil {
		return err
	}
	if len(names) == 0 {
		for name := range grids {
			names = append(names, name)
		}
	}
	slices.Sort(names)
	for _, name := range names {
		grid := grids[name]
		if grid == nil {
			return fmt.Errorf("unknown package %q", name)
		}
		data, err := packGrid(root, grid)
		if err != nil {
			return err
		}
		if dest != "-" {
			if err := atomicWrite(filepath.Join(dest, name), data); err != nil {
				return err
			}
		}
		fmt.Printf("%x  %s\n", sha256.Sum256(data), name)
	}
	return nil
}
