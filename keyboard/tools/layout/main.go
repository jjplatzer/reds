// Command layout builds the centered keyboard from the atlas and board definition.
package main

import (
	"fmt"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
	"os"
)

type Legend struct {
	ID        string     `json:"id"`
	InkCenter [2]float64 `json:"inkCenter"`
	InkSize   [2]float64 `json:"inkSize"`
	Color     string     `json:"color"`
}
type Mark struct {
	ID     string     `json:"id"`
	Height float64    `json:"height"`
	Offset [2]float64 `json:"offset"`
}
type Key struct {
	Ink         string     `json:"ink,omitempty"`
	Lines       [][]string `json:"lines,omitempty"`
	Composition []Mark     `json:"composition,omitempty"`
	ID          string     `json:"id"`
	Position    [2]float64 `json:"position"`
	Size        [2]float64 `json:"size"`
	Material    string     `json:"material"`
	Legends     []Legend   `json:"legends"`
}
type Layout struct {
	Version   int    `json:"version"`
	Name      string `json:"name"`
	Units     string `json:"units"`
	Enclosure struct {
		Size [2]float64 `json:"size"`
	} `json:"enclosure"`
	Rotary struct {
		Position [2]float64 `json:"position"`
		Size     [2]float64 `json:"size"`
	} `json:"rotary"`
	Keys []Key `json:"keys"`
}

func main() {
	if len(os.Args) != 1 {
		fmt.Fprintln(os.Stderr, "usage: layout")
		os.Exit(1)
	}
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
func run() error {
	const dir = "../generated/fonts/"
	var l Layout
	var a asset.Atlas
	if err := asset.ReadJSON("../assets/layout/stars.json", &l); err != nil {
		return err
	}
	if err := asset.ReadJSON(dir+"gorton.json", &a); err != nil {
		return err
	}
	if err := build(&l, a); err != nil {
		return err
	}
	for i := range l.Keys {
		k := &l.Keys[i]
		k.Ink, k.Lines, k.Composition = "", nil, nil
	}
	return asset.WriteJSON(dir+"stars.json", l)
}
func build(l *Layout, a asset.Atlas) error {
	for i := range l.Keys {
		k := &l.Keys[i]
		if err := centerCrown(k, a); err != nil {
			return fmt.Errorf("%s: %w", k.ID, err)
		}
	}
	return validate(*l)
}
