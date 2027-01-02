package recorder

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/base64"
	"errors"
	"fmt"
	"io"
	"log"
	"os"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/DataDog/zstd"
	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/s3"
	"github.com/aws/aws-sdk-go-v2/service/s3/types"
)

type storage interface {
	PutObject(context.Context, *s3.PutObjectInput, ...func(*s3.Options)) (*s3.PutObjectOutput, error)
	HeadObject(context.Context, *s3.HeadObjectInput, ...func(*s3.Options)) (*s3.HeadObjectOutput, error)
}
type uploader struct {
	client storage
	bucket string
	level  int
	wake   chan struct{}
}

func (feed Feed) archiveKey(name string) (string, error) {
	stamp, rest, ok := strings.Cut(strings.TrimSuffix(name, ".ready"), "_")
	i := strings.LastIndexByte(rest, '_')
	if !ok || i <= 0 || i == len(rest)-1 {
		return "", fmt.Errorf("invalid spool name %s", name)
	}
	site, id := rest[:i], rest[i+1:]
	if (feed == SMES && site != "AT" && site != "SE") || (feed == TDES && site != "DE") ||
		(feed == SFDPS && sfdpsTypes[site] == "") {
		return "", fmt.Errorf("invalid %s stream %s", feed.prefix(), site)
	}
	if site != "unknown" && ((feed == TAIS && !validSite(site)) || (feed == ITWS && !weatherCode.MatchString(site))) {
		return "", fmt.Errorf("invalid site %s", site)
	}
	sec, err := strconv.ParseInt(stamp, 10, 64)
	if err != nil {
		return "", err
	}
	return strings.ToLower(feed.prefix()) + "/v1/" + site + "/" + time.Unix(sec, 0).UTC().Format("2006/01/02/15/1504") + "-" + id + ".jsonl.zst", nil
}

// JSON strings escape newlines, so each LF terminates one delivery.
type lines uint64

func (n *lines) Write(p []byte) (int, error) {
	*n += lines(bytes.Count(p, []byte{'\n'}))
	return len(p), nil
}

func compress(path string, level int, count *lines) (string, error) {
	return compressPart(path, level, count, false)
}

func compressPart(path string, level int, count *lines, indexed bool) (string, error) {
	src, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer src.Close()
	tmp := path + ".zst.tmp"
	f, err := os.OpenFile(tmp, os.O_CREATE|os.O_TRUNC|os.O_RDWR, 0600)
	if err != nil {
		return "", err
	}
	defer os.Remove(tmp)
	defer f.Close()
	h := sha256.New()
	if indexed {
		if err = writeIndexed(f, src, level, count); err != nil {
			return "", err
		}
		if _, err = f.Seek(0, io.SeekStart); err != nil {
			return "", err
		}
		if _, err = io.Copy(h, f); err != nil {
			return "", err
		}
	} else {
		zw := zstd.NewWriterLevel(io.MultiWriter(f, h), level)
		_, copyErr := io.Copy(zw, io.TeeReader(src, count))
		if err = errors.Join(copyErr, zw.Close()); err != nil {
			return "", err
		}
	}
	if err = f.Sync(); err != nil {
		return "", err
	}
	if err = f.Close(); err != nil {
		return "", err
	}
	// Bind the durable artifact to its original digest across retries.
	digest := base64.RawURLEncoding.EncodeToString(h.Sum(nil))
	if err = os.Rename(tmp, path+"."+digest+".zst"); err != nil {
		return "", err
	}
	return digest, syncDir(filepath.Dir(path))
}

func (u *uploader) send(ctx context.Context, path, digest string, q *queue) error {
	key, err := q.feed.archiveKey(filepath.Base(path))
	if err != nil {
		return err
	}
	var count lines
	retry := digest != ""
	if !retry {
		digest, err = compressPart(path, u.level, &count, q.stream != "")
		if err != nil {
			return err
		}
	}
	raw, err := base64.RawURLEncoding.DecodeString(digest)
	if err != nil || len(raw) != sha256.Size {
		return errors.New("invalid spool checksum")
	}
	sum := base64.StdEncoding.EncodeToString(raw)
	artifact := path + "." + digest + ".zst"
	body, err := os.Open(artifact)
	if err != nil {
		return err
	}
	defer body.Close()
	info, err := body.Stat()
	if err != nil {
		return err
	}
	ctx, cancel := context.WithTimeout(ctx, 4*time.Minute)
	defer cancel()
	_, putErr := u.client.PutObject(ctx, &s3.PutObjectInput{
		Bucket: &u.bucket, Key: &key, Body: body, IfNoneMatch: aws.String("*"),
		ChecksumAlgorithm: types.ChecksumAlgorithmSha256, ChecksumSHA256: &sum,
	})
	// An interrupted PUT may have committed. HEAD is authoritative even on 412.
	head, err := u.client.HeadObject(ctx, &s3.HeadObjectInput{Bucket: &u.bucket, Key: &key, ChecksumMode: types.ChecksumModeEnabled})
	if err != nil {
		return errors.Join(putErr, err)
	}
	if aws.ToString(head.ChecksumSHA256) != sum {
		return errors.Join(putErr, fmt.Errorf("checksum mismatch: %s", key))
	}
	// A saved retry artifact has no in-memory line count. Scan the journal
	// only after verification. An orphan means cleanup already removed it.
	if retry {
		f, err := os.Open(path)
		if err == nil {
			_, err = io.Copy(&count, f)
			f.Close()
		}
		if err != nil && !errors.Is(err, os.ErrNotExist) {
			return err
		}
	}
	if err = os.Remove(path); err == nil {
		q.stats.archived.Add(uint64(count))
		q.stats.compressedBytes.Add(uint64(info.Size()))
	} else if !errors.Is(err, os.ErrNotExist) {
		return err
	}
	if err = syncDir(filepath.Dir(path)); err != nil {
		return err
	}
	if err = os.Remove(artifact); err != nil {
		return err
	}
	log.Printf("verified %s", key)
	return nil
}

// One process-wide worker limits native compression and request memory.
// Coalesce wakeups and rescan on restart or after a failed transfer.
func (u *uploader) drain(ctx context.Context, queues []*queue) error {
	var failure error
	for _, q := range queues {
		// Retry saved artifacts (including interrupted cleanup) before
		// compressing any raw journals. Only this worker creates artifacts.
		err := scan(q.Spool, func(name string) error {
			if ctx.Err() != nil {
				return ctx.Err()
			}
			base, suffix, ok := strings.Cut(name, ".ready.")
			if !ok || !strings.HasSuffix(suffix, ".zst") {
				return nil
			}
			return u.send(ctx, filepath.Join(q.Spool, base+".ready"), strings.TrimSuffix(suffix, ".zst"), q)
		})
		if err == nil {
			err = scan(q.Spool, func(name string) error {
				if ctx.Err() != nil {
					return ctx.Err()
				}
				if !strings.HasSuffix(name, ".ready") {
					return nil
				}
				return u.send(ctx, filepath.Join(q.Spool, name), "", q)
			})
		}
		if err != nil {
			failure = errors.Join(failure, fmt.Errorf("%s: %w", q.label(), err))
		}
	}
	return failure
}

func (u *uploader) run(ctx context.Context, queues []*queue) {
	delay := time.Second
	for ctx.Err() == nil {
		if err := u.drain(ctx, queues); err != nil {
			log.Printf("upload pending, retry in %s: %v", delay, err)
			select {
			case <-ctx.Done():
				return
			case <-time.After(delay):
			}
			delay = min(2*delay, time.Minute)
		} else {
			delay = time.Second
			select {
			case <-ctx.Done():
				return
			case <-u.wake:
			}
		}
	}
}
