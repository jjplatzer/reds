package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
)

type crcARTCC struct {
	Facility  crcFacility   `json:"facility"`
	VideoMaps []crcVideoMap `json:"videoMaps"`
}

type crcFacility struct {
	ID                 string                 `json:"id"`
	Name               string                 `json:"name"`
	Type               string                 `json:"type"`
	STARSConfiguration *crcSTARSConfiguration `json:"starsConfiguration"`
	ChildFacilities    []crcFacility          `json:"childFacilities"`
}

type crcSTARSConfiguration struct {
	VideoMapIDs []string `json:"videoMapIds"`
}

type crcVideoMap struct {
	ID                      string `json:"id"`
	Name                    string `json:"name"`
	ShortName               string `json:"shortName"`
	STARSID                 *int   `json:"starsId"`
	STARSBrightnessCategory string `json:"starsBrightnessCategory"`
	STARSAlwaysVisible      bool   `json:"starsAlwaysVisible"`
	TDMOnly                 bool   `json:"tdmOnly"`
}

type tracon struct {
	ID          string
	Name        string
	ARTCC       string
	VideoMapIDs []string
	Metadata    map[string]crcVideoMap
}

// Version 1 stores source GeoJSON without projecting, rounding, or dropping
// features/properties. The schema is documented in .agents/context/videomaps.md.
type mapBundle struct {
	Version   int        `json:"version"`
	TRACON    string     `json:"tracon"`
	ARTCC     string     `json:"artcc"`
	Name      string     `json:"name"`
	VideoMaps []videoMap `json:"videoMaps"`
}

type videoMap struct {
	ID                 string          `json:"id"`
	Name               string          `json:"name"`
	ShortName          string          `json:"shortName"`
	STARSID            *int            `json:"starsId"`
	BrightnessCategory string          `json:"brightnessCategory"`
	STARSAlwaysVisible bool            `json:"starsAlwaysVisible"`
	TDMOnly            bool            `json:"tdmOnly"`
	GeoJSON            json.RawMessage `json:"geojson"`
}

func readCatalog(root string) (map[string]tracon, error) {
	dir := filepath.Join(root, "ARTCCs")
	entries, err := os.ReadDir(dir)
	if err != nil {
		return nil, fmt.Errorf("read CRC ARTCC directory: %w", err)
	}
	catalog := make(map[string]tracon)
	files := 0
	for _, entry := range entries {
		name := entry.Name()
		if entry.IsDir() || strings.HasPrefix(name, ".") || !strings.EqualFold(filepath.Ext(name), ".json") {
			continue
		}
		artcc := strings.TrimSuffix(name, filepath.Ext(name))
		if !safeID(artcc) {
			return nil, fmt.Errorf("invalid ARTCC filename %q", name)
		}
		path := filepath.Join(dir, name)
		raw, err := readJSON(path)
		if err != nil {
			return nil, err
		}
		var src crcARTCC
		if err := json.Unmarshal(raw, &src); err != nil {
			return nil, fmt.Errorf("decode %s: %w", path, err)
		}
		if !strings.EqualFold(src.Facility.ID, artcc) {
			return nil, fmt.Errorf("%s: root facility ID %q does not match ARTCC filename", path, src.Facility.ID)
		}
		metadata := make(map[string]crcVideoMap, len(src.VideoMaps))
		for _, vm := range src.VideoMaps {
			if !safeID(vm.ID) {
				return nil, fmt.Errorf("%s: invalid video map ID %q", path, vm.ID)
			}
			if _, exists := metadata[vm.ID]; exists {
				return nil, fmt.Errorf("%s: duplicate video map ID %q", path, vm.ID)
			}
			metadata[vm.ID] = vm
		}
		if err := collectTRACONs(src.Facility, artcc, metadata, catalog); err != nil {
			return nil, fmt.Errorf("%s: %w", path, err)
		}
		files++
	}
	if files == 0 {
		return nil, fmt.Errorf("no ARTCC JSON files found under %s", dir)
	}
	return catalog, nil
}

func collectTRACONs(f crcFacility, artcc string, metadata map[string]crcVideoMap, catalog map[string]tracon) error {
	// Include standalone and combined civilian terminal radar facilities.
	// MAF is explicitly included despite CRC classifying it as AtctRapcon.
	// Other AtctRapcon facilities and standalone towers remain excluded.
	mafException := strings.EqualFold(f.Type, "AtctRapcon") && strings.EqualFold(strings.TrimSpace(f.ID), "MAF")
	if (strings.EqualFold(f.Type, "Tracon") || strings.EqualFold(f.Type, "AtctTracon") || mafException) && f.STARSConfiguration != nil {
		id := strings.ToUpper(strings.TrimSpace(f.ID))
		if !safeID(id) {
			return fmt.Errorf("invalid TRACON ID %q", f.ID)
		}
		if previous, exists := catalog[id]; exists {
			return fmt.Errorf("duplicate TRACON %s in %s and %s", id, previous.ARTCC, artcc)
		}
		catalog[id] = tracon{id, f.Name, artcc, f.STARSConfiguration.VideoMapIDs, metadata}
	}
	for _, child := range f.ChildFacilities {
		if err := collectTRACONs(child, artcc, metadata, catalog); err != nil {
			return err
		}
	}
	return nil
}

func encodeBundle(root string, f tracon) ([]byte, int, error) {
	bundle := mapBundle{Version: 1, TRACON: f.ID, ARTCC: f.ARTCC, Name: f.Name, VideoMaps: []videoMap{}}
	seen := make(map[string]bool)
	// Keep adaptation order: CRC uses the first referenced map when multiple
	// map records share a STARS number. Distinct CRC IDs must not be collapsed.
	for _, id := range f.VideoMapIDs {
		if !safeID(id) {
			return nil, 0, fmt.Errorf("invalid referenced video map ID %q", id)
		}
		if seen[id] {
			continue
		}
		seen[id] = true
		meta, ok := f.Metadata[id]
		if !ok {
			return nil, 0, fmt.Errorf("referenced video map %q has no ARTCC metadata", id)
		}
		category := meta.STARSBrightnessCategory
		if category == "" {
			category = "A" // CRC's enum constructor default.
		}
		if category != "A" && category != "B" {
			return nil, 0, fmt.Errorf("video map %s: unknown brightness category %q", id, category)
		}
		raw, err := readGeometry(root, f.ARTCC, id)
		if err != nil {
			return nil, 0, err
		}
		bundle.VideoMaps = append(bundle.VideoMaps, videoMap{
			ID: id, Name: meta.Name, ShortName: meta.ShortName, STARSID: meta.STARSID,
			BrightnessCategory: category, STARSAlwaysVisible: meta.STARSAlwaysVisible,
			TDMOnly: meta.TDMOnly, GeoJSON: json.RawMessage(raw),
		})
	}
	data, err := json.Marshal(bundle)
	return data, len(bundle.VideoMaps), err
}

func readJSON(path string) ([]byte, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, fmt.Errorf("read %s: %w", path, err)
	}
	return bytes.TrimPrefix(raw, []byte{0xef, 0xbb, 0xbf}), nil
}

// All IDs become path components. CRC uses alphanumeric IDs; allowing '-' and
// '_' also permits local adaptations without accepting separators or '..'.
func safeID(id string) bool {
	if id == "" {
		return false
	}
	for _, c := range id {
		if !(c >= 'A' && c <= 'Z' || c >= 'a' && c <= 'z' || c >= '0' && c <= '9' || c == '-' || c == '_') {
			return false
		}
	}
	return id[0] != '-'
}

func readGeometry(root, center, id string) (json.RawMessage, error) {
	path := filepath.Join(root, "VideoMaps", center, id+".geojson")
	raw, err := readJSON(path)
	if err != nil {
		return nil, err
	}
	var header struct {
		Type     string          `json:"type"`
		Features json.RawMessage `json:"features"`
	}
	if err := json.Unmarshal(raw, &header); err != nil {
		return nil, fmt.Errorf("decode GeoJSON %s: %w", path, err)
	}
	features := bytes.TrimSpace(header.Features)
	if header.Type != "FeatureCollection" || len(features) == 0 || features[0] != '[' {
		return nil, fmt.Errorf("%s: expected GeoJSON FeatureCollection with a features array", path)
	}
	return raw, nil
}
