// Airport and runway conversion for FAA NASR APT CSV archives.
package main

import (
	"archive/zip"
	"bytes"
	"encoding/json"
	"fmt"
	"sort"
	"time"
)

// These explicit mappings define schema version 1. Additional FAA columns
// are ignored; removal of a mapped column is an error, not silent data loss.
var airportFields = []field{
	{"SITE_NO", "site_number", false}, {"SITE_TYPE_CODE", "facility_type", false},
	{"ARPT_ID", "faa_id", false}, {"ICAO_ID", "icao_id", false}, {"ARPT_NAME", "name", false},
	{"CITY", "city", false}, {"STATE_CODE", "state", false}, {"COUNTRY_CODE", "country", false},
	{"ARPT_STATUS", "status", false}, {"FACILITY_USE_CODE", "use_code", false}, {"OWNERSHIP_TYPE_CODE", "ownership_code", false},
	{"LAT_DECIMAL", "latitude_deg", true}, {"LONG_DECIMAL", "longitude_deg", true}, {"ELEV", "elevation_ft_msl", true},
	{"MAG_VARN", "magnetic_variation_deg", true}, {"MAG_HEMIS", "magnetic_variation_direction", false},
	{"MAG_VARN_YEAR", "magnetic_variation_year", true}, {"TPA", "traffic_pattern_altitude_ft_agl", true},
	{"RESP_ARTCC_ID", "responsible_artcc", false}, {"TWR_TYPE_CODE", "tower_type", false},
	{"NOTAM_ID", "notam_id", false}, {"FSS_ID", "fss_id", false},
}
var runwayFields = []field{
	{"RWY_ID", "id", false}, {"RWY_LEN", "length_ft", true}, {"RWY_WIDTH", "width_ft", true},
	{"SURFACE_TYPE_CODE", "surface_code", false}, {"COND", "condition", false},
	{"TREATMENT_CODE", "treatment_code", false}, {"RWY_LGT_CODE", "lighting_code", false},
}
var endFields = []field{
	{"RWY_END_ID", "id", false}, {"TRUE_ALIGNMENT", "true_heading_deg", true},
	{"LAT_DECIMAL", "latitude_deg", true}, {"LONG_DECIMAL", "longitude_deg", true}, {"RWY_END_ELEV", "elevation_ft_msl", true},
	{"LAT_DISPLACED_THR_DECIMAL", "displaced_threshold_latitude_deg", true},
	{"LONG_DISPLACED_THR_DECIMAL", "displaced_threshold_longitude_deg", true},
	{"DISPLACED_THR_ELEV", "displaced_threshold_elevation_ft_msl", true}, {"DISPLACED_THR_LEN", "displaced_threshold_length_ft", true},
	{"TDZ_ELEV", "touchdown_zone_elevation_ft_msl", true}, {"THR_CROSSING_HGT", "threshold_crossing_height_ft_agl", true},
	{"VISUAL_GLIDE_PATH_ANGLE", "visual_glide_path_angle_deg", true},
	{"ILS_TYPE", "ils_type", false}, {"VGSI_CODE", "visual_glide_slope_indicator_code", false},
	{"RIGHT_HAND_TRAFFIC_PAT_FLAG", "right_hand_traffic_pattern_code", false},
	{"RWY_MARKING_TYPE_CODE", "marking_code", false}, {"APCH_LGT_SYSTEM_CODE", "approach_lighting_code", false},
	{"TKOF_RUN_AVBL", "takeoff_run_available_ft", true}, {"TKOF_DIST_AVBL", "takeoff_distance_available_ft", true},
	{"ACLT_STOP_DIST_AVBL", "accelerate_stop_distance_available_ft", true}, {"LNDG_DIST_AVBL", "landing_distance_available_ft", true},
}

type bundle struct {
	Version       int      `json:"version"`
	EffectiveDate string   `json:"effective_date"`
	Source        string   `json:"source"`
	Airports      []record `json:"airports"`
}

func convertAPT(raw []byte) ([]byte, result, error) {
	status := result{APTCounts: &APTCounts{}}
	z, err := zip.NewReader(bytes.NewReader(raw), int64(len(raw)))
	if err != nil {
		return nil, status, fmt.Errorf("open APT ZIP: %w", err)
	}
	base, err := readTable(z, "APT_BASE.csv", airportFields, []string{"EFF_DATE", "SITE_NO", "SITE_TYPE_CODE", "ARPT_ID"})
	if err != nil {
		return nil, status, err
	}
	rwy, err := readTable(z, "APT_RWY.csv", runwayFields, []string{"EFF_DATE", "SITE_NO", "SITE_TYPE_CODE", "ARPT_ID", "RWY_ID"})
	if err != nil {
		return nil, status, err
	}
	ends, err := readTable(z, "APT_RWY_END.csv", endFields, []string{"EFF_DATE", "SITE_NO", "SITE_TYPE_CODE", "ARPT_ID", "RWY_ID", "RWY_END_ID"})
	if err != nil {
		return nil, status, err
	}
	if len(base.rows) == 0 || len(rwy.rows) == 0 || len(ends.rows) == 0 {
		return nil, status, fmt.Errorf("APT tables must not be empty")
	}
	b := bundle{Version: 1, Source: "FAA NASR APT CSV", Airports: []record{}}
	airports := make(map[[2]string]record)
	runways := make(map[[3]string]record)
	endIDs := make(map[[4]string]bool)
	for group, t := range []table{base, rwy, ends} {
		fields := [][]field{airportFields, runwayFields, endFields}[group]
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
			if d != b.EffectiveDate {
				return nil, status, fmt.Errorf("%s: mixed effective dates %s and %s", context, b.EffectiveDate, d)
			}
			key := [2]string{t.value(row, "SITE_NO"), t.value(row, "SITE_TYPE_CODE")}
			if key[0] == "" || key[1] == "" || t.value(row, "ARPT_ID") == "" {
				return nil, status, fmt.Errorf("%s: empty facility identifier", context)
			}
			rec, err := project(t, row, fields)
			if err != nil {
				return nil, status, fmt.Errorf("%s: %w", context, err)
			}
			if group == 0 {
				if airports[key] != nil {
					return nil, status, fmt.Errorf("%s: duplicate facility %v", context, key)
				}
				rec["runways"] = []record{}
				airports[key] = rec
				b.Airports = append(b.Airports, rec)
				continue
			}
			parent := airports[key]
			if parent == nil {
				return nil, status, fmt.Errorf("%s: orphan facility reference %v", context, key)
			}
			if parent["faa_id"] != t.value(row, "ARPT_ID") {
				return nil, status, fmt.Errorf("%s: FAA ID disagrees with parent facility", context)
			}
			rk := [3]string{key[0], key[1], t.value(row, "RWY_ID")}
			if rk[2] == "" {
				return nil, status, fmt.Errorf("%s: empty RWY_ID", context)
			}
			if group == 1 {
				if runways[rk] != nil {
					return nil, status, fmt.Errorf("%s: duplicate runway %v", context, rk)
				}
				rec["ends"] = []record{}
				runways[rk] = rec
				parent["runways"] = append(parent["runways"].([]record), rec)
				continue
			}
			ek := [4]string{rk[0], rk[1], rk[2], t.value(row, "RWY_END_ID")}
			if ek[3] == "" || endIDs[ek] {
				return nil, status, fmt.Errorf("%s: empty or duplicate runway end %v", context, ek)
			}
			endIDs[ek] = true
			runway := runways[rk]
			if runway == nil {
				return nil, status, fmt.Errorf("%s: orphan runway reference %v", context, rk)
			}
			runway["ends"] = append(runway["ends"].([]record), rec)
		}
	}
	sort.Slice(b.Airports, func(i, j int) bool {
		a, c := b.Airports[i], b.Airports[j]
		if a["site_number"] != c["site_number"] {
			return a["site_number"].(string) < c["site_number"].(string)
		}
		return a["facility_type"].(string) < c["facility_type"].(string)
	})
	sortIDs := func(records []record) {
		sort.Slice(records, func(i, j int) bool { return records[i]["id"].(string) < records[j]["id"].(string) })
	}
	for _, a := range b.Airports {
		r := a["runways"].([]record)
		sortIDs(r)
		for _, runway := range r {
			sortIDs(runway["ends"].([]record))
		}
	}
	status.EffectiveDate, status.Airports, status.Runways, status.Ends = b.EffectiveDate, len(b.Airports), len(runways), len(endIDs)
	data, err := json.Marshal(b)
	return data, status, err
}
