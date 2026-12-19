//go:build libtiff

package main

import (
	"crypto/sha256"
	_ "embed"
	"encoding/hex"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"

	"github.com/klauspost/compress/zstd"
)

//go:embed conus.txt
var conusIDs string

// Hash the 100 output digests in geographic order. Store the source pin
// separately in the same completion record so verification needs no TIFFs.
func fingerprint(out string, t tile) (string, error) {
	h := sha256.New()
	for y := range 10 {
		for x := range 10 {
			path := tilePath(out, 3, t.north*10-1-y, t.west*10+x)
			digest, err := checksum(path)
			if err != nil {
				return "", err
			}
			io.WriteString(h, digest)
		}
	}
	return fmt.Sprintf("%x", h.Sum(nil)), nil
}

func record(out string, t tile) string {
	return filepath.Join(out, "v1", "3", "sources", t.name+".sha256")
}

func complete(out string, t tile) bool {
	data, err := os.ReadFile(record(out, t))
	if err != nil {
		return false
	}
	fields := strings.Fields(string(data))
	if len(fields) != 3 || fields[2] != "USGS_1_"+t.name+".tif" || len(fields[1]) != 64 {
		return false
	}
	if _, err := hex.DecodeString(fields[1]); err != nil {
		return false
	}
	sum, err := fingerprint(out, t)
	return err == nil && sum == fields[0]
}

func space(dir string) error {
	var st syscall.Statfs_t
	if err := syscall.Statfs(dir, &st); err != nil {
		return err
	}
	if uint64(st.Bavail)*uint64(st.Bsize) < 3<<30 {
		return fmt.Errorf("less than 3 GiB free in %s, resume after freeing space", dir)
	}
	return nil
}

func region(client *http.Client, cache, out string, t tile, enc *zstd.Encoder) error {
	var src []int16
	var hash string
	var err error
	for attempt := range 3 {
		if attempt > 0 {
			time.Sleep(time.Second << attempt)
		}
		src, hash, err = acquire(client, cache, t, false)
		if err == nil {
			break
		}
	}
	if err != nil {
		return err
	}
	if _, err = compile(out, t, src, 3, enc, nil); err != nil {
		return err
	}
	digest, err := fingerprint(out, t)
	if err != nil {
		return err
	}
	return atomicWrite(record(out, t), []byte(digest+" "+hash))
}

func country(cache, out string, verify bool) error {
	ids := strings.Fields(conusIDs)
	if !verify {
		for _, dir := range []string{cache, out} {
			if err := os.MkdirAll(dir, 0755); err != nil {
				return err
			}
		}
	}
	client := &http.Client{Timeout: 3 * time.Minute}
	jobs := make(chan tile)
	var wg sync.WaitGroup
	var done atomic.Int32
	for range 4 {
		wg.Go(func() {
			var enc *zstd.Encoder
			var err error
			if !verify {
				enc, err = zstd.NewWriter(nil, zstd.WithEncoderConcurrency(1), zstd.WithEncoderCRC(true))
				if err == nil {
					defer enc.Close()
				}
			}
			for t := range jobs {
				switch {
				case complete(out, t):
					done.Add(1)
				case err != nil:
					fmt.Fprintln(os.Stderr, err)
				case verify:
					fmt.Fprintln(os.Stderr, t.name, "missing or damaged")
				default:
					if err := region(client, cache, out, t, enc); err != nil {
						fmt.Fprintf(os.Stderr, "%s: %v\n", t.name, err)
						continue
					}
					fmt.Printf("[%d/%d] compiled %s\n", done.Add(1), len(ids), t.name)
				}
			}
		})
	}
	var stopped error
	for _, id := range ids {
		t, err := parseTile(id)
		if err != nil {
			stopped = err
			break
		}
		if !verify {
			if stopped = space(out); stopped != nil {
				break
			}
			if stopped = space(cache); stopped != nil {
				break
			}
		}
		jobs <- t
	}
	close(jobs)
	wg.Wait()
	fmt.Printf("CONUS %d/%d complete\n", done.Load(), len(ids))
	if stopped != nil {
		return stopped
	}
	if int(done.Load()) != len(ids) {
		return fmt.Errorf("incomplete CONUS coverage")
	}
	return nil
}
