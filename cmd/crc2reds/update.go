package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"maps"
	"os"
	"path/filepath"
	"reflect"
	"slices"
	"strings"

	"github.com/klauspost/compress/zstd"
)

type object = map[string]any

func unpack(path string, dec *zstd.Decoder, dst any) error {
	b, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	raw, err := dec.DecodeAll(b, nil)
	if err != nil {
		return err
	}

	d := json.NewDecoder(bytes.NewReader(raw))
	d.UseNumber()
	if err = d.Decode(dst); err != nil {
		return err
	}
	if d.Decode(new(any)) != io.EOF {
		return fmt.Errorf("trailing data in %s", path)
	}
	return nil
}

// Only the map fields belong to this refresh. Preserve local adaptation,
// including unknown fields and the distinction between absent and null.
func mergeConfig(old, fresh object) (changed, geometry bool, err error) {
	before, ok := old["starsConfiguration"].(object)
	after, valid := fresh["starsConfiguration"].(object)
	list, found := fresh["videoMaps"].([]any)
	if !ok || !valid || !found || before == nil || old["videoMaps"] == nil {
		return false, false, fmt.Errorf("invalid map configuration")
	}
	geometry = !reflect.DeepEqual(old["videoMaps"], list)
	changed = geometry
	old["videoMaps"] = list
	for _, item := range list {
		m, _ := item.(object)
		id, _ := m["id"].(string)
		if !safeID(id) {
			return false, false, fmt.Errorf("invalid map ID %q", id)
		}
		if stamp, _ := m["lastUpdatedAt"].(string); stamp == "" {
			geometry = true
		}
	}
	for _, k := range []string{"mapGroups", "videoMapIds"} {
		v, has := after[k]
		prev, had := before[k]
		if had != has || !reflect.DeepEqual(prev, v) {
			changed = true
		}
		if has {
			before[k] = v
		} else {
			delete(before, k)
		}
	}
	return changed, geometry, nil
}

func update(root, work, tag string, get fetcher) error {
	if !tagPattern.MatchString(tag) {
		return fmt.Errorf("invalid release")
	}
	if _, err := os.Lstat(work); !os.IsNotExist(err) {
		return fmt.Errorf("expected new work directory %s", work)
	}
	if err := os.MkdirAll(filepath.Dir(work), 0755); err != nil {
		return err
	}
	stage, err := os.MkdirTemp(filepath.Dir(work), ".update-*")
	if err != nil {
		return err
	}
	defer os.RemoveAll(stage)
	if err = prepare(root, stage, tag, get); err != nil {
		return err
	}
	return os.Rename(stage, work)
}

func prepare(root, work, tag string, get fetcher) error {
	crc := filepath.Join(work, "CRC")
	centers := filepath.Join(crc, "ARTCCs")
	assets := filepath.Join(work, "assets")
	configs := filepath.Join(work, "config")
	fresh := filepath.Join(work, "adaptation")
	for _, dir := range []string{centers, assets, configs} {
		if err := os.MkdirAll(dir, 0755); err != nil {
			return err
		}
	}
	pins, err := manifest(filepath.Join(root, "videomaps.json"))
	if err != nil {
		return err
	}
	dec, err := zstd.NewReader(nil, zstd.WithDecoderConcurrency(1))
	if err != nil {
		return err
	}
	defer dec.Close()
	enc, err := zstd.NewWriter(nil, zstd.WithEncoderConcurrency(1))
	if err != nil {
		return err
	}
	defer enc.Close()
	files, err := filepath.Glob(filepath.Join(root, "config", "*"+suffix))
	if err != nil {
		return err
	}
	if len(files) != len(pins) {
		return fmt.Errorf("facility configurations and manifest disagree")
	}
	artccs := map[string]bool{}
	for _, file := range files {
		id := strings.TrimSuffix(filepath.Base(file), suffix)
		if pins[id].SHA == "" {
			return fmt.Errorf("missing pin for %s", id)
		}
		var cfg struct{ ARTCC string }
		if err := unpack(file, dec, &cfg); err != nil {
			return err
		}
		center := cfg.ARTCC
		if !facilityID.MatchString(center) {
			return fmt.Errorf("invalid ARTCC for %s", id)
		}
		artccs[center] = true
	}
	settings := filepath.Join(work, "services.json")
	if err = get("https://configuration.vnas.vatsim.net/", settings, ""); err != nil {
		return err
	}
	var urls struct{ DataAPIBaseURL, VideoMapBaseURL string }
	raw, err := os.ReadFile(settings)
	if err != nil {
		return err
	}
	if err = json.Unmarshal(raw, &urls); err != nil {
		return err
	}
	catalog, err := fetchCenters(urls.DataAPIBaseURL, centers, get)
	if err != nil {
		return err
	}
	for id := range artccs {
		if !catalog[id] {
			return fmt.Errorf("missing ARTCC %s", id)
		}
	}
	ids := slices.Sorted(maps.Keys(pins))
	if err = convert(crc, fresh, "config", ids, io.Discard); err != nil {
		return err
	}
	jobs := map[string]string{}
	var changed []string
	for _, id := range ids {
		name := id + suffix
		var old, next object
		if err := unpack(filepath.Join(root, "config", name), dec, &old); err != nil {
			return err
		}
		if err := unpack(filepath.Join(fresh, name), dec, &next); err != nil {
			return err
		}
		modified, geometry, err := mergeConfig(old, next)
		if err != nil {
			return fmt.Errorf("%s: %w", id, err)
		}
		if modified {
			raw, err := json.Marshal(old)
			if err != nil {
				return err
			}
			if err = writeAtomic(filepath.Join(configs, name), enc.EncodeAll(raw, nil)); err != nil {
				return err
			}
		}
		if !geometry {
			continue
		}
		changed = append(changed, id)
		center, _ := next["artcc"].(string)
		if !artccs[center] {
			return fmt.Errorf("unknown ARTCC for %s", id)
		}
		for _, item := range next["videoMaps"].([]any) {
			if err := queueLayer(jobs, urls.VideoMapBaseURL, crc, center, item.(object)["id"].(string)); err != nil {
				return err
			}
		}
	}
	eramPins, eramChanged, err := planERAM(root, crc, urls.VideoMapBaseURL, catalog, jobs)
	if err != nil {
		return err
	}
	for id := range eramPins {
		if _, ok := pins[id]; ok {
			return fmt.Errorf("duplicate asset name %s", id)
		}
	}
	if err = parallel(jobs, func(path, url string) error { return get(url, path, "") }); err != nil {
		return err
	}
	if err := stageBundles(work, tag, "videomaps", pins, changed); err != nil {
		return err
	}
	return stageBundles(work, tag, "eram", eramPins, eramChanged)
}

func stageBundles(work, tag, product string, pins map[string]pin, changed []string) error {
	crc := filepath.Join(work, "CRC")
	assets := filepath.Join(work, "assets")
	if len(changed) > 0 {
		if err := convert(crc, assets, product, changed, io.Discard); err != nil {
			return err
		}
	}
	for _, id := range changed {
		path := filepath.Join(assets, id+suffix)
		sha, err := digest(path)
		if err != nil {
			return err
		}
		if sha == pins[id].SHA {
			if err = os.Remove(path); err != nil {
				return err
			}
		} else {
			entry := pins[id]
			entry.Release, entry.SHA = tag, sha
			pins[id] = entry
		}
	}
	data, err := json.MarshalIndent(pins, "", "  ")
	if err != nil {
		return err
	}
	return writeAtomic(filepath.Join(work, product+".json"), append(data, '\n'))
}

// CRC's collection endpoint returns complete ARTCC records, including
// centers with no terminal facilities in our STARS manifest.
func fetchCenters(base, dir string, get fetcher) (map[string]bool, error) {
	path := filepath.Join(filepath.Dir(dir), "centers.json")
	if err := get(base+"/artccs", path, ""); err != nil {
		return nil, err
	}
	data, err := readJSON(path)
	if err != nil {
		return nil, err
	}
	var records []json.RawMessage
	if err = json.Unmarshal(data, &records); err != nil {
		return nil, err
	}
	found := map[string]bool{}
	for _, raw := range records {
		var center struct{ ID string }
		if err = json.Unmarshal(raw, &center); err != nil {
			return nil, err
		}
		id := center.ID
		if !facilityID.MatchString(id) || found[id] {
			return nil, fmt.Errorf("invalid or duplicate ARTCC %q", id)
		}
		found[id] = true
		if err = writeAtomic(filepath.Join(dir, id+".json"), raw); err != nil {
			return nil, err
		}
	}
	return found, nil
}

func queueLayer(jobs map[string]string, base, crc, center, id string) error {
	dir := filepath.Join(crc, "VideoMaps", center)
	if err := os.MkdirAll(dir, 0755); err != nil {
		return err
	}
	file := id + ".geojson"
	jobs[filepath.Join(dir, file)] = base + "/" + center + "/" + file
	return nil
}

func planERAM(root, crc, base string, centers map[string]bool, jobs map[string]string) (map[string]pin, []string, error) {
	pins, err := manifest(filepath.Join(root, "eram.json"))
	if os.IsNotExist(err) {
		pins = map[string]pin{}
	} else if err != nil {
		return nil, nil, err
	}
	for id := range pins {
		if !centers[id] {
			return nil, nil, fmt.Errorf("missing previously published ARTCC %s", id)
		}
	}
	var changed []string
	for _, id := range slices.Sorted(maps.Keys(centers)) {
		b, err := readERAM(crc, id)
		if err != nil {
			return nil, nil, fmt.Errorf("%s: %w", id, err)
		}
		hash, err := b.sourceHash()
		if err != nil {
			return nil, nil, err
		}
		entry := pins[id]
		if hash != "" && hash == entry.Source {
			continue
		}
		entry.Source = hash
		pins[id] = entry
		changed = append(changed, id)
		for _, m := range b.VideoMaps {
			if err := queueLayer(jobs, base, crc, id, m.ID); err != nil {
				return nil, nil, err
			}
		}
	}
	return pins, changed, nil
}
