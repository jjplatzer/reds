package main

import (
	"compress/gzip"
	"crypto/sha256"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"
)

// Each process owns one UTC window. Defaults preserve the original N90 study.
var facility = "N90"
var start, window int64 = 1795449600e6, 600e6
var selected map[string]bool

type part struct {
	Start, Size int64
	URL         string `json:"browser_download_url"`
}
type traceEntry struct {
	ICAO         string
	Offset, Size int64
}
type index struct {
	Source struct {
		Date  string
		Parts []part
	}
	Entries []traceEntry
}

func study(root, mode, site, stamp string) error {
	t, e := time.Parse(time.RFC3339, stamp)
	if e != nil {
		return e
	}
	facility, start, window = site, t.UnixMicro(), 300e6
	rows, e := reports(root)
	if e != nil {
		return e
	}
	ids := map[string]bool{}
	longest := map[string]int64{}
	if mode == "outages" {
		observed = [][]report{}
	}
	for _, g := range generations(rows, true) {
		if len(g) < 3 {
			continue
		}
		id := address(g[0].address, g[0].address)
		v, e := strconv.ParseUint(id, 16, 24)
		if e == nil && v%3 != 0 {
			ids[id] = true
		}
	}
	if mode == "outages" {
		clear(ids)
		for _, g := range observed {
			if g[1].stamp-g[0].stamp > 20e6 {
				id := address(g[0].address, g[0].address)
				if id != "invalid" {
					longest[id] = max(longest[id], g[1].stamp-g[0].stamp)
					ids[id] = true
				}
			}
		}
	}
	if mode == "population" {
		for _, r := range rows {
			if id := address(r.address, r.address); id != "invalid" {
				ids[id] = true
			}
		}
	}
	var keys []string
	for id := range ids {
		keys = append(keys, id)
	}
	slices.SortFunc(keys, func(a, b string) int {
		// Oversample the longest observed intervals only in the coverage study.
		if longest[a] != longest[b] {
			return int(longest[b] - longest[a])
		}
		return strings.Compare(fmt.Sprintf("%x", sha256.Sum256([]byte(a))), fmt.Sprintf("%x", sha256.Sum256([]byte(b))))
	})
	selected = map[string]bool{}
	limit := min(24, len(keys))
	if mode == "population" {
		limit = len(keys)
	}
	for _, id := range keys[:limit] {
		selected[id] = true
	}
	fmt.Fprintln(os.Stderr, "rows eligible selected", len(rows), len(keys), len(selected))
	dir := filepath.Join(root, "traces")
	if mode == "inventory" {
		return profile(rows, dir)
	}
	if mode == "phase" {
		return phaseWindow(root, rows)
	}
	if mode == "study" {
		if e = profile(rows, dir); e != nil {
			return e
		}
		observed = [][]report{}
		return gaps(rows, dir, "eval", "0")
	}
	if e = os.MkdirAll(dir, 0700); e != nil {
		return e
	}
	var idx index
	day := t.UTC().Format("2006-01-02")
	if e = compressed(filepath.Join(root, "..", day+".zst"), func(r io.Reader) error { return json.NewDecoder(r).Decode(&idx) }); e != nil {
		return e
	}
	if idx.Source.Date != day {
		return fmt.Errorf("wrong day")
	}
	client := &http.Client{Timeout: 30 * time.Second}
	found, failed := 0, 0
	for _, x := range idx.Entries {
		if !selected[x.ICAO] {
			continue
		}
		found++
		path := filepath.Join(dir, x.ICAO+".json.gz")
		if _, e = os.Stat(path); e == nil {
			continue
		}
		if e = fetch(client, idx.Source.Parts, x, path); e != nil {
			if mode == "population" {
				failed++
				fmt.Fprintln(os.Stderr, "failed", x.ICAO, e)
				continue
			}
			return fmt.Errorf("%s: %w", x.ICAO, e)
		}
	}
	if mode == "population" {
		fmt.Fprintln(os.Stderr, "indexed", found, "absent", len(selected)-found)
		if failed > 0 {
			return fmt.Errorf("%d missing downloads, retry population before scoring", failed)
		}
	}
	return nil
}

// Fail closed if a mirror ignores Range. Never spool a daily part.
func fetch(c *http.Client, parts []part, x traceEntry, path string) error {
	if x.Size < 2 || x.Size > 16<<20 || x.Offset < 0 {
		return fmt.Errorf("invalid trace")
	}
	f, e := os.CreateTemp(filepath.Dir(path), "trace")
	if e != nil {
		return e
	}
	defer os.Remove(f.Name())
	defer f.Close()
	for i, p := range parts {
		l, r := max(x.Offset, p.Start)-p.Start, min(x.Offset+x.Size, p.Start+p.Size)-p.Start
		if l >= r {
			continue
		}
		if !strings.HasPrefix(p.URL, "https://github.com/adsblol/") && !strings.HasPrefix(p.URL, "https://release-assets.githubusercontent.com/") {
			return fmt.Errorf("unexpected origin")
		}
		req, e := http.NewRequest("GET", p.URL, nil)
		if e != nil {
			return e
		}
		req.Header.Set("Range", fmt.Sprintf("bytes=%d-%d", l, r-1))
		resp, e := c.Do(req)
		if e != nil {
			return e
		}
		if resp.StatusCode != 206 || resp.Header.Get("Content-Range") != fmt.Sprintf("bytes %d-%d/%d", l, r-1, p.Size) {
			resp.Body.Close()
			return fmt.Errorf("bad range %s", resp.Status)
		}
		parts[i].URL = resp.Request.URL.String()
		_, e = io.CopyN(f, resp.Body, r-l)
		resp.Body.Close()
		if e != nil {
			return e
		}
	}
	n, e := f.Seek(0, io.SeekCurrent)
	if e != nil || n != x.Size {
		return fmt.Errorf("short trace")
	}
	if _, e = f.Seek(0, 0); e != nil {
		return e
	}
	gz, e := gzip.NewReader(f)
	if e != nil {
		return e
	}
	defer gz.Close()
	if n, e = io.Copy(io.Discard, io.LimitReader(gz, 64<<20)); e != nil || n >= 64<<20 {
		return fmt.Errorf("bad gzip")
	}
	if e = f.Close(); e != nil {
		return e
	}
	return os.Rename(f.Name(), path)
}
