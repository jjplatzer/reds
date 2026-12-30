package recorder

import (
	"bytes"
	"encoding/json"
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
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

const (
	window     = 5 * time.Minute
	maxPart    = 64 << 20
	maxPayload = 10 << 20
	reserve    = 256 << 20
)

type metadata struct {
	Version     int       `json:"version"`
	Received    time.Time `json:"receivedAt"`
	Sequence    uint64    `json:"sequence"`
	Writer      string    `json:"writer"`
	Queue       string    `json:"queue"`
	ID          *string   `json:"messageId"`
	Timestamp   int64     `json:"jmsTimestamp"`
	Redelivered bool      `json:"redelivered"`
}

type delivery struct {
	metadata
	Headers  sdt.Map `json:"headers,omitempty"`
	Root     *string `json:"root"`
	Facility string  `json:"facility"`
	Encoding string  `json:"encoding"`
	Body     any     `json:"body"`
}

type segment struct {
	file  *os.File
	size  int64
	dirty bool
}

func (s *segment) Write(data []byte) (int, error) {
	n, err := s.file.Write(data)
	s.size += int64(n)
	s.dirty = true
	return n, err
}

// Do not retain a directory-sized listing during a long S3 outage.
func scan(dir string, visit func(string) error) error {
	f, err := os.Open(dir)
	if err != nil {
		return err
	}
	defer f.Close()
	for {
		names, err := f.Readdirnames(128)
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		for _, name := range names {
			if err := visit(name); err != nil {
				return err
			}
		}
	}
}

type spool struct {
	free      func(string) (int64, error)
	dir       string
	lock      *os.File
	active    map[string]*segment
	start     time.Time
	nextCheck time.Time
	budget    int64
	partLimit int64
	minFree   int64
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
	s := &spool{partLimit: maxPart, minFree: reserve, free: available, dir: dir, lock: f, active: make(map[string]*segment), wake: wake}
	err = scan(dir, func(name string) error {
		path := filepath.Join(dir, name)
		switch {
		case strings.HasSuffix(name, ".open"):
			return s.recover(path)
		case strings.HasSuffix(name, ".ready.zst.tmp"):
			return os.Remove(path)
		}
		return nil
	})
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

// json.Encoder writes a complete line in one call. Fan it out before
// returning ownership to the queue. A partial failure leaves the group unacked.
type partitions struct {
	s     *spool
	at    time.Time
	sites []string
}

func (p partitions) Write(line []byte) (int, error) {
	for _, site := range p.sites {
		if err := p.s.append(p.at, site, line); err != nil {
			return 0, err
		}
	}
	return len(line), nil
}

func (s *spool) write(at time.Time, sites []string, record any) error {
	enc := json.NewEncoder(partitions{s, at, sites})
	enc.SetEscapeHTML(false)
	return enc.Encode(record)
}

func (s *spool) append(at time.Time, site string, line []byte) error {
	if err := s.rotate(at); err != nil {
		return err
	}
	if s.budget < int64(len(line)) || !at.Before(s.nextCheck) {
		free, err := s.free(s.dir)
		if err != nil {
			return err
		}
		// Reserve space for this encoded line before each site copy.
		s.budget = min(4<<20, free-s.minFree-int64(len(line)))
		if s.budget <= 0 {
			return errors.New("low spool space; delivery unacknowledged")
		}
		s.nextCheck = at.Add(time.Second)
	}
	a := s.active[site]
	if a == nil {
		// Bound open descriptors even if products continually introduce new sites.
		if len(s.active) >= 128 {
			for id, part := range s.active {
				if err := s.seal(part); err != nil {
					return err
				}
				delete(s.active, id)
				break
			}
		}
		name := fmt.Sprintf("%d_%s_%s.open", s.start.Unix(), site, uuid.NewString())
		f, err := os.OpenFile(filepath.Join(s.dir, name), os.O_CREATE|os.O_EXCL|os.O_WRONLY, 0600)
		if err != nil {
			return err
		}
		a = &segment{file: f}

		s.active[site] = a
		if err = syncDir(s.dir); err != nil {
			return err
		}
	}
	before := a.size
	if _, err := a.Write(line); err != nil {
		return err
	}
	s.budget -= a.size - before
	if a.size >= s.partLimit {
		if err := s.seal(a); err != nil {
			return err
		}
		delete(s.active, site)
	}
	return nil
}

// A group may span many sites. Closed parts were synced by seal.
// No ACK is issued unless every dirty open part also reaches disk.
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

func available(dir string) (int64, error) {
	var stat syscall.Statfs_t
	if err := syscall.Statfs(dir, &stat); err != nil {
		return 0, err
	}
	return int64(stat.Bavail) * int64(stat.Bsize), nil
}
