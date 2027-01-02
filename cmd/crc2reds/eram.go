package main

import (
	"crypto/sha256"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"

	"github.com/klauspost/compress/zstd"
)

// Keep the ordered GEO MAP definitions (including their menus) intact.
// A layer referenced by several definitions only needs one copy of its geometry.
type eramBundle struct {
	Version   int             `json:"version"`
	ARTCC     string          `json:"artcc"`
	Name      string          `json:"name"`
	GeoMaps   json.RawMessage `json:"geoMaps"`
	VideoMaps []eramLayer     `json:"videoMaps"`
}

type eramLayer struct {
	ID            string          `json:"id"`
	Name          string          `json:"name"`
	ShortName     string          `json:"shortName"`
	LastUpdatedAt string          `json:"lastUpdatedAt"`
	GeoJSON       json.RawMessage `json:"geojson,omitempty"`
}

func readERAM(root, id string) (eramBundle, error) {
	var b eramBundle
	if !facilityID.MatchString(id) {
		return b, fmt.Errorf("invalid ARTCC %q", id)
	}
	raw, err := readJSON(filepath.Join(root, "ARTCCs", id+".json"))
	if err != nil {
		return b, err
	}
	var src struct {
		Facility struct {
			ID, Name          string
			ERAMConfiguration struct{ GeoMaps json.RawMessage }
		}
		VideoMaps []eramLayer
	}
	if err = json.Unmarshal(raw, &src); err != nil {
		return b, err
	}
	f := src.Facility
	if f.ID != id {
		return b, fmt.Errorf("unexpected root facility %q", f.ID)
	}
	b = eramBundle{1, id, f.Name, f.ERAMConfiguration.GeoMaps, []eramLayer{}}
	var groups []struct{ VideoMapIDs []string }
	if err = json.Unmarshal(b.GeoMaps, &groups); err != nil || groups == nil {
		return b, fmt.Errorf("expected eramConfiguration.geoMaps array")
	}
	layers := map[string]eramLayer{}
	for _, m := range src.VideoMaps {
		if !safeID(m.ID) || layers[m.ID].ID != "" {
			return b, fmt.Errorf("invalid or duplicate layer %q", m.ID)
		}
		m.GeoJSON = nil
		layers[m.ID] = m
	}
	seen := map[string]bool{}
	for _, g := range groups {
		if g.VideoMapIDs == nil {
			return b, fmt.Errorf("missing videoMapIds")
		}
		for _, key := range g.VideoMapIDs {
			m, ok := layers[key]
			if !ok {
				return b, fmt.Errorf("missing metadata for layer %q", key)
			}
			if !seen[key] {
				b.VideoMaps = append(b.VideoMaps, m)
				seen[key] = true
			}
		}
	}
	return b, nil
}

// CRC updates lastUpdatedAt when geometry changes. Without a timestamp
// always fetch the layer again and compare the finished bundle checksum.
func (b eramBundle) sourceHash() (string, error) {
	for _, m := range b.VideoMaps {
		if m.LastUpdatedAt == "" {
			return "", nil
		}
	}
	data, err := json.Marshal(b)
	if err != nil {
		return "", err
	}
	return fmt.Sprintf("%x", sha256.Sum256(data)), nil
}

func exportERAM(root, out string, ids []string, enc *zstd.Encoder, stdout io.Writer) error {
	if len(ids) == 0 {
		files, err := os.ReadDir(filepath.Join(root, "ARTCCs"))
		if err != nil {
			return err
		}
		for _, f := range files {
			if id, ok := strings.CutSuffix(f.Name(), ".json"); ok && !f.IsDir() && !strings.HasPrefix(id, ".") {
				ids = append(ids, id)
			}
		}
		if len(ids) == 0 {
			return fmt.Errorf("no ARTCC files")
		}
	}
	bundles := make([]eramBundle, 0, len(ids))
	for _, id := range ids {
		b, err := readERAM(root, id)
		if err != nil {
			return fmt.Errorf("%s: %w", id, err)
		}
		bundles = append(bundles, b)
	}
	if err := os.MkdirAll(out, 0755); err != nil {
		return err
	}
	for _, b := range bundles {
		id := b.ARTCC
		for i, m := range b.VideoMaps {
			raw, err := readGeometry(root, id, m.ID)
			if err != nil {
				return err
			}
			b.VideoMaps[i].GeoJSON = raw
		}
		data, err := json.Marshal(b)
		if err != nil {
			return err
		}
		path := filepath.Join(out, id+suffix)
		if err = writeAtomic(path, enc.EncodeAll(data, nil)); err != nil {
			return err
		}
		fmt.Fprintf(stdout, "wrote %s: %d ERAM layers\n", path, len(b.VideoMaps))
	}
	return nil
}
