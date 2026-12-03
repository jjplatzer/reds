package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"path/filepath"
	"strings"

	"github.com/klauspost/compress/zstd"
)

// RawMessage deliberately preserves unknown adaptation fields, exact numbers,
// nulls, absent properties and array ordering. Constructor defaults belong in
// the eventual CRC adaptation loader, not in this extraction step.
type configFacility struct {
	DoDOnly   bool              `json:"dodOnly,omitempty"`
	ID        string            `json:"id"`
	Name      string            `json:"name"`
	Type      string            `json:"type"`
	STARS     json.RawMessage   `json:"starsConfiguration"`
	Positions []json.RawMessage `json:"positions"`
	Children  []configFacility  `json:"childFacilities"`
	Neighbors json.RawMessage   `json:"neighboringFacilityIds"`
	NonNAS    json.RawMessage   `json:"nonNasFacilityIds"`
}
type configARTCC struct {
	Facility configFacility    `json:"facility"`
	Maps     []json.RawMessage `json:"videoMaps"`
}
type configPosition struct {
	Facility string          `json:"facility"`
	Position json.RawMessage `json:"position"`
}
type configBundle struct {
	DoDOnly   bool              `json:"dodOnly,omitempty"`
	Version   int               `json:"version"`
	ARTCC     string            `json:"artcc"`
	Facility  string            `json:"facility"`
	Name      string            `json:"name"`
	Type      string            `json:"type"`
	STARS     json.RawMessage   `json:"starsConfiguration"`
	Positions []configPosition  `json:"positions"`
	Maps      []json.RawMessage `json:"videoMaps"`
	Neighbors json.RawMessage   `json:"neighboringFacilityIds,omitempty"`
	NonNAS    json.RawMessage   `json:"nonNasFacilityIds,omitempty"`
}

func hasConfig(raw json.RawMessage) bool {
	return len(raw) > 0 && !bytes.Equal(bytes.TrimSpace(raw), []byte("null"))
}
func findConfig(f *configFacility, id string) *configFacility {
	if strings.EqualFold(strings.TrimSpace(f.ID), id) {
		return f
	}
	for i := range f.Children {
		if found := findConfig(&f.Children[i], id); found != nil {
			return found
		}
	}
	return nil
}
func configPositions(f configFacility) ([]configPosition, error) {
	positions := []configPosition{}
	for _, raw := range f.Positions {
		var p struct {
			STARS json.RawMessage `json:"starsConfiguration"`
		}
		if err := json.Unmarshal(raw, &p); err != nil {
			return nil, err
		}
		if hasConfig(p.STARS) {
			positions = append(positions, configPosition{f.ID, raw})
		}
	}
	for _, child := range f.Children {
		// Child towers share their parent's STARS adaptation. A child with its
		// own adaptation is exported independently, not merged into the parent.
		if hasConfig(child.STARS) {
			continue
		}
		// CRC associates a direct child with its STARS-configured parent.
		child.Children = nil
		inherited, err := configPositions(child)
		if err != nil {
			return nil, err
		}
		positions = append(positions, inherited...)
	}
	return positions, nil
}
func encodeConfig(src configARTCC, selected tracon) ([]byte, error) {
	f := findConfig(&src.Facility, selected.ID)
	if f == nil || !hasConfig(f.STARS) {
		return nil, fmt.Errorf("missing STARS configuration for %s", selected.ID)
	}
	if raw := bytes.TrimSpace(f.STARS); len(raw) == 0 || raw[0] != '{' {
		return nil, fmt.Errorf("expected STARS configuration object")
	}
	positions, err := configPositions(*f)
	if err != nil {
		return nil, err
	}
	b := configBundle{DoDOnly: f.DoDOnly, Version: 1, ARTCC: selected.ARTCC, Facility: selected.ID, Name: f.Name, Type: f.Type, STARS: f.STARS, Positions: positions, Maps: []json.RawMessage{}, Neighbors: f.Neighbors, NonNAS: f.NonNAS}
	metadata := make(map[string]json.RawMessage)
	for _, raw := range src.Maps {
		var m struct {
			ID string `json:"id"`
		}
		if err := json.Unmarshal(raw, &m); err != nil {
			return nil, err
		}
		metadata[m.ID] = raw
	}
	seen := make(map[string]bool)
	for _, id := range selected.VideoMapIDs {
		if seen[id] {
			continue
		}
		seen[id] = true
		raw, ok := metadata[id]
		if !ok {
			return nil, fmt.Errorf("referenced video map %q has no ARTCC metadata", id)
		}
		b.Maps = append(b.Maps, raw)
	}
	return json.Marshal(b)
}
func exportConfigs(root, out string, selected []tracon, encoder *zstd.Encoder, stdout io.Writer) error {
	cache := make(map[string]configARTCC)
	totalRaw, totalCompressed := 0, 0
	for _, f := range selected {
		src, ok := cache[f.ARTCC]
		if !ok {
			raw, err := readJSON(filepath.Join(root, "ARTCCs", f.ARTCC+".json"))
			if err != nil {
				return err
			}
			if err := json.Unmarshal(raw, &src); err != nil {
				return err
			}
			cache[f.ARTCC] = src
		}
		data, err := encodeConfig(src, f)
		if err != nil {
			return fmt.Errorf("%s (%s): %w", f.ID, f.ARTCC, err)
		}
		compressed := encoder.EncodeAll(data, nil)
		path := filepath.Join(out, f.ID+".json.zst")
		if err := writeAtomic(path, compressed); err != nil {
			return fmt.Errorf("write %s: %w", path, err)
		}
		totalRaw += len(data)
		totalCompressed += len(compressed)
		fmt.Fprintf(stdout, "exported %s: %d JSON bytes, %d compressed bytes\n", path, len(data), len(compressed))
	}
	fmt.Fprintf(stdout, "exported %d configurations: %d JSON bytes, %d compressed bytes\n", len(selected), totalRaw, totalCompressed)
	return nil
}
