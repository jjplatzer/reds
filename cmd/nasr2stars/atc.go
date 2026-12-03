// Facility menu metadata from FAA NASR ATC_BASE.csv.
package main

import (
	"archive/zip"
	"bytes"
	"encoding/json"
	"fmt"
	"sort"
	"time"
)

var atcBaseFields = []field{
	{"FACILITY_ID", "id", false},
	{"FACILITY_NAME", "name", false},
	{"FACILITY_TYPE", "type", false},
}

type atcBundle struct {
	Version       int      `json:"version"`
	EffectiveDate string   `json:"effective_date"`
	Source        string   `json:"source"`
	Facilities    []record `json:"facilities"`
}

func convertATC(raw []byte) ([]byte, result, error) {
	status := result{ATCCounts: &ATCCounts{}}
	z, err := zip.NewReader(bytes.NewReader(raw), int64(len(raw)))
	if err != nil {
		return nil, status, fmt.Errorf("open ATC ZIP: %w", err)
	}
	t, err := readTable(z, "ATC_BASE.csv", atcBaseFields, []string{"EFF_DATE"})
	if err != nil {
		return nil, status, err
	}
	if len(t.rows) == 0 {
		return nil, status, fmt.Errorf("ATC_BASE must not be empty")
	}
	b := atcBundle{Version: 1, Source: "FAA NASR ATC CSV", Facilities: []record{}}
	seen := make(map[[2]string]bool)
	for i, row := range t.rows {
		context := fmt.Sprintf("%s row %d", t.name, i+2)
		date, err := time.Parse("2006/01/02", t.value(row, "EFF_DATE"))
		if err != nil {
			return nil, status, fmt.Errorf("%s: invalid EFF_DATE: %w", context, err)
		}
		d := date.Format("2006-01-02")
		if b.EffectiveDate == "" {
			b.EffectiveDate = d
		}
		if b.EffectiveDate != d {
			return nil, status, fmt.Errorf("%s: mixed effective dates", context)
		}
		rec, err := project(t, row, atcBaseFields)
		if err != nil {
			return nil, status, err
		}
		for _, f := range atcBaseFields {
			if rec[f.name] == nil {
				return nil, status, fmt.Errorf("%s: empty %s", context, f.source)
			}
		}
		key := [2]string{rec["id"].(string), rec["type"].(string)}
		if seen[key] {
			return nil, status, fmt.Errorf("%s: duplicate facility %v", context, key)
		}
		seen[key] = true
		b.Facilities = append(b.Facilities, rec)
	}
	sort.Slice(b.Facilities, func(i, j int) bool {
		a, c := b.Facilities[i], b.Facilities[j]
		if a["id"] != c["id"] {
			return a["id"].(string) < c["id"].(string)
		}
		return a["type"].(string) < c["type"].(string)
	})
	status.EffectiveDate, status.Facilities = b.EffectiveDate, len(b.Facilities)
	data, err := json.Marshal(b)
	return data, status, err
}
