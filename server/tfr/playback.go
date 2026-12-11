package main

import (
	"context"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"io"
	"log"
	"net/http"
	"os"
	"os/exec"
	"time"
)

// Feature and part indices correspond to the original GeoJSON arrays, including
// polygons with holes. Unknown areas must remain distinguishable from inactive.
func (a activation) at(t time.Time) string {
	if a.Indefinite {
		return "active"
	}
	for _, v := range a.Intervals {
		if !t.Before(v.Start) && t.Before(v.End) {
			return "active"
		}
	}
	if !a.Known {
		return "unknown"
	}
	return "inactive"
}

type playback struct {
	Areas    map[string][]string `json:"areas"`
	Snapshot snapshotFile        `json:"snapshot"`
	Stale    bool                `json:"stale"`
	Parts    [][]string          `json:"parts"`
}

func (a *archive) playback(ctx context.Context, t time.Time) (playback, error) {
	var out playback
	e, err := selectEntry(ctx, a.store, t)
	if err != nil {
		return out, err
	}
	f, err := os.CreateTemp("", "tfr-seek-*")
	if err != nil {
		return out, err
	}
	defer os.Remove(f.Name())
	if err = f.Close(); err != nil {
		return out, err
	}
	if err = a.store.get(ctx, e.key(), f.Name()); err != nil {
		return out, err
	}
	f, err = os.Open(f.Name())
	if err != nil {
		return out, err
	}
	defer f.Close()
	h := sha256.New()
	if _, err = io.Copy(h, f); err != nil {
		return out, err
	}
	if hex.EncodeToString(h.Sum(nil)) != e.digest {
		return out, errors.New("historical checksum mismatch")
	}
	cmd := exec.CommandContext(ctx, "zstd", "-qdc", f.Name())
	pipe, err := cmd.StdoutPipe()
	if err != nil {
		return out, err
	}
	if err = cmd.Start(); err != nil {
		return out, err
	}
	dec := json.NewDecoder(io.LimitReader(pipe, maxSnapshotBytes))
	err = dec.Decode(&out.Snapshot)
	pipe.Close()
	wait := cmd.Wait()
	if err != nil {
		return out, err
	}
	if wait != nil {
		return out, wait
	}
	s := out.Snapshot
	if s.Version != 1 || s.LastSuccess.UTC().Format(stampLayout) != e.stamp || s.PollSeconds <= 0 {
		return out, errors.New("invalid historical observation")
	}
	out.Stale = t.Sub(s.LastSuccess) > 3*time.Duration(s.PollSeconds)*time.Second
	var fc struct {
		Features []struct {
			Properties struct {
				Parts []activation `json:"TFR_PART_SCHEDULES"`
			}
		}
	}
	if err = json.Unmarshal(s.GeoJSON, &fc); err != nil {
		return out, err
	}
	out.Areas = make(map[string][]string, len(s.Details))
	for id, doc := range s.Details {
		for _, area := range doc.Areas {
			out.Areas[id] = append(out.Areas[id], area.Schedule.at(t))
		}
	}
	out.Parts = make([][]string, len(fc.Features))
	for i, f := range fc.Features {
		for _, part := range f.Properties.Parts {
			out.Parts[i] = append(out.Parts[i], part.at(t))
		}
	}
	return out, nil
}
func (m *mirror) playbackHandler() http.HandlerFunc {
	slot := make(chan struct{}, 1)
	return func(w http.ResponseWriter, r *http.Request) {
		if r.Method != "GET" {
			w.WriteHeader(405)
			return
		}
		t, err := time.Parse(time.RFC3339Nano, r.URL.Query().Get("at"))
		if err != nil {
			http.Error(w, "at requires an RFC3339 timestamp", 400)
			return
		}
		if m.archive == nil {
			http.Error(w, "archive disabled", 503)
			return
		}
		select {
		case slot <- struct{}{}:
			defer func() { <-slot }()
		default:
			http.Error(w, "playback busy", 503)
			return
		}
		if r.URL.Path == "/v1/lookup" {
			e, err := selectEntry(r.Context(), m.archive.store, t)
			if err != nil {
				playbackError(w, err)
				return
			}
			observed, _ := time.Parse(stampLayout, e.stamp)
			writeJSON(w, http.StatusOK, map[string]any{"observedAt": observed, "key": e.key(), "sha256": e.digest})
			return
		}
		p, err := m.archive.playback(r.Context(), t)
		if err != nil {
			playbackError(w, err)
			return
		}
		writeJSON(w, 200, p)
	}
}

func playbackError(w http.ResponseWriter, err error) {
	if errors.Is(err, errCoverage) {
		http.Error(w, "missing historical coverage", 404)
		return
	}
	log.Printf("[TFR] historical lookup: %v", err)
	http.Error(w, "historical archive unavailable", 503)
}
