package main

import (
	"bytes"
	"encoding/json"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"syscall"
	"time"

	"github.com/google/uuid"
)

const (
	window     = 5 * time.Minute
	maxPart    = 64 << 20
	maxPayload = 10 << 20
	reserve    = 256 << 20
)

type delivery struct {
	Version     int       `json:"version"`
	Received    time.Time `json:"receivedAt"`
	Sequence    uint64    `json:"sequence"`
	Writer      string    `json:"writer"`
	Queue       string    `json:"queue"`
	ID          *string   `json:"messageId"`
	Timestamp   int64     `json:"jmsTimestamp"`
	Redelivered bool      `json:"redelivered"`
	Root        *string   `json:"root"`
	Facility    string    `json:"facility"`
	Encoding    string    `json:"encoding"`
	Body        any       `json:"body"`
}

// Only inspect direct children. Most messages have src before the first
// record, so parsing stops before the large track and flight-plan sections.
func header(r io.Reader) (*string, string) {
	dec := xml.NewDecoder(r)
	var root *string
	site := "unknown"
	for {
		tok, err := dec.Token()
		if err != nil {
			break
		}
		switch t := tok.(type) {
		case xml.StartElement:
			name := t.Name.Local
			if root == nil {
				root = &name
				continue
			}
			if name != "src" && name != "srcTracon" && name != "tracon" {
				if dec.Skip() != nil {
					return root, site
				}
				continue
			}
			var value string
			if dec.DecodeElement(&value, &t) != nil {
				return root, site
			}
			value = strings.ToUpper(strings.TrimSpace(value))
			if !validSite(value) {
				continue
			}
			if name == "src" {
				return root, value
			}
			if site == "unknown" || name == "srcTracon" {
				site = value
			}
		case xml.EndElement:
			return root, site
		}
	}
	return root, site
}

func validSite(s string) bool {
	if len(s) == 0 || len(s) > 12 {
		return false
	}
	for _, c := range s {
		if !(c >= 'A' && c <= 'Z' || c >= '0' && c <= '9') {
			return false
		}
	}
	return true
}

type segment struct {
	file  *os.File
	enc   *json.Encoder
	size  int64
	dirty bool
}

func (s *segment) Write(data []byte) (int, error) {
	n, err := s.file.Write(data)
	s.size += int64(n)
	s.dirty = true
	return n, err
}

type spool struct {
	dir       string
	lock      *os.File
	active    map[string]*segment
	start     time.Time
	nextCheck time.Time
	budget    int64
	wake      chan<- struct{}
}

func openSpool(dir string, wake chan<- struct{}) (*spool, error) {
	f, err := os.OpenFile(filepath.Join(dir, "lock"), os.O_CREATE|os.O_RDWR, 0600)
	if err != nil {
		return nil, err
	}
	// Match Java FileChannel.tryLock and also exclude other Go writers.
	err = syscall.Flock(int(f.Fd()), syscall.LOCK_EX|syscall.LOCK_NB)
	// Darwin already enforces flock against POSIX record locks.
	if err == nil && runtime.GOOS == "linux" {
		err = syscall.FcntlFlock(f.Fd(), syscall.F_SETLK, &syscall.Flock_t{Type: syscall.F_WRLCK, Whence: io.SeekStart})
	}
	if err != nil {
		f.Close()
		return nil, fmt.Errorf("lock %s: %w", dir, err)
	}
	s := &spool{dir: dir, lock: f, active: make(map[string]*segment), wake: wake}
	files, err := os.ReadDir(dir)
	if err == nil {
		for _, file := range files {
			path := filepath.Join(dir, file.Name())
			switch {
			case strings.HasSuffix(path, ".open"):
				err = s.recover(path)
			case strings.HasSuffix(path, ".ready.zst.tmp"):
				err = os.Remove(path)
			}
			if err != nil {
				break
			}
		}
	}
	if err != nil {
		f.Close()
		return nil, err
	}
	return s, nil
}

func (s *spool) close() {
	for _, a := range s.active {
		a.file.Close()
	}
	s.lock.Close()
}

func syncDir(dir string) error {
	f, err := os.Open(dir)
	if err != nil {
		return err
	}
	defer f.Close()
	return f.Sync()
}

func (s *spool) recover(path string) error {
	f, err := os.OpenFile(path, os.O_RDWR, 0)
	if err != nil {
		return err
	}
	defer f.Close()
	end, err := f.Seek(0, io.SeekEnd)
	if err != nil {
		return err
	}
	var buf [8192]byte
	for end > 0 {
		n := min(end, int64(len(buf)))
		end -= n
		if _, err = f.ReadAt(buf[:n], end); err != nil {
			return err
		}
		if i := bytes.LastIndexByte(buf[:n], '\n'); i >= 0 {
			end += int64(i + 1)
			break
		}
	}
	if end == 0 {
		return os.Remove(path)
	}
	if err = f.Truncate(end); err != nil {
		return err
	}
	return s.seal(&segment{file: f, dirty: true})
}

func (s *spool) seal(a *segment) error {
	if a.dirty {
		if err := a.file.Sync(); err != nil {
			return err
		}
	}
	if err := a.file.Close(); err != nil {
		return err
	}
	path := a.file.Name()
	ready := strings.TrimSuffix(path, ".open") + ".ready"
	if _, err := os.Stat(ready); !errors.Is(err, os.ErrNotExist) {
		return fmt.Errorf("unsafe rollover %s", ready)
	}
	if err := os.Rename(path, ready); err != nil {
		return err
	}
	if err := syncDir(s.dir); err != nil {
		return err
	}
	select {
	case s.wake <- struct{}{}:
	default:
	}
	return nil
}

func (s *spool) rotate(now time.Time) error {
	start := now.Truncate(window)
	if start.Equal(s.start) {
		return nil
	}
	for site, a := range s.active {
		if err := s.seal(a); err != nil {
			return err
		}
		delete(s.active, site)
	}
	s.start = start
	return nil
}

func (s *spool) append(d *delivery) error {
	if err := s.rotate(d.Received); err != nil {
		return err
	}
	if s.budget <= 0 || !d.Received.Before(s.nextCheck) {
		var stat syscall.Statfs_t
		if err := syscall.Statfs(s.dir, &stat); err != nil {
			return err
		}
		free := int64(stat.Bavail) * int64(stat.Bsize)
		// Allow for JSON escaping and one record crossing the size boundary.
		s.budget = min(4<<20, free-reserve-6*maxPayload)
		if s.budget <= 0 {
			return errors.New("low spool space; delivery unacknowledged")
		}
		s.nextCheck = d.Received.Add(time.Second)
	}
	a := s.active[d.Facility]
	if a == nil {
		name := fmt.Sprintf("%d_%s_%s.open", s.start.Unix(), d.Facility, uuid.NewString())
		f, err := os.OpenFile(filepath.Join(s.dir, name), os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
		if err != nil {
			return err
		}
		a = &segment{file: f}
		a.enc = json.NewEncoder(a)
		a.enc.SetEscapeHTML(false)
		s.active[d.Facility] = a
		if err = syncDir(s.dir); err != nil {
			return err
		}
	}
	before := a.size
	if err := a.enc.Encode(d); err != nil {
		return err
	}
	s.budget -= a.size - before
	if a.size >= maxPart {
		if err := s.seal(a); err != nil {
			return err
		}
		delete(s.active, d.Facility)
	}
	return nil
}

func (s *spool) sync() error {
	for _, a := range s.active {
		if !a.dirty {
			continue
		}
		if err := a.file.Sync(); err != nil {
			return err
		}
		a.dirty = false
	}
	return nil
}

func (s *spool) restart() error {
	for site, a := range s.active {
		a.file.Close()
		if err := s.recover(a.file.Name()); err != nil {
			return err
		}
		delete(s.active, site)
	}
	return nil
}
