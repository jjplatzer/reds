package main

import (
	"context"
	"crypto/sha256"
	"encoding/base64"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"log"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
	"sync"
	"syscall"
	"time"
)

const archivePrefix = "tfr/v1/"
const stampLayout = "20060102150405.000000000"
const maxSnapshotBytes = 192 << 20
const reserveBytes = 256 << 20

var errCoverage = errors.New("no historical coverage")

// A descending fixed-width UTC timestamp makes the predecessor a single
// ListObjectsV2(start-after, max-keys=1), including across collection gaps.
func reverseStamp(s string) string {
	b := []byte(s)
	for i, c := range b {
		if c >= '0' && c <= '9' {
			b[i] = '9' - (c - '0')
		}
	}
	return string(b)
}

type entry struct{ stamp, digest string }

func (e entry) name() string { return e.stamp + "-" + e.digest + ".json.zst" }
func (e entry) key() string {
	return archivePrefix + "snapshots/" + e.stamp[:4] + "/" + e.stamp[4:6] + "/" + e.stamp[6:8] + "/" + e.stamp[8:10] + "/" + e.name()
}
func (e entry) marker() string {
	return archivePrefix + "index/" + reverseStamp(e.stamp) + "-" + e.digest
}
func parseEntry(name string) (entry, error) {
	s, h, ok := strings.Cut(strings.TrimSuffix(name, ".json.zst"), "-")
	_, err := time.Parse(stampLayout, s)
	d, e := hex.DecodeString(h)
	if !ok || err != nil || e != nil || len(d) != 32 {
		return entry{}, fmt.Errorf("invalid archive name %q", name)
	}
	return entry{s, h}, nil
}

type objects interface {
	put(context.Context, string, string, string, bool) error
	first(context.Context, string) (string, error)
	get(context.Context, string, string) error
}
type s3 struct{ bucket string }

func (s s3) call(ctx context.Context, args ...string) (string, error) {
	ctx, cancel := context.WithTimeout(ctx, 90*time.Second)
	defer cancel()
	args = append(args, "--bucket", s.bucket, "--output", "json", "--no-cli-pager")
	out, err := exec.CommandContext(ctx, "aws", append([]string{"s3api"}, args...)...).CombinedOutput()
	if err != nil {
		return "", fmt.Errorf("aws %s: %w: %.1000s", args[0], err, out)
	}
	return string(out), nil
}
func (s s3) put(ctx context.Context, key, path, sum string, immutable bool) error {
	args := []string{"put-object", "--key", key, "--body", path, "--checksum-sha256", sum}
	if immutable {
		args = append(args, "--if-none-match", "*")
	}
	_, putErr := s.call(ctx, args...)
	// A lost response or precondition failure is safe only if HEAD proves
	// that the remote bytes already match the durable local object.
	raw, err := s.call(ctx, "head-object", "--key", key, "--checksum-mode", "ENABLED")
	var head struct{ ChecksumSHA256 string }
	if err != nil || json.Unmarshal([]byte(raw), &head) != nil || head.ChecksumSHA256 != sum {
		return fmt.Errorf("verify %s: put=%v head=%v checksum=%q", key, putErr, err, head.ChecksumSHA256)
	}
	return nil
}
func (s s3) first(ctx context.Context, after string) (string, error) {
	raw, err := s.call(ctx, "list-objects-v2", "--prefix", archivePrefix+"index/", "--start-after", after, "--max-keys", "1", "--no-paginate")
	if err != nil {
		return "", err
	}
	var page struct{ Contents []struct{ Key string } }
	if err = json.Unmarshal([]byte(raw), &page); err != nil {
		return "", err
	}
	if len(page.Contents) == 0 {
		return "", errCoverage
	}
	return page.Contents[0].Key, nil
}
func (s s3) get(ctx context.Context, key, path string) error {
	_, err := s.call(ctx, "get-object", "--key", key, "--checksum-mode", "ENABLED", path)
	return err
}
func selectEntry(ctx context.Context, store objects, t time.Time) (entry, error) {
	prefix := archivePrefix + "index/"
	key, err := store.first(ctx, prefix+reverseStamp(t.UTC().Format(stampLayout)))
	if err != nil {
		return entry{}, err
	}
	s, h, ok := strings.Cut(strings.TrimPrefix(key, prefix), "-")
	if !ok || !strings.HasPrefix(key, prefix) {
		return entry{}, errors.New("invalid archive index")
	}
	e, err := parseEntry(reverseStamp(s) + "-" + h)
	if err == nil && e.stamp > t.UTC().Format(stampLayout) {
		return entry{}, errors.New("index returned a future observation")
	}
	return e, err
}

type archive struct {
	dir       string
	limit     int64
	store     objects
	lock      *os.File
	mu        sync.Mutex
	lastError string
	wake      chan struct{}
}

func openArchive(cfg config) (*archive, error) {
	if err := os.MkdirAll(cfg.Spool, 0700); err != nil {
		return nil, err
	}
	f, err := os.OpenFile(filepath.Join(cfg.Spool, "lock"), os.O_CREATE|os.O_RDWR, 0600)
	if err != nil {
		return nil, err
	}
	if err = syscall.Flock(int(f.Fd()), syscall.LOCK_EX|syscall.LOCK_NB); err != nil {
		f.Close()
		return nil, fmt.Errorf("lock TFR spool: %w", err)
	}
	a := &archive{dir: cfg.Spool, limit: cfg.SpoolLimit, store: s3{cfg.Bucket}, lock: f, wake: make(chan struct{}, 1)}
	// Only unfinished writes use this prefix. Published spool files survive restart.
	files, err := os.ReadDir(a.dir)
	if err == nil {
		for _, f := range files {
			if strings.HasPrefix(f.Name(), ".writing-") {
				if err = os.Remove(filepath.Join(a.dir, f.Name())); err != nil {
					break
				}
			}
		}
	}
	if err != nil {
		f.Close()
		return nil, err
	}
	return a, nil
}
func syncDir(dir string) error {
	f, err := os.Open(dir)
	if err != nil {
		return err
	}
	defer f.Close()
	return f.Sync()
}

// ReadDir reports I/O errors and returns entries in observation order.
func (a *archive) pending() ([]string, error) {
	files, err := os.ReadDir(a.dir)
	if err != nil {
		return nil, err
	}
	var paths []string
	for _, f := range files {
		if strings.HasSuffix(f.Name(), ".json.zst") {
			paths = append(paths, filepath.Join(a.dir, f.Name()))
		}
	}
	return paths, nil
}
func (a *archive) usage() (int, int64, int64, error) {
	files, err := a.pending()
	if err != nil {
		return 0, 0, 0, err
	}
	var used int64
	for _, p := range files {
		fi, err := os.Stat(p)
		if errors.Is(err, os.ErrNotExist) {
			continue
		}
		if err != nil {
			return 0, 0, 0, err
		}
		used += fi.Size()
	}
	var stat syscall.Statfs_t
	if err := syscall.Statfs(a.dir, &stat); err != nil {
		return 0, 0, 0, err
	}
	return len(files), used, int64(stat.Bavail) * int64(stat.Bsize), nil
}

type limitedWriter struct {
	w    io.Writer
	left int64
}

func (w *limitedWriter) Write(p []byte) (int, error) {
	if int64(len(p)) > w.left {
		return 0, errors.New("snapshot exceeds available size budget")
	}
	n, e := w.w.Write(p)
	w.left -= int64(n)
	return n, e
}
func (a *archive) enqueue(ctx context.Context, s snapshotFile) error {
	_, used, free, err := a.usage()
	if err != nil {
		return err
	}
	remaining := min(a.limit-used, free-reserveBytes)
	if remaining <= 0 {
		return errors.New("TFR spool full; retaining pending observations")
	}
	f, err := os.CreateTemp(a.dir, ".writing-")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	defer f.Close()
	h := sha256.New()
	cmd := exec.CommandContext(ctx, "zstd", "-q", "-1", "-T1", "-c")
	cmd.Stdout = &limitedWriter{io.MultiWriter(f, h), remaining}
	in, err := cmd.StdinPipe()
	if err != nil {
		return err
	}
	if err = cmd.Start(); err != nil {
		return err
	}
	encoder := json.NewEncoder(&limitedWriter{in, maxSnapshotBytes})
	encoder.SetEscapeHTML(false)
	err = encoder.Encode(s)
	in.Close()
	wait := cmd.Wait()
	if err != nil {
		return err
	}
	if wait != nil {
		return wait
	}
	if err = f.Sync(); err != nil {
		return err
	}
	if err = f.Close(); err != nil {
		return err
	}
	e := entry{s.LastSuccess.UTC().Format(stampLayout), hex.EncodeToString(h.Sum(nil))}
	if err = os.Rename(f.Name(), filepath.Join(a.dir, e.name())); err != nil {
		return err
	}
	if err = syncDir(a.dir); err != nil {
		return err
	}
	select {
	case a.wake <- struct{}{}:
	default:
	}
	return nil
}
func (a *archive) drain(ctx context.Context) error {
	files, err := a.pending()
	if err != nil {
		return err
	}

	for _, p := range files {
		e, err := parseEntry(filepath.Base(p))
		if err != nil {
			return err
		}
		hash, _ := hex.DecodeString(e.digest)
		sum := base64.StdEncoding.EncodeToString(hash)
		if err = a.store.put(ctx, e.key(), p, sum, true); err != nil {
			return err
		}
		// The zero-byte marker becomes visible only after verifying the snapshot.
		marker := filepath.Join(a.dir, "marker")
		if err = os.WriteFile(marker, nil, 0600); err != nil {
			return err
		}
		empty := sha256.Sum256(nil)
		if err = a.store.put(ctx, e.marker(), marker, base64.StdEncoding.EncodeToString(empty[:]), true); err != nil {
			return err
		}
		newest, err := a.store.first(ctx, archivePrefix+"index/")
		if err != nil {
			return err
		}
		if newest == e.marker() {
			if err = a.store.put(ctx, archivePrefix+"latest.json.zst", p, sum, false); err != nil {
				return err
			}
		}
		if err = os.Remove(p); err != nil {
			return err
		}
		if err = syncDir(a.dir); err != nil {
			return err
		}
		log.Printf("[TFR] verified %s", e.key())
	}
	return nil
}

func (a *archive) uploadLoop(ctx context.Context) {
	delay := time.Second
	for ctx.Err() == nil {
		err := a.drain(ctx)
		a.mu.Lock()
		a.lastError = ""
		if err != nil {
			a.lastError = err.Error()
		}
		a.mu.Unlock()
		if err != nil {
			log.Printf("[TFR] archive retry in %s: %v", delay, err)
			select {
			case <-ctx.Done():
				return
			case <-time.After(delay):
			}
			delay = min(5*time.Minute, delay*2)
			continue
		}
		delay = time.Second
		select {
		case <-ctx.Done():
			return
		case <-a.wake:
		}
	}
}
