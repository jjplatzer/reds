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
	const row = `<tr class="row"><td>Company</td><td>Country</td><td class="entry" headers="chap3_section_1__a__entry__3"><p class="p">A&#39;B  AIR</p></td><td class="entry" headers="chap3_section_1__a__entry__4"><p class="p">AAL</p></td></tr>`
	blank := strings.NewReplacer("AAL", "AAA", `<p class="p">A&#39;B  AIR</p>`, "").Replace(row)
	a, err := parseFAA([]byte(row+blank+"</html>"), 1)
	if err != nil || len(a.names) != 2 || a.names["AAL"] != "A'B AIR" || a.names["AAA"] != "" {
		t.Fatal(a, err)
	}
	for _, placeholder := range []string{"...", "--"} {
		names, err := parseFAA([]byte(strings.Replace(row, "AAL", placeholder, 1)+"</html>"), 1)
		if err != nil || !names.unassigned["A'B AIR"] {
			t.Fatal(names, err)
		}
	}
	for _, bad := range []string{row + row, strings.Replace(row, "AAL", "A1L", 1), strings.Replace(row, "<td>Country</td>", "", 1), strings.Replace(row, "entry__4", "entry__3", 1)} {
		if _, err := parseFAA([]byte(bad+"</html>"), 1); err == nil {
			t.Errorf("accepted %s", bad)
		}
	}
	if _, err := parseFAA([]byte(row), 1); err == nil {
		t.Error("accepted truncated page")
	}
}

func TestExport(t *testing.T) {
	a := assignments{names: map[string]string{"AAA": ""}}
	for c := 'Z'; c >= 'A'; c-- {
		a.names[string(c)+"AB"] = "TEST"
	}
	data, n, err := encode(a, assignments{})
	if err != nil || n != 1 || !bytes.HasPrefix(data, []byte("identifier,telephony\nAAA,ALPHA ALPHA ALPHA\nAAB,TEST\nBAB,TEST\n")) {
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
	delete(a.names, "ZAB")
	if _, _, err := encode(a, assignments{}); err == nil {
		t.Error("accepted missing letter")
	}
}

func TestSpecial(t *testing.T) {
	const row = `<tr class="row"><td class="entry" headers="chap3_section_4__entry__1"><p class="p">AIR SIX</p></td><td class="entry" headers="chap3_section_4__entry__2"><p class="p">ARSIX</p></td><td>Agency</td><td>Date</td></tr></html>`
	a, err := parseFAA([]byte(row), 4)
	if err != nil || a.names["ARSIX"] != "AIR SIX" {
		t.Fatal(a, err)
	}
	if _, err := parseFAA([]byte(strings.Replace(row, "ARSIX", "...", 1)), 4); err == nil {
		t.Error("accepted invalid special identifier")
	}
	if phonetic("TWA") != "TANGO WHISKY ALPHA" {
		t.Error("incorrect phonetic fallback")
	}
}
