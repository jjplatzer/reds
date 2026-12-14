// Command run builds isolated readers against the same historical FAA input.
package main

import (
	"bufio"
	"bytes"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
	"strconv"
	"strings"
	"time"
)

const base = "d4435cedf1c8da4717ec4ecdbc96e6059f72d7df"
const source = "cmd/cifp2stars"

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func command(out io.Writer, name string, args ...string) error {
	c := exec.Command(name, args...)
	c.Stdout = out
	c.Stderr = os.Stderr
	if err := c.Run(); err != nil {
		return fmt.Errorf("%s: %w", name, err)
	}
	return nil
}

func capture(path, name string, args ...string) error {
	if err := os.MkdirAll(filepath.Dir(path), 0755); err != nil {
		return err
	}
	f, err := os.Create(path)
	if err != nil {
		return err
	}
	err = command(f, name, args...)
	if e := f.Close(); err == nil {
		err = e
	}
	return err
}

func run() error {
	dir, err := os.MkdirTemp("", "reds-cifp-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	for _, file := range []string{"aviation/cifp.cpp", "aviation/cifp.h", "aviation/finals.cpp", "aviation/finals.h", "util/resources.h", "resources/cfp/cifp.zst"} {
		if err = capture(filepath.Join(dir, file), "git", "show", base+":"+file); err != nil {
			return err
		}
	}
	compiler := filepath.Join(dir, source)
	if err = os.MkdirAll(compiler, 0755); err != nil {
		return err
	}
	files, err := os.ReadDir(source)
	if err != nil {
		return err
	}
	for _, f := range files {
		name := f.Name()
		if !strings.HasSuffix(name, ".ml") && name != "dune" && name != "dune-project" && name != "generate.sh" {
			continue
		}
		data, err := os.ReadFile(filepath.Join(source, name))
		if err != nil {
			return err
		}
		if err = os.WriteFile(filepath.Join(compiler, name), data, 0700); err != nil {
			return err
		}
	}
	generate := filepath.Join(compiler, "generate.sh")
	if err = command(os.Stdout, generate); err != nil {
		return err
	}
	for _, name := range []string{"cifp.zst", "navigation.zst"} {
		info, err := os.Stat(filepath.Join(dir, "resources/cfp", name))
		if err != nil {
			return err
		}
		fmt.Println(name, info.Size(), "bytes")
	}
	readers := []string{"legacy", "compiled"}
	for _, name := range readers {
		build := filepath.Join(dir, name)
		if err = command(os.Stdout, "cmake", "-S", source+"/benchmark", "-B", build, "-DCMAKE_BUILD_TYPE=Release", "-Dstage="+dir, "-Dlegacy="+strconv.FormatBool(name == "legacy"), "-DCMAKE_EXPORT_COMPILE_COMMANDS=ON"); err != nil {
			return err
		}
		if err = command(os.Stdout, "cmake", "--build", build, "--parallel", "2"); err != nil {
			return err
		}
		if err = capture(filepath.Join(build, "reader.txt"), filepath.Join(build, "reader"), "dump"); err != nil {
			return err
		}
	}
	a, err := os.Open(filepath.Join(dir, "legacy/reader.txt"))
	if err != nil {
		return err
	}
	defer a.Close()
	b, err := os.Open(filepath.Join(dir, "compiled/reader.txt"))
	if err != nil {
		return err
	}
	defer b.Close()
	if err = compare(a, b); err != nil {
		return err
	}
	fmt.Println("Reader, load ms, peak MiB, post-load MiB, retained MiB")
	for _, name := range readers {
		var samples [4][]float64
		for i := 0; i < 12; i++ {
			var out bytes.Buffer
			if err = command(&out, filepath.Join(dir, name, "reader")); err != nil {
				return err
			}
			for j := range samples {
				var v float64
				if _, err = fmt.Fscan(&out, &v); err != nil {
					return err
				}
				if i > 0 {
					samples[j] = append(samples[j], v)
				}
			}
		}
		fmt.Print(name)
		for _, s := range samples {
			fmt.Printf(" %.2f", median(s))
		}
		fmt.Println()
	}
	raw := filepath.Join(dir, "raw")
	if err = capture(raw, "zstd", "-dc", filepath.Join(dir, "resources/cfp/cifp.zst")); err != nil {
		return err
	}
	for _, exe := range []string{filepath.Join(compiler, "_build/default/compile.exe"), generate} {
		var samples []float64
		for i := 0; i < 6; i++ {
			f, err := os.Open(raw)
			if err != nil {
				return err
			}
			c := exec.Command(exe)
			c.Stdin = f
			c.Dir = dir
			start := time.Now()
			err = c.Run()
			elapsed := time.Since(start)
			f.Close()
			if err != nil {
				return fmt.Errorf("%s: %w", exe, err)
			}
			if i > 0 {
				samples = append(samples, float64(elapsed)/float64(time.Millisecond))
			}
		}
		fmt.Printf("%s %.1f ms\n", filepath.Base(exe), median(samples))
	}
	return nil
}

func median(s []float64) float64 { slices.Sort(s); return s[len(s)/2] }

func compare(old, newer io.Reader) error {
	a, b := bufio.NewScanner(old), bufio.NewScanner(newer)
	counts := map[byte]int{}
	arcs := 0
	for i := 1; ; i++ {
		x, y := a.Scan(), b.Scan()
		if !x && !y {
			break
		}
		if x != y || !bytes.Equal(a.Bytes(), b.Bytes()) {
			return fmt.Errorf("difference at line %d: legacy %q compiled %q", i, a.Text(), b.Text())
		}
		line := a.Bytes()
		if len(line) == 0 || !strings.ContainsRune("PRFL", rune(line[0])) {
			return fmt.Errorf("invalid record %d", i)
		}
		counts[line[0]]++
		if line[0] == 'L' {
			fields := bytes.Fields(line)
			if len(fields) != 11 {
				return fmt.Errorf("invalid leg %d", i)
			}
			r, err := strconv.ParseFloat(string(fields[7]), 64)
			if err != nil {
				return err
			}
			if r > 0 {
				arcs++
			}
		}
	}
	if a.Err() != nil {
		return a.Err()
	}
	if b.Err() != nil {
		return b.Err()
	}
	if len(counts) != 4 {
		return fmt.Errorf("incomplete navigation dump")
	}
	fmt.Println("Exact match (waypoints, finals, vertices, legs, RF):", counts['P'], counts['R'], counts['F'], counts['L'], arcs)
	return nil
}
