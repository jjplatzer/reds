package main

import (
	"bytes"
	"os"
	"path/filepath"
	"strings"
	"testing"

	"github.com/klauspost/compress/zstd"
)

func TestTable(t *testing.T) {
	const row = `<tr class="row"><td class="entry" headers="chap3_section_3__a__entry__1"><p class="p">AAL</p></td><td>Company</td><td>Country</td><td class="entry" headers="chap3_section_3__a__entry__4"><p class="p">A&#39;B  AIR</p></td></tr>`
	blank := strings.NewReplacer("AAL", "AAA", `<p class="p">A&#39;B  AIR</p>`, "").Replace(row)
	a, err := parseFAA([]byte(row + blank + "</html>"))
	if err != nil || len(a) != 2 || a["AAL"] != "A'B AIR" || a["AAA"] != "" {
		t.Fatal(a, err)
	}
	for _, bad := range []string{row + row, strings.Replace(row, "AAL", "A1L", 1), strings.Replace(row, "<td>Country</td>", "", 1), strings.Replace(row, "entry__4", "entry__3", 1)} {
		if _, err := parseFAA([]byte(bad + "</html>")); err == nil {
			t.Errorf("accepted %s", bad)
		}
	}
	if _, err := parseFAA([]byte(row)); err == nil {
		t.Error("accepted truncated page")
	}
}

func TestExport(t *testing.T) {
	a := assignments{"AAA": ""}
	for c := 'Z'; c >= 'A'; c-- {
		a[string(c)+"AB"] = "TEST"
	}
	data, n, err := encode(a)
	if err != nil || n != 26 || !bytes.HasPrefix(data, []byte("icao,telephony\nAAB,TEST\nBAB,TEST\n")) {
		t.Fatal(n, err, string(data))
	}
	path := filepath.Join(t.TempDir(), "callsigns.csv.zst")
	if err := save(path, data); err != nil {
		t.Fatal(err)
	}
	compressed, err := os.ReadFile(path)
	if err != nil {
		t.Fatal(err)
	}
	decoder, err := zstd.NewReader(nil)
	if err != nil {
		t.Fatal(err)
	}
	defer decoder.Close()
	got, err := decoder.DecodeAll(compressed, nil)
	if err != nil || !bytes.Equal(got, data) {
		t.Fatal("round trip failed", err)
	}
	delete(a, "ZAB")
	if _, _, err := encode(a); err == nil {
		t.Error("accepted missing letter")
	}
}
