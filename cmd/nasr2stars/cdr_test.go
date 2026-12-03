package main

import (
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

func cdrFixture() fixtureTable {
	return fixtureTable{name: "CDR.csv", header: []string{"RCode", "Orig", "Dest", "DepFix", "Route String", "DCNTR", "ACNTR", "TCNTRs", "CoordReq", "Play", "NavEqp", "Length"}, rows: []map[string]string{
		{"RCode": "ABECLTHV", "Orig": "KABE", "Dest": "KCLT", "DepFix": "ETX", "Route String": "KABE ETX RAV J64 KCLT", "DCNTR": "ZNY", "ACNTR": "ZTL", "TCNTRs": "ZNY ZTL", "CoordReq": "Y", "Play": "Test, \"play\"", "NavEqp": "3", "Length": "0"},
		{"RCode": "ABECLTGV", "Orig": "KABE", "Dest": "KCLT", "DepFix": "LRP", "Route String": "KABE LRP EMI KCLT", "DCNTR": "ZNY", "ACNTR": "ZTL", "CoordReq": "N", "NavEqp": "1"},
	}}
}
func cdrCSV(t *testing.T, table fixtureTable) []byte {
	t.Helper()
	var b bytes.Buffer
	w := csv.NewWriter(&b)
	if err := w.Write(table.header); err != nil {
		t.Fatal(err)
	}
	for _, row := range table.rows {
		var fields []string
		for _, k := range table.header {
			fields = append(fields, row[k])
		}
		if err := w.Write(fields); err != nil {
			t.Fatal(err)
		}
	}
	w.Flush()
	if err := w.Error(); err != nil {
		t.Fatal(err)
	}
	return b.Bytes()
}
func TestCDRValuesAndFormats(t *testing.T) {
	f := cdrFixture()
	raw := cdrCSV(t, f)
	data, status, err := convertCDR(raw, "2026-10-29")
	if err != nil {
		t.Fatal(err)
	}
	if status.Routes != 2 {
		t.Fatal(status)
	}
	var b cdrBundle
	if err := json.Unmarshal(data, &b); err != nil {
		t.Fatal(err)
	}
	a, c := b.Routes[0], b.Routes[1]
	if a["code"] != "ABECLTGV" || a["length_nm"] != nil || a["play"] != nil || a["coordination_required"] != false || len(a["traversed_artccs"].([]any)) != 0 || c["length_nm"] != float64(0) || c["navigation_equipment"] != float64(3) || c["coordination_required"] != true || c["play"] != "Test, \"play\"" {
		t.Fatal(b)
	}
	f.rows[0], f.rows[1] = f.rows[1], f.rows[0]
	for i, j := 0, len(f.header)-1; i < j; i, j = i+1, j-1 {
		f.header[i], f.header[j] = f.header[j], f.header[i]
	}
	zipped, _, err := convertCDR(zipTables(t, []fixtureTable{f}), "2026-10-29")
	if err != nil || !bytes.Equal(data, zipped) {
		t.Fatal("CSV/ZIP or ordering mismatch", err)
	}
}
func TestCDRInvalid(t *testing.T) {
	for _, tc := range []struct{ col, value string }{{"RCode", "short"}, {"Orig", ""}, {"Route String", ""}, {"CoordReq", "maybe"}, {"NavEqp", "4"}, {"NavEqp", "1.5"}, {"Length", "-1"}, {"Length", "1.5"}} {
		f := cdrFixture()
		f.rows[0][tc.col] = tc.value
		if _, _, err := convertCDR(cdrCSV(t, f), "2026-10-29"); err == nil {
			t.Fatal("accepted invalid", tc)
		}
	}
	f := cdrFixture()
	f.rows = append(f.rows, f.rows[0])
	if _, _, err := convertCDR(cdrCSV(t, f), "2026-10-29"); err == nil {
		t.Fatal("duplicate accepted")
	}
	f = cdrFixture()
	f.header = f.header[1:]
	if _, _, err := convertCDR(cdrCSV(t, f), "2026-10-29"); err == nil {
		t.Fatal("missing column accepted")
	}
	f = cdrFixture()
	f.rows = nil
	if _, _, err := convertCDR(cdrCSV(t, f), "2026-10-29"); err == nil {
		t.Fatal("empty accepted")
	}
	if _, _, err := convertCDR(cdrCSV(t, cdrFixture()), "2026-02-30"); err == nil {
		t.Fatal("bad date accepted")
	}
	if _, _, err := convertCDR([]byte("PKbroken"), "2026-10-29"); err == nil {
		t.Fatal("bad ZIP accepted")
	}
}
func TestCDRWorkflow(t *testing.T) {
	dir := t.TempDir()
	in := filepath.Join(dir, "CDR.csv")
	out := filepath.Join(dir, "cdr.json.zst")
	gh := filepath.Join(dir, "outputs")
	f := cdrFixture()
	if err := os.WriteFile(in, cdrCSV(t, f), 0600); err != nil {
		t.Fatal(err)
	}
	args := []string{"-product", "cdr", "-in", in, "-out", out, "-github-output", gh}
	if err := run(args, io.Discard, io.Discard); err == nil {
		t.Fatal("missing date accepted")
	}
	args = append(args, "-effective-date", "2026-10-29")
	var stdout bytes.Buffer
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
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
		t.Fatal("bad JSON", err)
	}
	old := time.Unix(1000000000, 0)
	if err := os.Chtimes(out, old, old); err != nil {
		t.Fatal(err)
	}
	stdout.Reset()
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	stat, err := os.Stat(out)
	if err != nil || !stat.ModTime().Equal(old) || !strings.Contains(stdout.String(), `"changed":false`) {
		t.Fatal("unchanged output rewritten")
	}
	outputs, err := os.ReadFile(gh)
	if err != nil || !strings.Contains(string(outputs), "route_count=2\n") {
		t.Fatal("missing step output", err)
	}
	f.rows[0]["CoordReq"] = "invalid"
	if err := os.WriteFile(in, cdrCSV(t, f), 0600); err != nil {
		t.Fatal(err)
	}
	if err := run(args, io.Discard, io.Discard); err == nil {
		t.Fatal("invalid input succeeded")
	}
	after, _ := os.ReadFile(out)
	if !bytes.Equal(before, after) {
		t.Fatal("failure damaged output")
	}
	f.rows[0]["CoordReq"] = "N"
	if err := os.WriteFile(in, cdrCSV(t, f), 0600); err != nil {
		t.Fatal(err)
	}
	stdout.Reset()
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(stdout.String(), `"changed":true`) {
		t.Fatal("same-cycle correction ignored")
	}
}
func TestCDRCurrentDiscovery(t *testing.T) {
	previous := http.DefaultTransport
	t.Cleanup(func() { http.DefaultTransport = previous })
	archive := zipTables(t, []fixtureTable{cdrFixture()})
	http.DefaultTransport = testTransport(func(r *http.Request) (*http.Response, error) {
		w := httptest.NewRecorder()
		switch r.URL.Path {
		case "/air_traffic/flight_info/aeronav/aero_data/NASR_Subscription/":
			io.WriteString(w, `<h2>Preview</h2><a href="/2026-11-26">future</a><h2>Current</h2><a href="/2026-10-29">current</a>`)
		case "/2026-10-29/":
			io.WriteString(w, `<a href="/29_Oct_2026_CDR_CSV.zip">CDR</a><a href="/29_Oct_2026_ATC_CSV.zip">ATC</a>`)
		case "/29_Oct_2026_CDR_CSV.zip":
			w.Write(archive)
		default:
			t.Errorf("unexpected request %s", r.URL.Path)
			w.WriteHeader(404)
		}
		return w.Result(), nil
	})
	var stdout bytes.Buffer
	if err := run([]string{"-product", "cdr", "-out", filepath.Join(t.TempDir(), "cdr.zst"), "-github-output", ""}, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	if !strings.Contains(stdout.String(), `"effective_date":"2026-10-29"`) {
		t.Fatal(stdout.String())
	}
}
