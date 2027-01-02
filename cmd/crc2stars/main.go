// crc2stars extracts STARS and ERAM video maps or STARS adaptation.
package main

import (
	"bytes"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"sort"
	"strings"

	"github.com/klauspost/compress/zstd"
)

func main() {
	if err := run(os.Args[1:], os.Stdout, os.Stderr); err != nil {
		if errors.Is(err, flag.ErrHelp) {
			return
		}
		fmt.Fprintln(os.Stderr, "crc2stars:", err)
		os.Exit(1)
	}
}

func run(args []string, stdout, stderr io.Writer) error {
	if len(args) > 0 {
		switch args[0] {
		case "install":
			return installCommand(args[1:])
		case "update":
			if len(args) != 3 {
				return fmt.Errorf("usage: crc2stars update WORK RELEASE")
			}
			return update("resources", args[1], args[2], download)
		}
	}
	configDir, _ := os.UserConfigDir()
	defaultInput := ""
	if configDir != "" {
		defaultInput = filepath.Join(configDir, "CRC")
	}
	fs := flag.NewFlagSet("crc2stars", flag.ContinueOnError)
	fs.SetOutput(stderr)
	in := fs.String("in", defaultInput, "CRC root containing ARTCCs/ and VideoMaps/")
	product := fs.String("product", "videomaps", "export videomaps, eram or config")
	out := fs.String("out", "", "output directory (default resources/<product>)")
	tracons := fs.String("tracons", "", "optional comma-separated TRACON IDs (also accepted as positional arguments)")
	fs.Usage = func() {
		fmt.Fprintln(stderr, "Usage: crc2stars [flags] [N90 A90 ...]")
		fmt.Fprintln(stderr, "       crc2stars install [-cache DIR] MANIFEST DESTINATION")
		fmt.Fprintln(stderr, "       crc2stars update WORK RELEASE")
		fmt.Fprintln(stderr, "With -product eram, specify ARTCC IDs or omit them for all centers. Otherwise, without IDs, exports all installed facilities whose CRC type is Tracon or AtctTracon, plus MAF.")
		fmt.Fprintln(stderr, "Put flags before positional IDs. Other AtctRapcon facilities and standalone towers are excluded.")
		fs.PrintDefaults()
	}
	if err := fs.Parse(args); err != nil {
		return err
	}
	defaultOut := "resources/videomaps"
	switch *product {
	case "videomaps":
	case "eram":
		defaultOut = "resources/eram"
	case "config":
		defaultOut = "resources/config"
	default:
		return fmt.Errorf("unknown product %q: expected videomaps, eram or config", *product)
	}
	outSet := false
	fs.Visit(func(f *flag.Flag) {
		if f.Name == "out" {
			outSet = true
		}
	})
	if !outSet {
		*out = defaultOut
	}
	if *in == "" || *out == "" {
		return fmt.Errorf("-in and -out must not be empty")
	}
	requested, err := parseSelection(append([]string{*tracons}, fs.Args()...))
	if err != nil {
		return err
	}
	return convert(*in, *out, *product, requested, stdout)
}

func convert(in, out, product string, requested []string, stdout io.Writer) error {
	encoder, err := zstd.NewWriter(nil,
		zstd.WithEncoderLevel(zstd.SpeedBetterCompression),
		zstd.WithEncoderConcurrency(1))
	if err != nil {
		return err
	}
	defer encoder.Close()
	if product == "eram" {
		return exportERAM(in, out, requested, encoder, stdout)
	}
	catalog, err := readCatalog(in)
	if err != nil {
		return err
	}
	selected, err := selectTRACONs(catalog, requested)
	if err != nil {
		return err
	}
	if err := os.MkdirAll(out, 0o755); err != nil {
		return err
	}
	if product == "config" {
		return exportConfigs(in, out, selected, encoder, stdout)
	}
	total := 0
	for _, facility := range selected {
		data, count, err := encodeBundle(in, facility)
		if err != nil {
			return fmt.Errorf("%s (%s): %w", facility.ID, facility.ARTCC, err)
		}
		path := filepath.Join(out, facility.ID+".json.zst")
		if err := writeAtomic(path, encoder.EncodeAll(data, nil)); err != nil {
			return fmt.Errorf("write %s: %w", path, err)
		}
		total += count
		fmt.Fprintf(stdout, "wrote %s: %d video maps (%s)\n", path, count, facility.ARTCC)
	}
	fmt.Fprintf(stdout, "wrote %d TRACON bundles (%d video maps) under %s\n", len(selected), total, out)
	return nil
}

func parseSelection(args []string) ([]string, error) {
	seen := make(map[string]bool)
	var ids []string
	for _, arg := range args {
		for _, part := range strings.Split(arg, ",") {
			id := strings.ToUpper(strings.TrimSpace(part))
			if id == "" {
				continue
			}
			if !safeID(id) {
				return nil, fmt.Errorf("invalid TRACON ID %q; put flags before positional IDs", part)
			}
			if !seen[id] {
				ids = append(ids, id)
				seen[id] = true
			}
		}
	}
	sort.Strings(ids)
	return ids, nil
}

func selectTRACONs(catalog map[string]tracon, requested []string) ([]tracon, error) {
	if len(requested) == 0 {
		for id := range catalog {
			requested = append(requested, id)
		}
		sort.Strings(requested)
	}
	var selected []tracon
	var missing []string
	for _, id := range requested {
		if f, ok := catalog[id]; ok {
			selected = append(selected, f)
		} else {
			missing = append(missing, id)
		}
	}
	if len(missing) != 0 {
		return nil, fmt.Errorf("no TRACON or combined tower/TRACON with STARS configuration found for: %s", strings.Join(missing, ", "))
	}
	if len(selected) == 0 {
		return nil, fmt.Errorf("no TRACON or combined tower/TRACONs with STARS configuration found in CRC data")
	}
	return selected, nil
}

// A failed conversion never truncates a previously generated bundle. Each
// rename is atomic on the target macOS filesystem; the whole batch is not.
func writeAtomic(path string, data []byte) error {
	old, err := os.ReadFile(path)
	if err == nil && bytes.Equal(old, data) {
		return nil
	}
	if err != nil && !os.IsNotExist(err) {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".crc2stars-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	defer f.Close()
	if _, err := f.Write(data); err != nil {
		return err
	}
	if err := f.Chmod(0o644); err != nil {
		return err
	}
	if err := f.Close(); err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}
