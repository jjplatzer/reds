package main

import (
	"bytes"
	"encoding/json"
	"github.com/klauspost/compress/zstd"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

func atcFixtureTables() []fixtureTable {
	return []fixtureTable{{name: "ATC_BASE.csv", header: []string{"EFF_DATE", "FACILITY_ID", "FACILITY_NAME", "FACILITY_TYPE"}, rows: []map[string]string{
		{"EFF_DATE": "2026/10/29", "FACILITY_ID": "ZNY", "FACILITY_NAME": "NEW YORK", "FACILITY_TYPE": "ARTCC"},
		{"EFF_DATE": "2026/10/29", "FACILITY_ID": "N90", "FACILITY_NAME": "NEW YORK TRACON", "FACILITY_TYPE": "TRACON"},
		{"EFF_DATE": "2026/10/29", "FACILITY_ID": "00A", "FACILITY_NAME": "TEST TOWER", "FACILITY_TYPE": "ATCT"},
	}}}
}
func TestATCMenuSchema(t *testing.T) {
	tables := atcFixtureTables()
	data, _, err := convertATC(zipTables(t, tables))
	if err != nil {
		t.Fatal(err)
	}
	var b atcBundle
	if err := json.Unmarshal(data, &b); err != nil {
		t.Fatal(err)
	}
	if len(b.Facilities) != 3 || b.Facilities[0]["id"] != "00A" || b.Facilities[1]["name"] != "NEW YORK TRACON" || b.Facilities[2]["type"] != "ARTCC" {
		t.Fatal(b)
	}
	for _, r := range b.Facilities {
		if len(r) != 3 {
			t.Fatal("unexpected UI fields", r)
		}
	}
	tables[0].rows[0], tables[0].rows[2] = tables[0].rows[2], tables[0].rows[0]
	other, _, err := convertATC(zipTables(t, tables))
	if err != nil || !bytes.Equal(data, other) {
		t.Fatal("unstable output", err)
	}
}
func TestATCInvalidBase(t *testing.T) {
	for _, column := range []string{"FACILITY_ID", "FACILITY_NAME", "FACILITY_TYPE", "EFF_DATE"} {
		tables := atcFixtureTables()
		tables[0].rows[0][column] = ""
		if _, _, err := convertATC(zipTables(t, tables)); err == nil {
			t.Fatal("accepted empty", column)
		}
	}
	tables := atcFixtureTables()
	tables[0].rows = append(tables[0].rows, tables[0].rows[0])
	if _, _, err := convertATC(zipTables(t, tables)); err == nil {
		t.Fatal("accepted duplicate")
	}
}
func TestATCWorkflowRerun(t *testing.T) {
	dir := t.TempDir()
	in := filepath.Join(dir, "atc.zip")
	out := filepath.Join(dir, "meta", "atc.json.zst")
	gh := filepath.Join(dir, "outputs")
	tables := atcFixtureTables()
	if err := os.WriteFile(in, zipTables(t, tables), 0600); err != nil {
		t.Fatal(err)
	}
	args := []string{"-product", "atc", "-in", in, "-out", out, "-github-output", gh}
	var stdout bytes.Buffer
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	var first result
	if err := json.Unmarshal(stdout.Bytes(), &first); err != nil {
		t.Fatal(err)
	}
	if !first.Changed || first.Facilities != 3 || first.APTCounts != nil {
		t.Fatal(first)
	}
	before, err := os.ReadFile(out)
	if err != nil {
		t.Fatal(err)
	}
	decoder, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer decoder.Close()
	plain, err := decoder.DecodeAll(before, nil)
	if err != nil || !json.Valid(plain) {
		t.Fatalf("invalid compressed JSON: %v", err)
	}
	old := time.Unix(1000000000, 0)
	if err := os.Chtimes(out, old, old); err != nil {
		t.Fatal(err)
	}
	stdout.Reset()
	if err := run(args, &stdout, io.Discard); err != nil {
		t.Fatal(err)
	}
	var second result
	if err := json.Unmarshal(stdout.Bytes(), &second); err != nil {
		t.Fatal(err)
	}
	stat, err := os.Stat(out)
	if err != nil || second.Changed || !stat.ModTime().Equal(old) {
		t.Fatalf("unchanged file rewritten: %v", err)
	}
	outputs, err := os.ReadFile(gh)
	if err != nil || !strings.Contains(string(outputs), "facility_count=3\n") || strings.Contains(string(outputs), "airport_count") {
		t.Fatalf("wrong outputs: %s %v", outputs, err)
	}
	if err := os.WriteFile(in, []byte("broken"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := run(args, io.Discard, io.Discard); err == nil {
		t.Fatal("broken archive accepted")
	}
	after, err := os.ReadFile(out)
	if err != nil || !bytes.Equal(before, after) {
		t.Fatal("failed conversion overwrote output")
	}
	tables[0].rows[0]["FACILITY_NAME"] = "Corrected name"
	if err := os.WriteFile(in, zipTables(t, tables), 0600); err != nil {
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

func TestATCCurrentDiscovery(t *testing.T) {
	archive := zipTables(t, atcFixtureTables())
	previous := http.DefaultTransport
	date := "2026-10-29"
	missing := false
	http.DefaultTransport = testTransport(func(r *http.Request) (*http.Response, error) {
		w := httptest.NewRecorder()
		switch r.URL.Path {
		case "/air_traffic/flight_info/aeronav/aero_data/NASR_Subscription/":
			io.WriteString(w, `<h2>Preview</h2><a href="/2026-11-26">future</a><h2>Current</h2><a href="/`+date+`">current</a>`)
		case "/" + date + "/":
			io.WriteString(w, `<a href="/29_Oct_2026_APT_CSV.zip">APT</a><a href="/29_Oct_2026_ATC.zip">legacy</a>`)
			if !missing {
				io.WriteString(w, `<a href="/29_Oct_2026_ATC_CSV.zip">ATC</a>`)
			}
		case "/29_Oct_2026_ATC_CSV.zip":
			w.Write(archive)
		default:
			t.Errorf("unexpected request %s", r.URL.Path)
			w.WriteHeader(404)
		}
		return w.Result(), nil
	})
	t.Cleanup(func() { http.DefaultTransport = previous })
	out := filepath.Join(t.TempDir(), "atc.json.zst")
	args := []string{"-product", "atc", "-out", out, "-github-output", ""}
	if err := run(args, io.Discard, io.Discard); err != nil {
		t.Fatal(err)
	}
	before, _ := os.ReadFile(out)
	date = "2026-11-26"
	if err := run(args, io.Discard, io.Discard); err == nil || !strings.Contains(err.Error(), "CSV effective date") {
		t.Fatalf("wrong release accepted: %v", err)
	}
	missing = true
	if err := run(args, io.Discard, io.Discard); err == nil || !strings.Contains(err.Error(), "required link not found") {
		t.Fatalf("missing ATC link accepted: %v", err)
	}
	after, _ := os.ReadFile(out)
	if !bytes.Equal(before, after) {
		t.Fatal("failed discovery overwrote output")
	}
	if err := run([]string{"-product", "unknown"}, io.Discard, io.Discard); err == nil {
		t.Fatal("unknown product accepted")
	}
}
