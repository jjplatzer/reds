package main

import (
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
