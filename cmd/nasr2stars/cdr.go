// Coded departure routes from FAA NASR CDR.csv. The CSV has no release date;
// the caller supplies the discovered subscription date or an explicit date.
package main

import (
	"archive/zip"
	"bytes"
	"encoding/json"
	"fmt"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"time"
)

var cdrFields = []field{
	{"RCode", "code", false}, {"Orig", "origin", false}, {"Dest", "destination", false},
	{"DepFix", "departure_fix", false}, {"Route String", "route", false},
	{"DCNTR", "departure_artcc", false}, {"ACNTR", "arrival_artcc", false},
	{"TCNTRs", "traversed_artccs", false}, {"CoordReq", "coordination_required", false},
	{"Play", "play", false}, {"NavEqp", "navigation_equipment", false}, {"Length", "length_nm", false},
}
var cdrCode = regexp.MustCompile(`^[A-Z0-9]{8}$`)

type cdrBundle struct {
	Version       int      `json:"version"`
	EffectiveDate string   `json:"effective_date"`
	Source        string   `json:"source"`
	Routes        []record `json:"routes"`
}

func convertCDR(raw []byte, effectiveDate string) ([]byte, result, error) {
	status := result{CDRCounts: &CDRCounts{}}
	if _, err := time.Parse("2006-01-02", effectiveDate); err != nil {
		return nil, status, fmt.Errorf("invalid CDR release date: %w", err)
	}
	var t table
	var err error
	if bytes.HasPrefix(raw, []byte("PK")) {
		z, e := zip.NewReader(bytes.NewReader(raw), int64(len(raw)))
		if e != nil {
			return nil, status, fmt.Errorf("open CDR ZIP: %w", e)
		}
		t, err = readTable(z, "CDR.csv", cdrFields, nil)
	} else {
		t, err = parseTable(raw, "CDR.csv", cdrFields, nil)
	}
	if err != nil {
		return nil, status, err
	}
	if len(t.rows) == 0 {
		return nil, status, fmt.Errorf("CDR table must not be empty")
	}
	b := cdrBundle{Version: 1, EffectiveDate: effectiveDate, Source: "FAA NASR CDR CSV", Routes: []record{}}
	seen := make(map[string]bool)
	for i, row := range t.rows {
		fail := func(message string) ([]byte, result, error) {
			return nil, status, fmt.Errorf("CDR.csv row %d: %s", i+2, message)
		}
		rec, err := project(t, row, cdrFields)
		if err != nil {
			return fail(err.Error())
		}
		for _, f := range cdrFields {
			if f.source != "TCNTRs" && f.source != "Play" && f.source != "Length" && rec[f.name] == nil {
				return fail("empty " + f.source)
			}
		}
		code := t.value(row, "RCode")
		if !cdrCode.MatchString(code) {
			return fail("invalid RCode: expected eight alphanumeric characters")
		}
		if seen[code] {
			return fail("duplicate RCode " + code)
		}
		seen[code] = true
		switch t.value(row, "CoordReq") {
		case "Y":
			rec["coordination_required"] = true
		case "N":
			rec["coordination_required"] = false
		default:
			return fail("invalid CoordReq: expected Y or N")
		}
		eq, err := strconv.Atoi(t.value(row, "NavEqp"))
		if err != nil || eq < 1 || eq > 3 {
			return fail("invalid NavEqp: expected 1, 2 or 3")
		}
		rec["navigation_equipment"] = eq
		if length := t.value(row, "Length"); length != "" {
			n, err := strconv.ParseUint(length, 10, 32)
			if err != nil {
				return fail("invalid Length: expected nonnegative integer nautical miles")
			}
			rec["length_nm"] = n
		}
		centers := strings.Fields(t.value(row, "TCNTRs"))
		if centers == nil {
			centers = []string{}
		}
		// Preserve the source list order; it need not be flight traversal order.
		rec["traversed_artccs"] = centers
		b.Routes = append(b.Routes, rec)
	}
	sort.Slice(b.Routes, func(i, j int) bool { return b.Routes[i]["code"].(string) < b.Routes[j]["code"].(string) })
	status.EffectiveDate, status.Routes = effectiveDate, len(b.Routes)
	data, err := json.Marshal(b)
	return data, status, err
}
