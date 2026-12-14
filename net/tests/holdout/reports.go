package main

import (
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"encoding/xml"
	"fmt"
	"io"
	"io/fs"
	"math"
	"os"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"

	"github.com/klauspost/compress/zstd"
)

// Bind the cache to the original experiment's sorted compact source JSON.
func cache(root string) (string, error) {
	var index struct {
		Version int
		Source  map[string]any
	}
	err := compressed(filepath.Join(root, "index.json.zst"), func(r io.Reader) error {
		d := json.NewDecoder(r)
		d.UseNumber()
		return d.Decode(&index)
	})
	if err != nil {
		return "", err
	}
	if index.Version != 1 || index.Source["date"] != "2026-11-23" {
		return "", fmt.Errorf("expected 2026-11-23 v1 index")
	}
	data, err := json.Marshal(index.Source)
	if err != nil {
		return "", err
	}
	return filepath.Join(root, "cache/adsb/2026-11-23", fmt.Sprintf("%x", sha256.Sum256(data))), nil
}

func compressed(path string, read func(io.Reader) error) error {
	f, err := os.Open(path)
	if err != nil {
		return err
	}
	defer f.Close()
	dec, err := zstd.NewReader(f, zstd.WithDecoderConcurrency(1))
	if err != nil {
		return err
	}
	defer dec.Close()
	return read(dec)
}

type report struct {
	number, address, status, writer      string
	stamp, receipt, sequence             int64
	lat, lon, vx, vy                     float64
	position, newTrack, frozen, velocity bool
}

type track struct {
	Number  string `xml:"trackNum"`
	Address string `xml:"acAddress"`
	Time    string `xml:"mrtTime"`
	Lat     string `xml:"lat"`
	Lon     string `xml:"lon"`
	VX      string `xml:"vx"`
	VY      string `xml:"vy"`
	Status  string `xml:"status"`
	New     string `xml:"new"`
	Pseudo  string `xml:"pseudo"`
	Frozen  string `xml:"frozen"`
}

func flag(s string) bool { s = strings.TrimSpace(s); return s == "1" || strings.EqualFold(s, "true") }
func number(s string) (float64, bool) {
	v, err := strconv.ParseFloat(strings.TrimSpace(s), 64)
	if err != nil || math.IsNaN(v) || math.IsInf(v, 0) {
		return 0, false
	}
	return v, true
}

func readReports(r io.Reader, rows *[]report) error {
	d := json.NewDecoder(r)
	for {
		var e struct {
			Facility, Root, Encoding, Body, Writer string
			ReceivedAt                             time.Time
			Sequence                               int64
		}
		if err := d.Decode(&e); err == io.EOF {
			return nil
		} else if err != nil {
			return err
		}
		if e.Facility != facility {
			return fmt.Errorf("unexpected facility %s", e.Facility)
		}
		if e.Root != "" && e.Root != "TATrackAndFlightPlan" {
			continue
		}
		var body []byte
		switch e.Encoding {
		case "text":
			body = []byte(e.Body)
		case "base64":
			b, err := base64.StdEncoding.DecodeString(e.Body)
			if err != nil {
				return err
			}
			body = b
		default:
			return fmt.Errorf("unknown encoding %s", e.Encoding)
		}
		var doc struct {
			XMLName   xml.Name `xml:"TATrackAndFlightPlan"`
			Src       string   `xml:"src"`
			SrcTracon string   `xml:"srcTracon"`
			Tracon    string   `xml:"tracon"`
			Tracks    []track  `xml:"record>track"`
		}
		if xml.Unmarshal(body, &doc) != nil {
			continue
		}
		src := strings.TrimSpace(doc.Src)
		if src == "" {
			src = strings.TrimSpace(doc.SrcTracon)
		}
		if src == "" {
			src = strings.TrimSpace(doc.Tracon)
		}
		if !strings.EqualFold(src, facility) {
			continue
		}
		for _, t := range doc.Tracks {
			id := strings.TrimSpace(t.Number)
			stamp, err := time.Parse(time.RFC3339Nano, strings.TrimSpace(t.Time))
			if err != nil || id == "" || id == "0" {
				continue
			}
			if flag(t.Pseudo) {
				*rows = append(*rows, report{number: id, stamp: stamp.UnixMicro(), receipt: e.ReceivedAt.UnixMicro(), sequence: e.Sequence, writer: e.Writer, status: "pseudo"})
				continue
			}
			lat, a := number(t.Lat)
			lon, b := number(t.Lon)
			vx, x := number(t.VX)
			vy, y := number(t.VY)
			*rows = append(*rows, report{number: id, address: strings.TrimSpace(t.Address), status: strings.ToLower(strings.TrimSpace(t.Status)), writer: e.Writer, sequence: e.Sequence,
				stamp: stamp.UnixMicro(), receipt: e.ReceivedAt.UnixMicro(), lat: lat, lon: lon, vx: vx, vy: vy, velocity: x && y,
				position: a && b && math.Abs(lat) <= 90 && math.Abs(lon) <= 180 && (lat != 0 || lon != 0), newTrack: flag(t.New), frozen: flag(t.Frozen)})
		}
	}
}

func reports(root string) ([]report, error) {
	var rows []report
	err := filepath.WalkDir(filepath.Join(root, "tais"), func(path string, d fs.DirEntry, err error) error {
		if err != nil {
			return err
		}
		if !d.IsDir() && strings.HasSuffix(path, ".jsonl.zst") {
			return compressed(path, func(r io.Reader) error { return readReports(r, &rows) })
		}
		return nil
	})
	return rows, err
}

// Keep the experiment's microsecond resolution and replace equal timestamps
// within one generation. A drop prevents late reports reviving the old track.
func reconstruct(rows []report) [][]report { return generations(rows, false) }
func generations(rows []report, strict bool) [][]report {
	slices.SortStableFunc(rows, func(a, b report) int {
		if a.receipt != b.receipt {
			return int(a.receipt - b.receipt)
		}
		if a.writer != b.writer {
			return strings.Compare(a.writer, b.writer)
		}
		return int(a.sequence - b.sequence)
	})
	current := map[string]report{}
	dropped := map[string]int64{}
	generation := map[string]int{}
	var groups [][]report
	for _, r := range rows {
		key := r.number
		if r.status == "pseudo" && !strict {
			continue
		}
		prev, exists := current[key]
		if r.stamp <= dropped[key] || r.stamp < prev.stamp {
			continue
		}
		if r.status == "drop" {
			delete(current, key)
			dropped[key] = r.stamp
			continue
		}
		if strict && (r.status == "pseudo" || !r.position || !r.eligible() || r.address == "" || r.receipt-r.stamp > 30e6) {
			delete(current, key)
			continue
		}
		if !r.position || r.receipt-r.stamp > 30e6 {
			continue
		}
		if observed != nil && exists && !r.newTrack && prev.address == r.address && prev.stamp >= start && r.stamp < start+window && r.stamp-prev.stamp >= 10e6 && r.stamp-prev.stamp <= 120e6 {
			observed = append(observed, []report{prev, r})
		}
		if !exists || strict && (r.newTrack || r.stamp-prev.stamp > 20e6 || r.address != prev.address) || r.stamp > prev.stamp && (r.newTrack || r.receipt-prev.stamp > 30e6 || r.address != "" && prev.address != "" && prev.address != r.address) {
			generation[key] = len(groups)
			groups = append(groups, nil)
		}
		current[key] = r
		if r.stamp < start || r.stamp >= start+window {
			continue
		}
		i := generation[key]
		g := groups[i]
		if len(g) > 0 && g[len(g)-1].stamp == r.stamp {
			g[len(g)-1] = r
		} else {
			groups[i] = append(g, r)
		}
	}
	return groups
}
