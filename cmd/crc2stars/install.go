package main

import (
	"crypto/sha256"
	"encoding/json"
	"flag"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"strings"
	"sync"
	"time"
)

const suffix = ".json.zst"

type pin struct {
	Release string `json:"release"`
	SHA     string `json:"sha256"`
	Source  string `json:"sourceSha256,omitempty"`
}
type fetcher func(string, string, string) error

var facilityID = regexp.MustCompile("^[A-Z0-9]+$")
var tagPattern = regexp.MustCompile("^videomaps-[A-Za-z0-9.-]+$")
var checksum = regexp.MustCompile("^[a-f0-9]{64}$")

func manifest(path string) (map[string]pin, error) {
	data, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var pins map[string]pin
	if err = json.Unmarshal(data, &pins); err != nil {
		return nil, err
	}
	if len(pins) == 0 {
		return nil, fmt.Errorf("empty manifest")
	}
	for id, p := range pins {
		if !facilityID.MatchString(id) || !tagPattern.MatchString(p.Release) || !checksum.MatchString(p.SHA) || (p.Source != "" && !checksum.MatchString(p.Source)) {
			return nil, fmt.Errorf("invalid manifest entry %q", id)
		}
	}
	return pins, nil
}

func digest(path string) (string, error) {
	f, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer f.Close()
	h := sha256.New()
	_, err = io.Copy(h, f)
	return fmt.Sprintf("%x", h.Sum(nil)), err
}

// Verify the bytes actually written before publishing either cache or target.
func publish(path, sha string, r io.Reader) error {
	f, err := os.CreateTemp(filepath.Dir(path), ".map-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	defer f.Close()
	var dst io.Writer = f
	h := sha256.New()
	if sha != "" {
		dst = io.MultiWriter(f, h)
	}
	if _, err = io.Copy(dst, r); err != nil {
		return err
	}
	if sha != "" && fmt.Sprintf("%x", h.Sum(nil)) != sha {
		return fmt.Errorf("checksum mismatch for %s", path)
	}
	if err = f.Chmod(0644); err != nil {
		return err
	}
	if err = f.Close(); err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}

var client = &http.Client{
	Timeout: 180 * time.Second,
	Transport: &http.Transport{
		Proxy:               http.ProxyFromEnvironment,
		DialContext:         (&net.Dialer{Timeout: 20 * time.Second}).DialContext,
		TLSHandshakeTimeout: 20 * time.Second,
		IdleConnTimeout:     90 * time.Second,
	},
	CheckRedirect: func(req *http.Request, via []*http.Request) error {
		if req.URL.Scheme != "https" || len(via) >= 10 {
			return fmt.Errorf("invalid redirect")
		}
		return nil
	},
}

func download(url, path, sha string) error {
	if !strings.HasPrefix(url, "https://") {
		return fmt.Errorf("expected HTTPS URL")
	}
	var err error
	for attempt := 0; attempt < 4; attempt++ {
		if attempt > 0 {
			time.Sleep(time.Second << (attempt - 1))
		}
		var resp *http.Response
		resp, err = client.Get(url)
		if err != nil {
			continue
		}
		if resp.StatusCode == 200 {
			err = publish(path, sha, resp.Body)
			resp.Body.Close()
			return err
		}
		resp.Body.Close()
		err = fmt.Errorf("%s: %s", url, resp.Status)
		if resp.StatusCode < 500 && resp.StatusCode != 429 && resp.StatusCode != 408 {
			break
		}
	}
	return err
}

func parallel[T any](jobs map[string]T, do func(string, T) error) error {
	var wg sync.WaitGroup
	sem := make(chan struct{}, 4)
	failed := make(chan error, 1)
	for path, item := range jobs {
		sem <- struct{}{}
		wg.Go(func() {
			defer func() { <-sem }()
			if len(failed) > 0 {
				return
			}
			if err := do(path, item); err != nil {
				select {
				case failed <- err:
				default:
				}
			}
		})
	}
	wg.Wait()
	close(failed)
	return <-failed
}

func install(path, out, cache string, get fetcher) error {
	pins, err := manifest(path)
	if err != nil {
		return err
	}
	for _, dir := range []string{out, cache} {
		if err = os.MkdirAll(dir, 0755); err != nil {
			return err
		}
	}
	err = parallel(pins, func(id string, entry pin) error {
		sha := entry.SHA
		name := id + suffix
		target := filepath.Join(out, name)
		if sum, e := digest(target); e == nil && sum == sha {
			return nil
		}
		blob := filepath.Join(cache, sha)
		if sum, e := digest(blob); e != nil || sum != sha {
			if err := get("https://github.com/jjplatzer/reds/releases/download/"+entry.Release+"/"+name, blob, sha); err != nil {
				return err
			}
		}
		f, err := os.Open(blob)
		if err != nil {
			return err
		}
		defer f.Close()
		return publish(target, sha, f)
	})
	if err != nil {
		return err
	}
	files, err := os.ReadDir(out)
	if err != nil {
		return err
	}
	for _, f := range files {
		if id, ok := strings.CutSuffix(f.Name(), suffix); ok && !f.IsDir() && pins[id].SHA == "" {
			if err = os.Remove(filepath.Join(out, f.Name())); err != nil {
				return err
			}
		}
	}
	return nil
}

func installCommand(args []string) error {
	fs := flag.NewFlagSet("install", flag.ContinueOnError)
	cache := fs.String("cache", os.Getenv("STARS_VIDEOMAP_CACHE"), "verified bundle cache")
	if err := fs.Parse(args); err != nil {
		return err
	}
	if fs.NArg() != 2 {
		return fmt.Errorf("usage: crc2stars install [-cache DIR] MANIFEST DESTINATION")
	}
	if *cache == "" {
		home, err := os.UserHomeDir()
		if err != nil {
			return err
		}
		*cache = filepath.Join(home, ".cache", "reds", "videomaps")
	}
	return install(fs.Arg(0), fs.Arg(1), *cache, download)
}
