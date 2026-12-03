package main

import (
	"archive/zip"
	"bytes"
	"encoding/csv"
	"encoding/json"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/klauspost/compress/zstd"
)

type fixtureTable struct {
	name   string
	header []string
	rows   []map[string]string
}

func fixtureTables() []fixtureTable {
	var tables []fixtureTable
	for i, fields := range [][]field{airportFields, runwayFields, endFields} {
		h := []string{"EFF_DATE", "SITE_NO", "SITE_TYPE_CODE", "ARPT_ID"}
		if i > 0 {
			h = append(h, "RWY_ID")
		}
		for _, f := range fields {
			found := false
			for _, c := range h {
				if c == f.source {
					found = true
				}
			}
			if !found {
				h = append(h, f.source)
			}
		}
		tables = append(tables, fixtureTable{[]string{"APT_BASE.csv", "APT_RWY.csv", "APT_RWY_END.csv"}[i], h, nil})
	}
	row := func(kind, id string) map[string]string {
		return map[string]string{"EFF_DATE": "2026/10/29", "SITE_NO": "00103.", "SITE_TYPE_CODE": kind, "ARPT_ID": id}
	}
	a := row("A", "0J0")
	a["ARPT_NAME"] = "Test, \"Airport\""
	a["LAT_DECIMAL"] = "31.60172027"
	a["LONG_DECIMAL"] = "-85.23854472"
	a["ELEV"] = "0"
	a["MAG_VARN"] = "1"
	a["MAG_HEMIS"] = "W"
	h := row("H", "00H")
	h["ARPT_NAME"] = "Heliport"
	empty := row("A", "00Z")
	empty["SITE_NO"] = "00200."
	tables[0].rows = []map[string]string{empty, h, a}
	r := row("A", "0J0")
	r["RWY_ID"] = "09/27"
	r["RWY_LEN"] = "5000"
	r["RWY_WIDTH"] = "75"
	hr := row("H", "00H")
	hr["RWY_ID"] = "H1"
	tables[1].rows = []map[string]string{hr, r}
	e := row("A", "0J0")
	e["RWY_ID"] = "09/27"
	e["RWY_END_ID"] = "09"
	e["TRUE_ALIGNMENT"] = "0"
	e["LAT_DECIMAL"] = "31.6"
	e["LONG_DECIMAL"] = "-85.2"
	e["LAT_DISPLACED_THR_DECIMAL"] = "31.6001"
	e["LONG_DISPLACED_THR_DECIMAL"] = "-85.2001"
	e["DISPLACED_THR_LEN"] = "300"
	e["VISUAL_GLIDE_PATH_ANGLE"] = "3.25"
	e["TKOF_DIST_AVBL"] = "5200"
	e["LNDG_DIST_AVBL"] = "4700"
	e2 := row("A", "0J0")
	e2["RWY_ID"] = "09/27"
	e2["RWY_END_ID"] = "27"
	he := row("H", "00H")
	he["RWY_ID"] = "H1"
	he["RWY_END_ID"] = "H1"
	tables[2].rows = []map[string]string{he, e2, e}
	return tables
}

func zipTables(t *testing.T, tables []fixtureTable) []byte {
	t.Helper()
	var b bytes.Buffer
	z := zip.NewWriter(&b)
	for _, table := range tables {
		w, err := z.Create("nested/" + table.name)
		if err != nil {
			t.Fatal(err)
		}
		if _, err := w.Write([]byte{0xef, 0xbb, 0xbf}); err != nil {
			t.Fatal(err)
		}
		c := csv.NewWriter(w)
		c.UseCRLF = true
		if err := c.Write(table.header); err != nil {
			t.Fatal(err)
		}
		for _, r := range table.rows {
			var values []string
			for _, col := range table.header {
				values = append(values, r[col])
			}
			if err := c.Write(values); err != nil {
				t.Fatal(err)
			}
		}
		c.Flush()
		if err := c.Error(); err != nil {
			t.Fatal(err)
		}
	}
	if err := z.Close(); err != nil {
		t.Fatal(err)
	}
	return b.Bytes()
}

func TestAPTJoinsAndValues(t *testing.T) {
	tables := fixtureTables()
	data, status, err := convertAPT(zipTables(t, tables))
	if err != nil {
		t.Fatal(err)
	}
	if status.EffectiveDate != "2026-10-29" || status.Airports != 3 || status.Runways != 2 || status.Ends != 3 {
		t.Fatalf("wrong counts: %+v", status)
	}
	var b bundle
	if err := json.Unmarshal(data, &b); err != nil {
		t.Fatal(err)
	}
	a := b.Airports[0]
	if b.Version != 1 || a["site_number"] != "00103." || a["faa_id"] != "0J0" || a["icao_id"] != nil || a["elevation_ft_msl"] != float64(0) || a["latitude_deg"] != 31.60172027 || a["name"] != "Test, \"Airport\"" {
		t.Fatalf("incorrect airport: %v", a)
	}
	r := a["runways"].([]any)[0].(map[string]any)
	if r["id"] != "09/27" || r["length_ft"] != float64(5000) {
		t.Fatal(r)
	}
	e := r["ends"].([]any)[0].(map[string]any)
	if e["id"] != "09" || e["true_heading_deg"] != float64(0) || e["latitude_deg"] != 31.6 || e["displaced_threshold_latitude_deg"] != 31.6001 || e["visual_glide_path_angle_deg"] != 3.25 || e["landing_distance_available_ft"] != float64(4700) {
		t.Fatal(e)
	}
	if b.Airports[1]["facility_type"] != "H" || b.Airports[1]["runways"].([]any)[0].(map[string]any)["id"] != "H1" {
		t.Fatal("facility type lost from join key")
	}
	if len(b.Airports[2]["runways"].([]any)) != 0 {
		t.Fatal("missing empty runways array")
	}
	// Row, column, and ZIP member order must not affect the emitted bytes.
	for i := range tables {
		for j, k := 0, len(tables[i].rows)-1; j < k; j, k = j+1, k-1 {
			tables[i].rows[j], tables[i].rows[k] = tables[i].rows[k], tables[i].rows[j]
		}
		for j, k := 0, len(tables[i].header)-1; j < k; j, k = j+1, k-1 {
			tables[i].header[j], tables[i].header[k] = tables[i].header[k], tables[i].header[j]
		}
	}
	tables[0], tables[2] = tables[2], tables[0]
	other, _, err := convertAPT(zipTables(t, tables))
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(data, other) {
		t.Fatal("export depends on input ordering")
	}
}

func TestInvalidTables(t *testing.T) {
	for _, tc := range []struct {
		name, want string
		mutate     func([]fixtureTable) []fixtureTable
	}{
		{"missing table", "missing table", func(s []fixtureTable) []fixtureTable { return s[:2] }},
		{"missing column", "missing column", func(s []fixtureTable) []fixtureTable { s[0].header = s[0].header[1:]; return s }},
		{"duplicate column", "duplicate column", func(s []fixtureTable) []fixtureTable { s[0].header = append(s[0].header, s[0].header[0]); return s }},
		{"duplicate table", "duplicate table", func(s []fixtureTable) []fixtureTable { return append(s, s[0]) }},
		{"duplicate facility", "duplicate facility", func(s []fixtureTable) []fixtureTable { s[0].rows = append(s[0].rows, s[0].rows[0]); return s }},
		{"duplicate runway", "duplicate runway", func(s []fixtureTable) []fixtureTable { s[1].rows = append(s[1].rows, s[1].rows[0]); return s }},
		{"duplicate end", "duplicate runway end", func(s []fixtureTable) []fixtureTable { s[2].rows = append(s[2].rows, s[2].rows[0]); return s }},
		{"orphan facility", "orphan facility", func(s []fixtureTable) []fixtureTable { s[1].rows[0]["SITE_NO"] = "missing"; return s }},
		{"orphan runway", "orphan runway", func(s []fixtureTable) []fixtureTable { s[2].rows[0]["RWY_ID"] = "missing"; return s }},
		{"FAA ID mismatch", "FAA ID disagrees", func(s []fixtureTable) []fixtureTable { s[2].rows[0]["ARPT_ID"] = "wrong"; return s }},
		{"mixed dates", "mixed effective dates", func(s []fixtureTable) []fixtureTable { s[2].rows[0]["EFF_DATE"] = "2026/11/26"; return s }},
		{"invalid date", "invalid EFF_DATE", func(s []fixtureTable) []fixtureTable { s[0].rows[0]["EFF_DATE"] = "2026/02/30"; return s }},
		{"invalid number", "invalid number", func(s []fixtureTable) []fixtureTable { s[1].rows[0]["RWY_LEN"] = "unknown"; return s }},
		{"nonfinite", "invalid number", func(s []fixtureTable) []fixtureTable { s[1].rows[0]["RWY_LEN"] = "NaN"; return s }},
		{"invalid latitude", "latitude outside", func(s []fixtureTable) []fixtureTable { s[2].rows[0]["LAT_DECIMAL"] = "91"; return s }},
		{"empty table", "must not be empty", func(s []fixtureTable) []fixtureTable { s[2].rows = nil; return s }},
	} {
		t.Run(tc.name, func(t *testing.T) {
			_, _, err := convertAPT(zipTables(t, tc.mutate(fixtureTables())))
			if err == nil || !strings.Contains(err.Error(), tc.want) {
				t.Fatalf("want %q got %v", tc.want, err)
			}
		})
	}
	if _, _, err := convertAPT([]byte("not a ZIP")); err == nil {
		t.Fatal("invalid ZIP accepted")
	}
}

func TestWorkflowRerun(t *testing.T) {
	dir := t.TempDir()
	in := filepath.Join(dir, "apt.zip")
	out := filepath.Join(dir, "geo", "apt.json.zst")
	gh := filepath.Join(dir, "github_output")
	if err := os.WriteFile(in, zipTables(t, fixtureTables()), 0o644); err != nil {
		t.Fatal(err)
	}
	args := []string{"-in", in, "-out", out, "-github-output", gh}
	var stdout bytes.Buffer
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	var first result
	if err := json.Unmarshal(stdout.Bytes(), &first); err != nil {
		t.Fatal(err)
	}
	if !first.Changed || first.EffectiveDate != "2026-10-29" {
		t.Fatal(first)
	}
	before, err := os.ReadFile(out)
	if err != nil {
		t.Fatal(err)
	}
	z, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer z.Close()
	plain, err := z.DecodeAll(before, nil)
	if err != nil || !json.Valid(plain) {
		t.Fatalf("bad compressed JSON: %v", err)
	}
	oldTime := time.Unix(1000000000, 0)
	if err := os.Chtimes(out, oldTime, oldTime); err != nil {
		t.Fatal(err)
	}
	stdout.Reset()
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	var second result
	json.Unmarshal(stdout.Bytes(), &second)
	if second.Changed {
		t.Fatal("unchanged input reported as changed")
	}
	stat, err := os.Stat(out)
	if err != nil || !stat.ModTime().Equal(oldTime) {
		t.Fatalf("unchanged file rewritten: %v", err)
	}
	outputs, err := os.ReadFile(gh)
	if err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(string(outputs), "changed=true\neffective_date=2026-10-29") || !strings.Contains(string(outputs), "changed=false\neffective_date=2026-10-29") {
		t.Fatal(string(outputs))
	}
	if err := os.WriteFile(in, []byte("broken"), 0o644); err != nil {
		t.Fatal(err)
	}
	if err := run(args, io.Discard, io.Discard); err == nil {
		t.Fatal("invalid input succeeded")
	}
	after, _ := os.ReadFile(out)
	if !bytes.Equal(before, after) {
		t.Fatal("failed conversion damaged existing output")
	}
	// Same-cycle source corrections must be noticed, too.
	tables := fixtureTables()
	tables[0].rows[0]["ARPT_NAME"] = "Corrected name"
	if err := os.WriteFile(in, zipTables(t, tables), 0o644); err != nil {
		t.Fatal(err)
	}
	stdout.Reset()
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	var corrected result
	json.Unmarshal(stdout.Bytes(), &corrected)
	if !corrected.Changed {
		t.Fatal("same-cycle correction ignored")
	}
}

type testTransport func(*http.Request) (*http.Response, error)

func (f testTransport) RoundTrip(r *http.Request) (*http.Response, error) { return f(r) }

func TestCurrentDiscoveryAndDownload(t *testing.T) {
	archive := zipTables(t, fixtureTables())
	flakyRequests, failedRequests := 0, 0
	handler := http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.URL.Path {
		case "/index/":
			io.WriteString(w, `<h2>Preview</h2><a href="/2026-11-26">future</a><h2>Current</h2><a href="../2026-10-29">current</a><h2>Archives</h2><a href="/2026-10-01">old</a>`)
		case "/2026-10-29/":
			io.WriteString(w, `<a href="/29_Oct_2026_APT.zip">legacy</a><a href="/29_Oct_2026_APT_CSV.zip?x=1&amp;y=2">APT</a>`)
		case "/29_Oct_2026_APT_CSV.zip":
			w.Write(archive)
		case "/flaky":
			flakyRequests++
			if flakyRequests == 1 {
				http.Error(w, "temporary", http.StatusServiceUnavailable)
			} else {
				w.Write(archive)
			}
		case "/unavailable":
			failedRequests++
			http.Error(w, "temporary", http.StatusServiceUnavailable)
		default:
			http.Error(w, "missing", http.StatusNotFound)
		}
	})
	// Exercise HTTP behavior without requiring network access or a bound port.
	previous := http.DefaultTransport
	http.DefaultTransport = testTransport(func(r *http.Request) (*http.Response, error) {
		w := httptest.NewRecorder()
		handler.ServeHTTP(w, r)
		return w.Result(), nil
	})
	t.Cleanup(func() { http.DefaultTransport = previous })
	const origin = "https://faa.example"
	client := &http.Client{Timeout: time.Second}
	address, date, err := discoverCurrent(client, origin+"/index/", "apt")
	if err != nil || date != "2026-10-29" || address != origin+"/29_Oct_2026_APT_CSV.zip?x=1&y=2" {
		t.Fatalf("bad discovery: %s %s %v", address, date, err)
	}
	var stdout bytes.Buffer
	if err := run([]string{"-in", address, "-out", filepath.Join(t.TempDir(), "apt.json.zst"), "-github-output", ""}, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	if _, err := fetch(client, origin+"/missing", 10); err == nil {
		t.Fatal("HTTP error accepted")
	}
	if _, _, err := discoverCurrent(client, origin+"/2026-10-29/", "apt"); err == nil {
		t.Fatal("missing Current section accepted")
	}
	if _, err := readLimited(strings.NewReader("12345"), 4); err == nil {
		t.Fatal("size limit ignored")
	}
	if data, err := fetch(client, origin+"/flaky", maxArchiveBytes); err != nil || !bytes.Equal(data, archive) || flakyRequests != 2 {
		t.Fatalf("transient failure was not retried: attempts=%d err=%v", flakyRequests, err)
	}
	if _, err := fetch(client, origin+"/unavailable", maxArchiveBytes); err == nil || failedRequests != 3 {
		t.Fatalf("persistent failure must stop after 3 attempts: attempts=%d err=%v", failedRequests, err)
	}
}
