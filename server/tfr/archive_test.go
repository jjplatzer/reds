package main

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"errors"
	"os"
	"path/filepath"
	"sort"
	"strings"
	"testing"
	"time"
)

// Simulate a lost response after S3 committed the immutable object.
type memoryObjects struct {
	data map[string][]byte
	fail string
}

func (s *memoryObjects) put(_ context.Context, key, path, sum string, immutable bool) error {
	b, err := os.ReadFile(path)
	if err != nil {
		return err
	}
	h := sha256.Sum256(b)
	if base64.StdEncoding.EncodeToString(h[:]) != sum {
		return errors.New("bad checksum")
	}
	if old, ok := s.data[key]; ok && immutable && !bytes.Equal(old, b) {
		return errors.New("immutable object conflict")
	}
	s.data[key] = b
	if s.fail != "" && strings.Contains(key, s.fail) {
		return errors.New("lost acknowledgement")
	}
	return nil
}
func (s *memoryObjects) first(_ context.Context, after string) (string, error) {
	var keys []string
	for k := range s.data {
		if strings.HasPrefix(k, archivePrefix+"index/") && k > after {
			keys = append(keys, k)
		}
	}
	if len(keys) == 0 {
		return "", errCoverage
	}
	sort.Strings(keys)
	return keys[0], nil
}
func (s *memoryObjects) get(_ context.Context, key, path string) error {
	b, ok := s.data[key]
	if !ok {
		return os.ErrNotExist
	}
	return os.WriteFile(path, b, 0600)
}

func TestArchiveRecoveryAndPlayback(t *testing.T) {
	ctx := context.Background()
	cfg := config{Spool: t.TempDir(), SpoolLimit: 4 << 20}
	remote := &memoryObjects{data: map[string][]byte{}, fail: "/snapshots/"}
	start := func() *archive {
		a, err := openArchive(cfg)
		if err != nil {
			t.Fatal(err)
		}
		a.store = remote
		return a
	}
	a := start()
	if _, err := openArchive(cfg); err == nil {
		t.Fatal("second writer acquired spool")
	}
	t0 := time.Date(2026, 12, 8, 23, 58, 0, 123, time.UTC)
	s := snapshotFile{Version: 1, LastSuccess: t0, PollSeconds: 300, FeatureCount: 1, NOTAMCount: 1,
		GeoJSON: json.RawMessage(`{"type":"FeatureCollection","features":[{"type":"Feature","properties":{"NOTAM_KEY":"6/1234","TFR_PART_SCHEDULES":[{"known":true,"intervals":[{"start":"2026-12-09T00:00:00Z","end":"2026-12-09T02:00:00Z"}]},{"known":false}]},"geometry":{"type":"MultiPolygon","coordinates":[[[[0,0],[1,0],[0,1],[0,0]]],[[[2,2],[3,2],[2,3],[2,2]]]]}}]}`)}
	if err := a.enqueue(ctx, s); err != nil {
		t.Fatal(err)
	}
	if err := a.drain(ctx); err == nil {
		t.Fatal("expected upload failure")
	}
	if _, ok := remote.data[archivePrefix+"latest.json.zst"]; ok {
		t.Fatal("published unverified latest")
	}
	if _, err := a.playback(ctx, t0); !errors.Is(err, errCoverage) {
		t.Fatalf("unpublished observation: %v", err)
	}
	a.lock.Close()
	remote.fail = ""
	a = start()
	defer a.lock.Close()
	if err := a.drain(ctx); err != nil {
		t.Fatal(err)
	}
	if len(remote.data) != 3 {
		t.Fatalf("retry created %d objects", len(remote.data))
	}
	assert := func(at time.Time, count int, parts string, stale bool) {
		t.Helper()
		p, err := a.playback(ctx, at)
		if err != nil {
			t.Fatal(err)
		}
		var got string
		if len(p.Parts) > 0 {
			got = strings.Join(p.Parts[0], ",")
		}
		if p.Snapshot.FeatureCount != count || got != parts || p.Stale != stale {
			t.Fatalf("at %v got features=%d parts=%s stale=%v", at, p.Snapshot.FeatureCount, got, p.Stale)
		}
	}
	assert(t0, 1, "inactive,unknown", false)
	assert(t0.Add(4*time.Minute), 1, "active,unknown", false)
	s.LastSuccess = t0.Add(7 * time.Minute)
	s.GeoJSON = bytes.ReplaceAll(s.GeoJSON, []byte("02:00:00Z"), []byte("00:06:00Z"))
	if err := a.enqueue(ctx, s); err != nil {
		t.Fatal(err)
	}
	if err := a.drain(ctx); err != nil {
		t.Fatal(err)
	}
	assert(s.LastSuccess, 1, "active,unknown", false)
	assert(time.Date(2026, 12, 9, 0, 6, 0, 0, time.UTC), 1, "inactive,unknown", false)
	s.LastSuccess = t0.Add(10 * time.Minute)
	s.FeatureCount = 0
	s.NOTAMCount = 0
	s.GeoJSON = json.RawMessage(`{"type":"FeatureCollection","features":[]}`)
	if err := a.enqueue(ctx, s); err != nil {
		t.Fatal(err)
	}
	if err := a.drain(ctx); err != nil {
		t.Fatal(err)
	}
	assert(s.LastSuccess, 0, "", false)
	assert(s.LastSuccess.Add(time.Hour), 0, "", true)
	assert(t0.Add(4*time.Minute), 1, "active,unknown", false)
	if _, err := a.playback(ctx, t0.Add(-time.Nanosecond)); !errors.Is(err, errCoverage) {
		t.Fatal("used future snapshot", err)
	}
	files, _ := filepath.Glob(filepath.Join(a.dir, "*.zst"))
	if len(files) != 0 {
		t.Fatal("verified objects remain in spool")
	}
}
func TestSpoolExhaustionPreservesPending(t *testing.T) {
	a, err := openArchive(config{Spool: t.TempDir(), SpoolLimit: 1 << 20})
	if err != nil {
		t.Fatal(err)
	}
	defer a.lock.Close()
	s := snapshotFile{Version: 1, LastSuccess: time.Now().UTC()}
	if err = a.enqueue(context.Background(), s); err != nil {
		t.Fatal(err)
	}
	a.limit = 1
	s.LastSuccess = s.LastSuccess.Add(time.Second)
	if err = a.enqueue(context.Background(), s); err == nil {
		t.Fatal("accepted over-limit spool")
	}
	n, _, _, err := a.usage()
	if n != 1 || err != nil {
		t.Fatal("pending file lost", n, err)
	}
}
