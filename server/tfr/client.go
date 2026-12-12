package main

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"time"
)

type mirror struct {
	archive    *archive
	cfg        config
	httpClient *http.Client
	state      snapshotStore
	now        func() time.Time
}

func newMirror(cfg config) (*mirror, error) {
	existing, err := loadSnapshot(cfg.StatePath, cfg.SourceURL, cfg.AllowEmpty)
	if err != nil {
		return nil, err
	}
	m := &mirror{
		cfg: cfg,
		httpClient: &http.Client{
			Timeout:       40 * time.Second,
			CheckRedirect: func(_ *http.Request, _ []*http.Request) error { return http.ErrUseLastResponse },
		},
		now: time.Now,
	}
	if cfg.Bucket != "" {
		a, err := openArchive(cfg)
		if err != nil {
			return nil, err
		}
		m.archive = a
	}
	m.state.set(existing)
	return m, nil
}

func (m *mirror) snapshot() snapshotFile { return m.state.get() }

func (m *mirror) sync(ctx context.Context) error {
	req, err := http.NewRequestWithContext(ctx, http.MethodGet, m.cfg.SourceURL, nil)
	if err != nil {
		return err
	}
	req.Header.Set("Accept", "application/geo+json, application/json")
	req.Header.Set("User-Agent", "REDS-TFR-Mirror/1.0 (+https://tfr.faa.gov)")
	resp, err := m.httpClient.Do(req)
	if err != nil {
		return fmt.Errorf("fetch FAA WFS: %w", err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("FAA WFS HTTP status %s", resp.Status)
	}
	// Reading at most limit+1 detects truncated-by-limit responses. Decode
	// only after the *entire* bounded body has been received successfully.
	raw, err := io.ReadAll(io.LimitReader(resp.Body, maxResponseBytes+1))
	if err != nil {
		return fmt.Errorf("read FAA WFS response: %w", err)
	}
	if len(raw) > int(maxResponseBytes) {
		return errors.New("FAA WFS response exceeds 32 MiB")
	}
	features, notams, err := validateGeoJSON(raw, m.cfg.AllowEmpty)
	if err != nil {
		return fmt.Errorf("reject FAA WFS response: %w", err)
	}
	// The WFS geometry does not supply ARTCC assignments. Join the separate
	// FAA TFR list on the short NOTAM ID. Never publish an unassigned snapshot
	// as a successful refresh: doing so would silently empty facility lists.
	listURL := m.cfg.ListURL
	if listURL == "" {
		listURL = defaultListURL
	}
	listReq, err := http.NewRequestWithContext(ctx, http.MethodGet, listURL, nil)
	if err != nil {
		return err
	}
	listReq.Header.Set("Accept", "application/json")
	listReq.Header.Set("User-Agent", "REDS-TFR-Mirror/1.0")
	listResp, err := m.httpClient.Do(listReq)
	if err != nil {
		return fmt.Errorf("fetch FAA TFR facility list: %w", err)
	}
	defer listResp.Body.Close()
	if listResp.StatusCode != http.StatusOK {
		return fmt.Errorf("FAA TFR facility list HTTP status %s", listResp.Status)
	}
	listRaw, err := io.ReadAll(io.LimitReader(listResp.Body, 4<<20+1))
	if err != nil {
		return fmt.Errorf("read FAA TFR facility list: %w", err)
	}
	if len(listRaw) > 4<<20 {
		return errors.New("FAA TFR facility list exceeds 4 MiB")
	}
	facilities, err := decodeTFRFacilities(listRaw)
	if err != nil {
		return err
	}
	var counts struct {
		Matched  *int `json:"numberMatched"`
		Returned *int `json:"numberReturned"`
		Total    *int `json:"totalFeatures"`
	}
	if err = json.Unmarshal(raw, &counts); err != nil {
		return err
	}
	if counts.Matched == nil && counts.Total == nil {
		return errors.New("missing WFS completeness count")
	}
	for _, n := range []*int{counts.Matched, counts.Returned, counts.Total} {
		if n != nil && *n != features {
			return errors.New("incomplete WFS feature count")
		}
	}
	var rows []struct {
		ID       string `json:"notam_id"`
		Facility string `json:"facility"`
		Category string `json:"type"`
	}
	if err = json.Unmarshal(listRaw, &rows); err != nil {
		return err
	}
	ids := map[string]bool{}
	for _, row := range rows {
		if !validDetailID(row.ID) || len(row.Facility) != 3 || row.Category == "" || ids[row.ID] {
			return errors.New("incomplete FAA list row")
		}
		ids[row.ID] = true
	}
	if features == 0 && len(rows) > 0 {
		return errors.New("empty WFS with nonempty FAA list")
	}
	raw, err = annotateTFRFacilities(raw, facilities)
	if err != nil {
		return err
	}
	// Reuse the same FAA list response for its official category and state.
	categories, err := decodeTFRCategories(listRaw)
	if err != nil {
		return err
	}
	raw, err = annotateTFRCategories(raw, categories)
	if err != nil {
		return err
	}
	details := map[string]detailFile{}
	raw, err = m.annotateSchedules(ctx, raw, ids, details)
	if err != nil {
		return fmt.Errorf("enrich FAA TFR activation schedules: %w", err)
	}
	// Match the extracted FAA city and state to a unique three-character
	// UN/LOCODE. Ambiguous or unknown matches keep the original city.
	raw, err = annotateTFRCityCodes(raw)
	if err != nil {
		return fmt.Errorf("enrich FAA TFR city codes: %w", err)
	}
	s := snapshotFile{
		Version:      1,
		ListSource:   listURL,
		DetailSource: m.cfg.DetailURL,
		List:         listRaw,
		Details:      details,
		PollSeconds:  int64(m.cfg.Interval / time.Second),
		Source:       m.cfg.SourceURL,
		LastSuccess:  m.now().UTC(),
		FeatureCount: features,
		NOTAMCount:   notams,
		GeoJSON:      raw,
	}
	if m.archive != nil {
		if err := m.archive.enqueue(ctx, s); err != nil {
			return err
		}
	}
	if err := persistSnapshot(m.cfg.StatePath, s); err != nil {
		return fmt.Errorf("save FAA TFR snapshot: %w", err)
	}
	m.state.set(s)
	return nil
}
