package main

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

func archiveKey(name string) (string, error) {
	fields := strings.Split(strings.TrimSuffix(name, ".ready"), "_")
	if len(fields) != 3 || (!validSite(fields[1]) && fields[1] != "unknown") || fields[2] == "" {
		return "", fmt.Errorf("invalid spool name %s", name)
	}
	sec, err := strconv.ParseInt(fields[0], 10, 64)
	if err != nil {
		return "", err
	}
	return "tais/v1/" + fields[1] + "/" + time.Unix(sec, 0).UTC().Format("2006/01/02/15/1504") + "-" + fields[2] + ".jsonl.zst", nil
}

// JSON strings escape newlines, so each LF terminates one delivery.
type lines uint64

func (n *lines) Write(p []byte) (int, error) {
	*n += lines(bytes.Count(p, []byte{'\n'}))
	return len(p), nil
}

func compress(path string, level int, count *lines) (string, error) {
	src, err := os.Open(path)
	if err != nil {
		return "", err
	}
	defer src.Close()
	tmp := path + ".zst.tmp"
	f, err := os.OpenFile(tmp, os.O_CREATE|os.O_TRUNC|os.O_WRONLY, 0600)
	if err != nil {
		return "", err
	}
	defer os.Remove(tmp)
	defer f.Close()
	h := sha256.New()
	zw := zstd.NewWriterLevel(io.MultiWriter(f, h), level)
	_, copyErr := io.Copy(zw, io.TeeReader(src, count))
	if err = errors.Join(copyErr, zw.Close()); err != nil {
		return "", err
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

func (u *uploader) send(ctx context.Context, path, digest string, stats *counters) error {
	key, err := archiveKey(filepath.Base(path))
	if err != nil {
		return err
	}
	var count lines
	retry := digest != ""
	if !retry {
		digest, err = compress(path, u.level, &count)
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
		stats.archived.Add(uint64(count))
		stats.compressedBytes.Add(uint64(info.Size()))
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
		files, err := os.ReadDir(q.Spool)
		if err != nil {
			return err
		}
		// ReadDir sorts names. A saved artifact immediately follows its raw
		// journal. A crash after verified journal removal leaves just the
		// artifact, which can still be retried under the same conditional key.
		for i := 0; i < len(files); i++ {
			name := files[i].Name()
			if strings.HasSuffix(name, ".ready") && i+1 < len(files) &&
				strings.HasPrefix(files[i+1].Name(), name+".") && strings.HasSuffix(files[i+1].Name(), ".zst") {
				i++
				name = files[i].Name()
			}
			var digest string
			if base, suffix, ok := strings.Cut(name, ".ready."); ok && strings.HasSuffix(suffix, ".zst") {
				name = base + ".ready"
				digest = strings.TrimSuffix(suffix, ".zst")
			} else if !strings.HasSuffix(name, ".ready") {
				continue
			}
			if ctx.Err() != nil {
				return ctx.Err()
			}
			err = u.send(ctx, filepath.Join(q.Spool, name), digest, &q.stats)
			if err != nil {
				failure = err
				break
			}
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
