//go:build libtiff

package main

import (
	"crypto/sha256"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"time"

	"github.com/klauspost/compress/zstd"
)

const source = "https://prd-tnm.s3.amazonaws.com/StagedProducts/Elevation/1/TIFF/current/"
const maxFile = 100 << 20

func acquire(client *http.Client, dir string, t tile, keep bool) ([]int16, string, error) {
	name := "USGS_1_" + t.name + ".tif"
	path := filepath.Join(dir, name)
	if info, err := os.Stat(path); err == nil {
		if info.Size() > maxFile {
			return nil, "", fmt.Errorf("oversize %s", path)
		}
		return validate(path, path, t)
	} else if !os.IsNotExist(err) {
		return nil, "", err
	}
	resp, err := client.Get(source + t.name + "/" + name)
	if err != nil {
		return nil, "", err
	}
	defer resp.Body.Close()
	if resp.StatusCode != 200 || resp.ContentLength > maxFile {
		return nil, "", fmt.Errorf("%s: HTTP %s, size %d", name, resp.Status, resp.ContentLength)
	}
	if err = os.MkdirAll(dir, 0755); err != nil {
		return nil, "", err
	}
	f, err := os.CreateTemp(dir, ".download-*")
	if err != nil {
		return nil, "", err
	}
	defer os.Remove(f.Name())
	n, err := io.Copy(f, io.LimitReader(resp.Body, maxFile+1))
	if e := f.Close(); err == nil {
		err = e
	}
	if err != nil {
		return nil, "", err
	}
	if n == 0 || n > maxFile {
		return nil, "", fmt.Errorf("invalid size %d", n)
	}
	src, hash, err := validate(f.Name(), path, t)
	if err != nil {
		return nil, "", err
	}
	if !keep {
		return src, hash, nil
	}
	if err = os.Rename(f.Name(), path); err != nil {
		return nil, "", err
	}
	return src, hash, nil
}

func validate(input, path string, t tile) ([]int16, string, error) {
	hash, err := checksum(input)
	if err != nil {
		return nil, "", err
	}
	// Pin a source until explicitly refreshed; never overwrite a mismatched pin.
	hash += "  " + filepath.Base(path) + "\n"
	pin := path + ".sha256"
	if data, err := os.ReadFile(pin); err == nil {
		if string(data) != hash {
			return nil, "", fmt.Errorf("%s: checksum mismatch", path)
		}
	} else if !os.IsNotExist(err) {
		return nil, "", err
	}
	src, err := readDEM(input, t)
	if err != nil {
		return nil, "", err
	}
	if err = atomicWrite(pin, []byte(hash)); err != nil {
		return nil, "", err
	}
	return src, hash, nil
}

func checksum(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha256.New()
	if _, err = io.Copy(h, f); err != nil {
		return "", err
	}
	return fmt.Sprintf("%x", h.Sum(nil)), nil
}

func run() error {
	cache := flag.String("cache", "build/dem", "USGS source GeoTIFF directory")
	out := flag.String("out", "resources/terrain", "output directory")
	step := flag.Int("seconds", 3, "cell size in arc seconds (1, 3 or 6)")
	compare := flag.Bool("compare", false, "build and measure all three resolutions")
	conus := flag.Bool("conus", false, "resume a 3-arcsecond contiguous US build")
	verify := flag.Bool("verify", false, "verify the entire CONUS set offline")
	pack := flag.String("pack", "", "package verified CONUS tiles in directory (- for checksums only)")
	flag.Parse()
	if *pack != "" {
		if *compare || *conus || *verify || *step != 3 {
			return fmt.Errorf("use -pack alone with optional package names")
		}
		return packages(*out, *pack, flag.Args())
	}
	if *conus || *verify {
		if flag.NArg() != 0 || *compare || *step != 3 || (*verify && *conus) {
			return fmt.Errorf("choose either -conus or -verify without IDs or resolution overrides")
		}
		return country(*cache, *out, *verify)
	}
	if flag.NArg() == 0 || (*step != 1 && *step != 3 && *step != 6) {
		return fmt.Errorf("usage: dem2stars [-seconds 1|3|6] [-compare] n39w078 ...")
	}
	var tiles []tile
	for _, name := range flag.Args() {
		t, err := parseTile(name)
		if err != nil {
			return err
		}
		tiles = append(tiles, t)
	}
	enc, err := zstd.NewWriter(nil, zstd.WithEncoderConcurrency(1), zstd.WithEncoderCRC(true))
	if err != nil {
		return err
	}
	defer enc.Close()
	client := &http.Client{Timeout: 3 * time.Minute}
	steps := []int{*step}
	var stats [7]metrics
	if *compare {
		steps = []int{1, 3, 6}
	}
	for _, t := range tiles {
		src, hash, err := acquire(client, *cache, t, true)
		if err != nil {
			return err
		}
		fmt.Println(strings.TrimSpace(hash))
		for _, s := range steps {
			var m *metrics
			if *compare {
				m = &stats[s]
			}
			n, err := compile(*out, t, src, s, enc, m)
			if err != nil {
				return err
			}
			fmt.Printf("%s %d arcsec %d bytes\n", t.name, s, n)
		}
	}
	if *compare {
		for _, s := range steps {
			fmt.Printf("%d arcsec: %s\n", s, stats[s].String())
		}
	}
	return nil
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
