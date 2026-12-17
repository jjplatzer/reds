package main

import (
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"testing"
)

func TestMeasuredBoard(t *testing.T) {
	var l Layout
	if err := asset.ReadJSON("../../assets/layout/stars.json", &l); err != nil {
		t.Fatal(err)
	}
	if err := validate(l); err != nil {
		t.Fatal(err)
	}
	if len(l.Keys) != 84 {
		t.Fatal(len(l.Keys))
	}
	n := 0
	labels := map[string]string{}
	ids := map[string]bool{}
	for _, k := range l.Keys {
		labels[k.ID] = label(k)
		for _, g := range k.Legends {
			ids[g.ID] = true
			n++
		}
	}
	if n != 265 || len(ids) != 49 || labels["MULTI_FUNC"] != "MULTI\nFUNC" || labels["NUM_1"] != "1↖" {
		t.Fatal(n, len(ids), labels)
	}
}
