package main

import (
	"crypto/sha256"
	"encoding/json"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

func TestReleaseCache(t *testing.T) {
	root := t.TempDir()
	path := filepath.Join(root, "manifest")
	out, cache := filepath.Join(root, "out"), filepath.Join(root, "cache")
	target := filepath.Join(out, "N90"+suffix)
	sha := fmt.Sprintf("%x", sha256.Sum256([]byte("fixture")))
	set := func(id, tag, sum string) {
		b, err := json.Marshal(map[string]pin{id: {Release: tag, SHA: sum}})
		if err != nil {
			t.Fatal(err)
		}
		putFile(t, path, b)
	}
	calls := 0
	get := func(url, dst, sum string) error {
		calls++
		if !strings.HasSuffix(url, "/videomaps-test/N90.json.zst") {
			return fmt.Errorf("bad URL %s", url)
		}
		return publish(dst, sum, strings.NewReader("fixture"))
	}
	set("N90", "videomaps-test", sha)
	stale := filepath.Join(out, "OLD"+suffix)
	putFile(t, stale, nil)
	check := func(want int) {
		t.Helper()
		if err := install(path, out, cache, get); err != nil {
			t.Fatal(err)
		}
		if sum, err := digest(target); err != nil || sum != sha || calls != want {
			t.Fatalf("sum %s downloads %d: %v", sum, calls, err)
		}
	}
	check(1)
	if _, err := os.Stat(stale); !os.IsNotExist(err) {
		t.Fatal("stale file retained")
	}
	original, _ := os.Stat(target)
	check(1)
	if current, _ := os.Stat(target); !os.SameFile(original, current) {
		t.Fatal("rewrote unchanged target")
	}
	if err := os.Remove(target); err != nil {
		t.Fatal(err)
	}
	check(1)
	putFile(t, target, nil)
	putFile(t, filepath.Join(cache, sha), nil)
	check(2)
	bad := strings.Repeat("0", 64)
	set("N90", "videomaps-test", bad)
	if err := install(path, out, cache, get); err == nil || !strings.Contains(err.Error(), "checksum mismatch") {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(cache, bad)); !os.IsNotExist(err) {
		t.Fatal("bad blob cached")
	}
	if sum, _ := digest(target); sum != sha {
		t.Fatal("lost valid target")
	}
	for _, p := range [][3]string{{"../N90", "videomaps-test", sha}, {"N90", "videomaps-../x", sha}, {"N90", "videomaps-test", "short"}} {
		set(p[0], p[1], p[2])
		if err := install(path, out, cache, get); err == nil {
			t.Fatal(p)
		}
	}
}

func TestUpdate(t *testing.T) {
	crc := fixture(t)
	root := t.TempDir()
	if err := run([]string{"-product", "config", "-in", crc, "-out", filepath.Join(root, "config"), "N90"}, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	manifestPath := filepath.Join(root, "videomaps.json")
	putFile(t, manifestPath, []byte(`{"N90":{"release":"videomaps-old","sha256":"`+strings.Repeat("0", 64)+`"}}`))
	get := func(url, path, sha string) error {
		var src string
		switch url {
		case "https://configuration.vnas.vatsim.net/":
			return writeAtomic(path, []byte(`{"dataApiBaseUrl":"https://data","videoMapBaseUrl":"https://maps"}`))
		case "https://data/artccs":
			raw, err := readJSON(filepath.Join(crc, "ARTCCs/ZNY.json"))
			if err != nil {
				return err
			}
			zny := strings.Replace(string(raw), `{"facility":{`, `{"id":"ZNY","facility":{"eramConfiguration":{"geoMaps":[]},`, 1)
			// This center is absent from the STARS facility manifest.
			const zla = `{"id":"ZLA","facility":{"id":"ZLA","eramConfiguration":{
                "geoMaps":[{"name":"WEST","videoMapIds":["LA1"]}]}},
                "videoMaps":[{"id":"LA1","lastUpdatedAt":"now"}]}`
			return writeAtomic(path, []byte("["+zny+","+zla+"]"))
		case "https://maps/ZLA/LA1.geojson":
			return writeAtomic(path, []byte(testGeoJSON))
		default:
			src = "VideoMaps/" + strings.TrimPrefix(url, "https://maps/")
		}
		data, err := os.ReadFile(filepath.Join(crc, src))
		if err != nil {
			return err
		}
		return writeAtomic(path, data)
	}
	work := filepath.Join(root, "first")
	broken := func(url, path, sha string) error {
		if strings.HasSuffix(url, ".geojson") {
			return io.ErrUnexpectedEOF
		}
		return get(url, path, sha)
	}
	if err := update(root, work, "videomaps-first", broken); err == nil {
		t.Fatal("partial download accepted")
	}
	if _, err := os.Stat(work); !os.IsNotExist(err) {
		t.Fatal("published incomplete stage")
	}
	if err := update(root, work, "videomaps-first", get); err != nil {
		t.Fatal(err)
	}
	data, err := os.ReadFile(filepath.Join(work, "videomaps.json"))
	if err != nil {
		t.Fatal(err)
	}
	putFile(t, manifestPath, data)
	pins, err := manifest(manifestPath)
	if err != nil {
		t.Fatal(err)
	}
	if sha, err := digest(filepath.Join(work, "assets/N90"+suffix)); err != nil || sha != pins["N90"].SHA {
		t.Fatal("incorrect pin")
	}
	eramPath := filepath.Join(root, "eram.json")
	eramData, err := os.ReadFile(filepath.Join(work, "eram.json"))
	if err != nil {
		t.Fatal(err)
	}
	putFile(t, eramPath, eramData)
	ep, err := manifest(eramPath)
	if err != nil || len(ep) != 2 || ep["ZLA"].Source == "" {
		t.Fatal(ep, err)
	}
	if sum, err := digest(filepath.Join(work, "assets/ZLA"+suffix)); err != nil || sum != ep["ZLA"].SHA {
		t.Fatal("missing standalone ARTCC asset")
	}
	again := filepath.Join(root, "second")
	if err := update(root, again, "videomaps-second", func(url, path, sha string) error {
		if strings.Contains(url, "/ZLA/") {
			return io.ErrUnexpectedEOF
		}
		return get(url, path, sha)
	}); err != nil {
		t.Fatal(err)
	}
	for _, dir := range []string{"assets", "config"} {
		files, err := os.ReadDir(filepath.Join(again, dir))
		if err != nil || len(files) != 0 {
			t.Fatal("unchanged resource restaged", files, err)
		}
	}
	if next, err := os.ReadFile(filepath.Join(again, "videomaps.json")); err != nil || string(next) != string(data) {
		t.Fatal("release changed")
	}
}

func TestMapFields(t *testing.T) {
	local := object{"custom": true, "mapGroups": 1}
	list := []any{object{"id": "M1", "lastUpdatedAt": "now"}}
	old := object{"videoMaps": list, "starsConfiguration": local}
	fresh := object{"videoMaps": list, "starsConfiguration": object{"videoMapIds": []any{"M1"}}}
	changed, geometry, err := mergeConfig(old, fresh)
	if err != nil || !changed || geometry || local["custom"] != true || local["mapGroups"] != nil {
		t.Fatal(old, err)
	}
	fresh["videoMaps"] = []any{object{"id": "../x"}}
	if _, _, err = mergeConfig(old, fresh); err == nil {
		t.Fatal("unsafe geometry path")
	}
}
