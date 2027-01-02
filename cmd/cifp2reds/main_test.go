package main

import (
	"archive/zip"
	"bytes"
	"io"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/klauspost/compress/zstd"
)

func fixture(t *testing.T, name, data string, duplicate bool) []byte {
	t.Helper()
	var b bytes.Buffer
	z := zip.NewWriter(&b)
	for i := 0; i < 1+map[bool]int{true: 1}[duplicate]; i++ {
		w, e := z.Create(name)
		if e != nil {
			t.Fatal(e)
		}
		if _, e = w.Write([]byte(data)); e != nil {
			t.Fatal(e)
		}
	}
	if e := z.Close(); e != nil {
		t.Fatal(e)
	}
	return b.Bytes()
}
func payload() string {
	return "HDR04 EFFECTIVE 29 OCT 2026" + strings.Repeat(" ", 132-len("HDR04 EFFECTIVE 29 OCT 2026")) + "\r\nS" + strings.Repeat(" ", 131) + "\r\n"
}
func TestExtract(t *testing.T) {
	data, status, err := extract(fixture(t, "nested/FAACIFP18", payload(), false))
	if err != nil || string(data) != payload() || status.EffectiveDate != "2026-10-29" || status.Records != 1 {
		t.Fatalf("%+v %v", status, err)
	}
	for _, raw := range [][]byte{[]byte("broken"), fixture(t, "other", payload(), false), fixture(t, "FAACIFP18", payload(), true), fixture(t, "FAACIFP18", "Sshort\n", false), fixture(t, "FAACIFP18", strings.ReplaceAll(payload(), "29 OCT", "99 OCT"), false), fixture(t, "FAACIFP18", strings.Split(payload(), "\r\n")[0], false)} {
		if _, _, err := extract(raw); err == nil {
			t.Fatal("invalid archive accepted")
		}
	}
}
func TestDiscovery(t *testing.T) {
	page := []byte(`<table><tr><td><a href="CIFP_261029.zip">current</a></td><td>Oct 29, 2026</td><td>Nov 26, 2026</td></tr><tr><td><a href="CIFP_261126.zip">preview</a></td><td>Nov 26, 2026</td><td>Dec 24, 2026</td></tr></table>`)
	for _, tc := range []struct{ now, date string }{{"2026-11-15", "2026-10-29"}, {"2026-11-26", "2026-11-26"}, {"2026-12-24", ""}, {"2026-10-28", ""}} {
		now, _ := time.Parse("2006-01-02", tc.now)
		link, date, err := discover(page, "https://faa.example/", now)
		if tc.date == "" {
			if err == nil {
				t.Fatal("expired or future cycle accepted")
			}
			continue
		}
		if err != nil || date != tc.date || !strings.HasPrefix(link, "https://faa.example/CIFP_") {
			t.Fatal(link, date, err)
		}
	}
	now, _ := time.Parse("2006-01-02", "2026-11-15")
	bad := bytes.ReplaceAll(page, []byte("Oct 29, 2026"), []byte("Oct 28, 2026"))
	if _, _, err := discover(bad, "https://faa.example/", now); err == nil {
		t.Fatal("filename/date mismatch accepted")
	}
}
func TestRun(t *testing.T) {
	dir := t.TempDir()
	in := filepath.Join(dir, "input.zip")
	out := filepath.Join(dir, "cfp", "cifp.zst")
	gh := filepath.Join(dir, "outputs")
	if e := os.WriteFile(in, fixture(t, "FAACIFP18", payload(), false), 0600); e != nil {
		t.Fatal(e)
	}
	args := []string{"-in", in, "-out", out, "-github-output", gh}
	var stdout bytes.Buffer
	if e := run(args, &stdout, io.Discard); e != nil {
		t.Fatal(e)
	}
	if !strings.Contains(stdout.String(), `"changed":true`) {
		t.Fatal(stdout.String())
	}
	before, e := os.ReadFile(out)
	if e != nil {
		t.Fatal(e)
	}
	dec, e := zstd.NewReader(nil)
	if e != nil {
		t.Fatal(e)
	}
	defer dec.Close()
	plain, e := dec.DecodeAll(before, nil)
	if e != nil || string(plain) != payload() {
		t.Fatal("not lossless", e)
	}
	old := time.Unix(1000000000, 0)
	if e := os.Chtimes(out, old, old); e != nil {
		t.Fatal(e)
	}
	stdout.Reset()
	if e := run(args, &stdout, io.Discard); e != nil {
		t.Fatal(e)
	}
	stat, e := os.Stat(out)
	if e != nil || !stat.ModTime().Equal(old) || !strings.Contains(stdout.String(), `"changed":false`) {
		t.Fatal("unchanged file rewritten")
	}
	if e := os.WriteFile(in, []byte("broken"), 0600); e != nil {
		t.Fatal(e)
	}
	if e := run(args, io.Discard, io.Discard); e == nil {
		t.Fatal("broken input accepted")
	}
	after, _ := os.ReadFile(out)
	if !bytes.Equal(before, after) {
		t.Fatal("failure damaged output")
	}
	outputs, _ := os.ReadFile(gh)
	if !strings.Contains(string(outputs), "effective_date=2026-10-29\nrecord_count=1\n") {
		t.Fatal(string(outputs))
	}
	// Changes within one release must still be published.
	updated := strings.Replace(payload(), "\r\nS ", "\r\nSA", 1)
	if e := os.WriteFile(in, fixture(t, "FAACIFP18", updated, false), 0600); e != nil {
		t.Fatal(e)
	}
	stdout.Reset()
	if e := run(args, &stdout, io.Discard); e != nil {
		t.Fatal(e)
	}
	if !strings.Contains(stdout.String(), `"changed":true`) {
		t.Fatal("same-cycle correction ignored")
	}
}
