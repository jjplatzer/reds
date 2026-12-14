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
	for _, center := range slices.Sorted(maps.Keys(artccs)) {
		if err = get(urls.DataAPIBaseURL+"/artccs/"+center, filepath.Join(centers, center+".json"), ""); err != nil {
			return err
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
		dir := filepath.Join(crc, "VideoMaps", center)
		if err = os.MkdirAll(dir, 0755); err != nil {
			return err
		}
		for _, item := range next["videoMaps"].([]any) {
			file := item.(object)["id"].(string) + ".geojson"
			jobs[filepath.Join(dir, file)] = urls.VideoMapBaseURL + "/" + center + "/" + file
		}
	}
	if err = parallel(jobs, func(path, url string) error { return get(url, path, "") }); err != nil {
		return err
	}
	if len(changed) > 0 {
		if err = convert(crc, assets, "videomaps", changed, io.Discard); err != nil {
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
			pins[id] = pin{tag, sha}
		}
	}
	data, err := json.MarshalIndent(pins, "", "  ")
	if err != nil {
		return err
	}
	return writeAtomic(filepath.Join(work, "videomaps.json"), append(data, '\n'))
}
