// reds2reds converts REDS' STARS bitmaps and CA zones into playback resources.
package main

import (
	"bytes"
	"errors"
	"flag"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"

	"github.com/klauspost/compress/zstd"
)

type outputFile struct {
	path        string
	data        []byte
	description string
}

func main() {
	if err := run(os.Args[1:], os.Stdout, os.Stderr); err != nil {
		if errors.Is(err, flag.ErrHelp) {
			return
		}
		fmt.Fprintln(os.Stderr, "reds2reds:", err)
		os.Exit(1)
	}
}

func run(args []string, stdout, stderr io.Writer) error {
	command := "all"
	if len(args) != 0 && !strings.HasPrefix(args[0], "-") {
		command, args = args[0], args[1:]
	}
	if command != "all" && command != "fonts" && command != "cursors" && command != "cazones" {
		return fmt.Errorf("unknown command %q; expected all, fonts, cursors or cazones", command)
	}
	fs := flag.NewFlagSet("reds2reds", flag.ContinueOnError)
	fs.SetOutput(stderr)
	in := fs.String("in", "../reds", "REDS repository root")
	out := fs.String("out", "resources", "output root; writes bmp/stars/, cur/ or geo/ beneath it")
	fs.Usage = func() {
		fmt.Fprintln(stderr, "Usage: reds2reds [all|fonts|cursors|cazones] [-in ../reds] [-out resources]")
		fs.PrintDefaults()
	}
	if err := fs.Parse(args); err != nil {
		return err
	}
	if fs.NArg() != 0 || *in == "" || *out == "" {
		return fmt.Errorf("expected nonempty -in and -out and no positional arguments after flags")
	}
	var files []outputFile
	if command == "cazones" {
		f, err := caZones(*in)
		if err != nil {
			return err
		}
		files = append(files, f)
	}
	if command == "all" || command == "fonts" {
		f, err := fontFiles(*in)
		if err != nil {
			return err
		}
		files = append(files, f...)
	}
	if command == "all" || command == "cursors" {
		f, err := cursorFiles(*in)
		if err != nil {
			return err
		}
		files = append(files, f...)
	}
	// Validate every requested asset before replacing any existing outputs.
	encoder, err := zstd.NewWriter(nil, zstd.WithEncoderLevel(zstd.SpeedBetterCompression), zstd.WithEncoderConcurrency(1))
	if err != nil {
		return err
	}
	defer encoder.Close()
	for _, f := range files {
		path := filepath.Join(*out, f.path)
		compressed := encoder.EncodeAll(f.data, nil)
		if err := writeAtomic(path, compressed); err != nil {
			return fmt.Errorf("write %s: %w", path, err)
		}
		fmt.Fprintf(stdout, "wrote %s: %s (%d bytes, %d compressed)\n", path, f.description, len(f.data), len(compressed))
	}
	return nil
}

func writeAtomic(path string, data []byte) error {
	if old, err := os.ReadFile(path); err == nil && bytes.Equal(old, data) {
		return nil
	}
	if err := os.MkdirAll(filepath.Dir(path), 0o755); err != nil {
		return err
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".reds2reds-*")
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
