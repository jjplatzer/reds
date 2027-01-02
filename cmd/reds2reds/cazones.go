package main

import (
	"encoding/csv"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
)

func airportCodes(path string) (map[string]string, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	defer f.Close()
	r := csv.NewReader(f)
	r.ReuseRecord = true
	header, err := r.Read()
	if err != nil {
		return nil, err
	}
	i, j := slices.Index(header, "iata_code"), slices.Index(header, "icao_code")
	if i < 0 || j < 0 {
		return nil, fmt.Errorf("missing airport code columns")
	}
	codes := map[string]string{}
	for {
		row, err := r.Read()
		if err == io.EOF {
			return codes, nil
		}
		if err != nil {
			return nil, err
		}
		if row[i] != "" && row[j] != "" {
			codes[row[i]] = strings.Clone(row[j])
		}
	}
}

func angle(s string) (float64, error) {
	s = strings.TrimSpace(s)
	if s == "" || !strings.ContainsRune("NSEW", rune(s[0])) {
		return strconv.ParseFloat(s, 64)
	}
	parts := strings.SplitN(s[1:], ".", 3)
	if len(parts) != 3 {
		return 0, fmt.Errorf("invalid angle %q", s)
	}
	d, err := strconv.Atoi(parts[0])
	if err != nil {
		return 0, err
	}
	m, err := strconv.Atoi(parts[1])
	if err != nil {
		return 0, err
	}
	sec, err := strconv.ParseFloat(parts[2], 64)
	if err != nil {
		return 0, err
	}
	v := float64(d) + float64(m)/60 + sec/3600
	if s[0] == 'S' || s[0] == 'W' {
		v = -v
	}
	return v, nil
}

func coordinate(s string) ([2]float64, error) {
	a, b, _ := strings.Cut(s, ",")
	lat, err := angle(a)
	if err != nil {
		return [2]float64{}, err
	}
	lon, err := angle(b)
	return [2]float64{lon, lat}, err
}

type zone struct {
	ID, Type, Center       string
	Floor, Ceiling, Radius json.RawMessage
	Holes                  json.RawMessage
	Vertices               []string
}

func (z zone) convert(codes map[string]string) (map[string]any, error) {
	if z.ID == "" || z.Floor == nil || z.Ceiling == nil {
		return nil, fmt.Errorf("missing zone fields")
	}
	shape := map[string]any{"id": z.ID, "floor": z.Floor, "ceiling": z.Ceiling}
	switch z.Type {
	case "circle":
		if z.Center == "" || z.Radius == nil {
			return nil, fmt.Errorf("invalid circle %s", z.ID)
		}
		shape["radius"] = z.Radius
		if strings.Contains(z.Center, ",") {
			point, err := coordinate(z.Center)
			if err != nil {
				return nil, err
			}
			shape["center"] = point
		} else if code := codes[z.Center]; code != "" {
			shape["center"] = code
		} else {
			shape["center"] = z.Center
		}
	case "polygon":
		var holes []json.RawMessage
		if len(z.Holes) > 0 && (json.Unmarshal(z.Holes, &holes) != nil || len(holes) > 0) || z.Vertices == nil {
			return nil, fmt.Errorf("unsupported polygon %s", z.ID)
		}
		points := make([][2]float64, len(z.Vertices))
		for i, s := range z.Vertices {
			p, err := coordinate(s)
			if err != nil {
				return nil, err
			}
			points[i] = p
		}
		shape["vertices"] = points
	default:
		return nil, fmt.Errorf("unsupported geometry %s", z.ID)
	}
	return shape, nil
}

func caZones(root string) (outputFile, error) {
	source := filepath.Join(root, "resources")
	codes, err := airportCodes(filepath.Join(source, "nav/us-airports.csv"))
	if err != nil {
		return outputFile{}, err
	}
	files, err := filepath.Glob(filepath.Join(source, "configs/stars/*/*.json"))
	if err != nil {
		return outputFile{}, err
	}
	if len(files) == 0 {
		return outputFile{}, fmt.Errorf("no STARS configurations")
	}
	result := map[string][]map[string]any{}
	for _, path := range files {
		data, err := os.ReadFile(path)
		if err != nil {
			return outputFile{}, err
		}
		var cfg struct {
			Facility     string
			InhibitZones struct{ CA []zone }
		}
		if err = json.Unmarshal(data, &cfg); err != nil {
			return outputFile{}, fmt.Errorf("%s: %w", path, err)
		}
		if cfg.InhibitZones.CA == nil {
			continue
		}
		if cfg.Facility == "" {
			return outputFile{}, fmt.Errorf("missing facility in %s", path)
		}
		shapes := make([]map[string]any, 0, len(cfg.InhibitZones.CA))
		for _, z := range cfg.InhibitZones.CA {
			shape, err := z.convert(codes)
			if err != nil {
				return outputFile{}, fmt.Errorf("%s: %w", path, err)
			}
			shapes = append(shapes, shape)
		}
		result[cfg.Facility] = shapes
	}
	raw, err := json.Marshal(result)
	return outputFile{"geo/ca.json.zst", raw, "CA zones"}, err
}
