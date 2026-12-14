package main

import (
	"net/http"
	"os"
	"strings"
	"testing"
)

func TestBootstrapSequence(t *testing.T) {
	next := bootstrapRandom()
	for _, want := range []float64{0.9248652516259452, 0.9486057779931771, 0.8924333440485793, 0.08355067683068362} {
		if got := next(); got != want {
			t.Fatalf("got %g want %g", got, want)
		}
	}
}

func TestGenerations(t *testing.T) {
	at := func(n int64) report {
		ts := int64(1795449600e6) + n*1e6
		return report{number: "1", address: "abc", stamp: ts, receipt: ts, position: true}
	}
	replace := at(1)
	replace.lon = 2
	drop := at(2)
	drop.status = "drop"
	change := at(5)
	change.address = "def"
	groups := reconstruct([]report{at(1), replace, drop, at(2), at(4), change})
	if len(groups) != 3 || len(groups[0]) != 1 || groups[0][0].lon != 2 || groups[1][0].stamp != at(4).stamp {
		t.Fatal(groups)
	}
	if got := address("abc", "abc"); got != "000abc" {
		t.Fatal(got)
	}
	if address("abc", "def") != "invalid" || address("ffffff", "ffffff") != "invalid" {
		t.Fatal("invalid address accepted")
	}
}

func TestMalformed(t *testing.T) {
	for _, s := range []string{"{", `{"facility":"XXX"}`, `{"facility":"N90","encoding":"base64","body":"!"}`} {
		var rows []report
		if readReports(strings.NewReader(s), &rows) == nil {
			t.Fatal(s)
		}
	}
	if summary(strings.NewReader("incomplete")) == nil {
		t.Fatal("accepted truncated scorer output")
	}
}

func TestBlockBoundaries(t *testing.T) {
	const start = 1795449800_000000
	var rows []report
	for i := range 5 {
		ts := start + int64(i)*5e6
		rows = append(rows, report{number: "42", address: "000001", stamp: ts, receipt: ts, position: true})
	}
	var out strings.Builder
	if err := blocks(rows, false, &out); err != nil || out.Len() == 0 {
		t.Fatal(err)
	}
	for _, status := range []string{"drop", "pseudo", "coast"} {
		rows[2].status = status
		out.Reset()
		if err := blocks(rows, false, &out); err != nil || out.Len() != 0 {
			t.Fatalf("crossed %s", status)
		}
	}
	rows[2].status = ""
	rows[2].address = "000002"
	if err := blocks(rows, false, &out); err != nil || out.Len() != 0 {
		t.Fatal("crossed identity change")
	}
}

func TestPooledAircraft(t *testing.T) {
	var m metrics
	for _, id := range []string{"a", "b", "a"} {
		m.add(id, true, []float64{1, 1, 1, 1, 1, 1}, 2)
	}
	if len(m.pairs) != 2 || m.pairs[0].n != 2 {
		t.Fatal(m.pairs)
	}
}
func TestObservedDoesNotBridgeDrop(t *testing.T) {
	observed = [][]report{}
	defer func() { observed = nil }()
	var rows []report
	for i, s := range []string{"", "drop", "", ""} {
		t := start + int64(i)*15e6
		rows = append(rows, report{status: s, stamp: t, receipt: t, position: true, address: "123456", number: "1"})
	}
	generations(rows, true)
	if len(observed) != 1 || observed[0][0].stamp != start+30e6 {
		t.Fatal(observed)
	}
}

func TestRegistration(t *testing.T) {
	var r registration
	for _, u := range []float64{-120, 70, 100} {
		r.add(4-u*.25, 5, u, 0, 10)
	}
	if r.lag() != -.25 {
		t.Fatal(r)
	}
}

type ignoredRange struct{}

func (ignoredRange) RoundTrip(r *http.Request) (*http.Response, error) {
	return &http.Response{StatusCode: 200, Status: "200 OK", Body: http.NoBody}, nil
}

func TestRefuseWholeArchive(t *testing.T) {
	path := t.TempDir() + "/trace"
	client := &http.Client{Transport: ignoredRange{}}
	err := fetch(client, []part{{Size: 2000, URL: "https://github.com/adsblol/test"}}, traceEntry{Offset: 10, Size: 20}, path)
	if err == nil || !strings.Contains(err.Error(), "bad range") {
		t.Fatal(err)
	}
	if _, err = os.Stat(path); !os.IsNotExist(err) {
		t.Fatal("published partial file")
	}
}
