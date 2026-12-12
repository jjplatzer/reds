package main

import (
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"path/filepath"
	"strings"
	"sync/atomic"
	"testing"
	"time"
)

func TestEnrichmentAndIncompleteResponses(t *testing.T) {
	const wfs = `{"type":"FeatureCollection","numberMatched":1,"numberReturned":1,"features":[{"type":"Feature","properties":{"NOTAM_KEY":"6/1234-1-FDC-F"},"geometry":{"type":"MultiPolygon","coordinates":[[[[0,0],[4,0],[0,4],[0,0]],[[1,1],[2,1],[1,2],[1,1]]],[[[5,5],[6,5],[5,6],[5,5]]]]}}]}`
	const list = `[{"notam_id":"6/1234","type":"vip","state":"FL","facility":"ZMA","description":"replacement"}]`
	area := func(id, date string, pts [][2]int) string {
		var v strings.Builder
		for _, p := range pts {
			fmt.Fprintf(&v, "<Avx><geoLat>%dN</geoLat><geoLong>%dE</geoLong></Avx>", p[1], p[0])
		}
		return fmt.Sprintf("<TFRAreaGroup><aseTFRArea><AseUid><codeId>%s</codeId></AseUid><codeDistVerLower>HEI</codeDistVerLower><ScheduleGroup><dateEffective>%sT00:00:00</dateEffective><dateExpire>%sT01:00:00</dateExpire></ScheduleGroup></aseTFRArea><abdMergedArea>%s</abdMergedArea></TFRAreaGroup>", id, date, date, v.String())
	}
	xml := "<XNOTAM-Update><Group><Add><Not><NotUid><dateIndexYear>2026</dateIndexYear><noSeqNo>1234</noSeqNo></NotUid><TfrNot>" + area("B", "2026-12-10", [][2]int{{5, 5}, {6, 5}, {5, 6}}) + area("A", "2026-12-09", [][2]int{{0, 0}, {4, 0}, {0, 4}}) + "</TfrNot></Not></Add></Group></XNOTAM-Update>"
	var mode atomic.Value
	mode.Store("")
	var reused atomic.Bool
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		m := mode.Load().(string)
		switch r.URL.Path {
		case "/wfs":
			switch m {
			case "empty", "unconfirmed":
				fmt.Fprint(w, `{"type":"FeatureCollection","numberMatched":0,"features":[]}`)
			case "truncated":
				fmt.Fprint(w, strings.Replace(wfs, `"numberMatched":1`, `"numberMatched":2`, 1))
			default:
				fmt.Fprint(w, wfs)
			}
		case "/list":
			switch m {
			case "empty", "missing-id":
				fmt.Fprint(w, "[]")
			case "bad-list":
				fmt.Fprint(w, "null")
			default:
				fmt.Fprint(w, list)
			}
		case "/6_1234":
			switch m {
			case "cached":
				if r.Header.Get("If-None-Match") == `"rev1"` {
					reused.Store(true)
					w.WriteHeader(304)
					return
				}
			case "wrong-id":
				fmt.Fprint(w, strings.Replace(xml, "1234", "1235", 1))
				return
			case "malformed":
				fmt.Fprint(w, "<XNOTAM-Update>")
				return
			case "missing-area":
				fmt.Fprint(w, "<XNOTAM-Update><Group><Add><Not/></Add></Group></XNOTAM-Update>")
				return
			case "down":
				w.WriteHeader(502)
				return
			}
			w.Header().Set("ETag", `"rev1"`)
			fmt.Fprint(w, xml)
		default:
			w.WriteHeader(404)
		}
	}))
	defer srv.Close()
	m, err := newMirror(config{SourceURL: srv.URL + "/wfs", ListURL: srv.URL + "/list", DetailURL: srv.URL + "/%s", StatePath: filepath.Join(t.TempDir(), "state.json"), AllowEmpty: true, Interval: 5 * time.Minute})
	if err != nil {
		t.Fatal(err)
	}
	sync := func() error { return m.sync(context.Background()) }
	if err = sync(); err != nil {
		t.Fatal(err)
	}
	s := m.snapshot()
	if s.Details["6/1234"].Areas[0].Altitudes.LowerReference != "HEI" || s.Details["6/1234"].XML != xml || !strings.Contains(string(s.List), "replacement") {
		t.Fatal("lost original XML or list metadata")
	}
	var fc struct {
		Features []struct {
			Geometry   struct{ Coordinates [][][][]float64 }
			Properties struct {
				Parts    []activation `json:"TFR_PART_SCHEDULES"`
				ARTCC    string
				Category string `json:"TFR_CATEGORY"`
			}
		}
	}
	if err = json.Unmarshal(s.GeoJSON, &fc); err != nil {
		t.Fatal(err)
	}
	f := fc.Features[0]
	at := time.Date(2026, 12, 9, 0, 30, 0, 0, time.UTC)
	if len(f.Geometry.Coordinates[0]) != 2 || f.Properties.ARTCC != "ZMA" || f.Properties.Category != "VIP" || f.Properties.Parts[0].AreaIndices[0] != 1 || f.Properties.Parts[0].at(at) != "active" || f.Properties.Parts[1].at(at) != "inactive" {
		t.Fatal("incorrect geometry, metadata or part association")
	}
	mode.Store("cached")
	if err = sync(); err != nil || !reused.Load() {
		t.Fatal("conditional XML refresh", err)
	}
	good := m.snapshot().LastSuccess
	for _, fail := range []string{"unconfirmed", "missing-id", "bad-list", "truncated", "wrong-id", "malformed", "missing-area", "down"} {
		mode.Store(fail)
		if err = sync(); err == nil || m.snapshot().LastSuccess != good {
			t.Fatal("failed to retain observation for", fail, err)
		}
	}
	mode.Store("empty")
	if err = sync(); err != nil || m.snapshot().FeatureCount != 0 {
		t.Fatal("validated empty refresh", err)
	}
}
