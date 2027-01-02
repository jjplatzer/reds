package main

import (
	"strings"
	"testing"
)

func TestCompare(t *testing.T) {
	const all = "P X\nR Y\nF Z\nL 0 0 0 0 1 1 0x1p+0 1 1 1\n"
	if err := compare(strings.NewReader(all), strings.NewReader(all)); err != nil {
		t.Fatal(err)
	}
	for _, s := range []string{all + "R extra\n", all + "P extra\n", all[:len(all)-2], strings.Replace(all, "0x1", "0x2", 1), ""} {
		for _, pair := range [][2]string{{s, all}, {all, s}} {
			if compare(strings.NewReader(pair[0]), strings.NewReader(pair[1])) == nil {
				t.Fatal("missed difference")
			}
		}
	}
}
