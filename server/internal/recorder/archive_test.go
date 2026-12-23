package recorder

import (
	"bytes"
	"context"
	"crypto/sha256"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"maps"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/DataDog/zstd"
	"github.com/aws/aws-sdk-go-v2/aws"
	"github.com/aws/aws-sdk-go-v2/service/s3"
	"github.com/aws/aws-sdk-go-v2/service/s3/types"
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

func check(t *testing.T, err error) {
	t.Helper()
	if err != nil {
		t.Fatal(err)
	}
}

func TestRouting(t *testing.T) {
	for body, want := range map[string]string{
		"<t><srcTracon>N90</srcTracon><x:src> mia </x:src></t>":  "MIA",
		"<t><tracon>A80</tracon><srcTracon>N90</srcTracon></t>":  "N90",
		"<t><data><src>N90</src></data><tracon>A80</tracon></t>": "A80",
		"<t><src>../bad</src></t>":                               "unknown",
		"unreadable":                                             "unknown",
	} {
		_, got := header(strings.NewReader(body))
		if got != want {
			t.Errorf("%s: %s", body, got)
		}
	}
}

type store struct {
	t                 *testing.T
	parts             map[string][]byte
	offline, mismatch bool
}

func (s *store) PutObject(_ context.Context, in *s3.PutObjectInput, _ ...func(*s3.Options)) (*s3.PutObjectOutput, error) {
	raw, err := io.ReadAll(in.Body)
	check(s.t, err)
	hash := sha256.Sum256(raw)
	if aws.ToString(in.IfNoneMatch) != "*" || aws.ToString(in.ChecksumSHA256) != base64.StdEncoding.EncodeToString(hash[:]) {
		s.t.Fatal("unsafe PUT")
	}
	if s.offline {
		return nil, errors.New("offline")
	}
	if _, exists := s.parts[*in.Key]; exists {
		return nil, errors.New("precondition failed")
	}
	s.parts[*in.Key] = raw
	return &s3.PutObjectOutput{}, nil
}

func (s *store) HeadObject(_ context.Context, in *s3.HeadObjectInput, _ ...func(*s3.Options)) (*s3.HeadObjectOutput, error) {
	if in.ChecksumMode != types.ChecksumModeEnabled {
		s.t.Fatal("missing checksum mode")
	}
	raw, ok := s.parts[*in.Key]
	if !ok {
		return nil, errors.New("missing")
	}
	if s.mismatch {
		raw = nil
	}
	hash := sha256.Sum256(raw)
	return &s3.HeadObjectOutput{ChecksumSHA256: aws.String(base64.StdEncoding.EncodeToString(hash[:]))}, nil
}

func TestArchiveRecovery(t *testing.T) {
	dir := t.TempDir()
	s, err := openSpool(dir, nil)
	check(t, err)
	if other, err := openSpool(dir, nil); err == nil {
		other.close()
		t.Fatal("second writer")
	}
	q := &queue{Queue: "queue", writer: "w", Spool: dir, disk: s}
	at := time.Date(2026, 11, 19, 14, 39, 59, 123, time.UTC)
	text := "<TATrackAndFlightPlan><src>n90</src>\n\"é\"</TATrackAndFlightPlan>"
	for i := range 100 {
		m := &sample{id: i, text: text, repeat: i == 99}
		if i == 0 {
			m.props = sdt.Map{
				"msgType": "FP", "tracon": "PCT", "srcTracon": "N90", "mex": "TAIS",
				"sendTo": "all", "blockAtFAA": false, "msgSeqID": int64(9007199254740993),
				"globalID": "00123", "starsSeqNum": int32(0), "timeline": "11,12",
				"pubNode": "node", "srcVersion": "210", "version": "4.0",
				"unrelated": "private", "ttl": sdt.Map{"invalid": true},
			}
		}
		_, err := q.record(incoming{m, at})
		check(t, err)
	}
	data := bytes.Repeat([]byte{0xff, 0, '\n'}, 7000)
	_, err = q.record(incoming{&sample{id: 100, data: data, props: sdt.Map{"mex": "TAIS_STALE", "srcTracon": "MIA"}}, at.Add(time.Second)})
	check(t, err)
	check(t, s.sync())
	_, err = s.active["unknown"].file.WriteString(strings.Repeat("x", 9000))
	check(t, err)
	s.close()

	store := &store{t: t, parts: map[string][]byte{}, offline: true}
	u := uploader{client: store, bucket: "test", level: 1}
	drain := func() error {
		spool, err := openSpool(dir, nil)
		check(t, err)
		defer spool.close()
		return u.drain(context.Background(), []*queue{q})
	}
	if drain() == nil {
		t.Fatal("offline succeeded")
	}
	artifacts, err := filepath.Glob(filepath.Join(dir, "*.ready.*.zst"))
	check(t, err)
	if len(artifacts) != 1 {
		t.Fatal(artifacts)
	}
	before, err := os.Stat(artifacts[0])
	check(t, err)
	store.offline = false
	store.mismatch = true
	if drain() == nil {
		t.Fatal("accepted bad checksum")
	}
	after, err := os.Stat(artifacts[0])
	check(t, err)
	if !os.SameFile(before, after) || before.ModTime() != after.ModTime() {
		t.Fatal("recompressed")
	}
	if q.stats.archived.Load() != 0 || q.stats.compressedBytes.Load() != 0 {
		t.Fatal("failed verification advanced totals")
	}
	store.mismatch = false
	check(t, drain())
	files, err := os.ReadDir(dir)
	check(t, err)
	if len(files) != 1 || files[0].Name() != "lock" || len(store.parts) != 2 {
		t.Fatal(files)
	}
	var compressed uint64
	for _, part := range store.parts {
		compressed += uint64(len(part))
	}
	if q.stats.archived.Load() != 101 || q.stats.compressedBytes.Load() != compressed ||
		q.stats.received.Load() != 101 || q.stats.redelivered.Load() != 1 ||
		q.stats.payloadBytes.Load() != uint64(len(text)*100+len(data)) {
		t.Fatal("wrong delivery or archive totals after retry")
	}
	for key, raw := range store.parts {
		r := zstd.NewReader(bytes.NewReader(raw))
		body, err := io.ReadAll(r)
		check(t, err)
		check(t, r.Close())
		lines := bytes.Split(body, []byte{'\n'})
		binary := strings.HasPrefix(key, "tais/v1/unknown/2026/11/19/14/1440-")
		if !strings.HasSuffix(key, ".jsonl.zst") || len(lines[len(lines)-1]) != 0 {
			t.Fatal(key)
		}
		if binary {
			if len(lines) != 2 {
				t.Fatal("torn record")
			}
		} else if !strings.HasPrefix(key, "tais/v1/N90/2026/11/19/14/1435-") || len(lines) != 101 {
			t.Fatal(key)
		}
		for i, line := range lines[:len(lines)-1] {
			var d delivery
			dec := json.NewDecoder(bytes.NewReader(line))
			dec.UseNumber()
			check(t, dec.Decode(&d))
			switch {
			case binary:
				if !maps.Equal(d.Headers, sdt.Map{"mex": "TAIS_STALE", "srcTracon": "MIA"}) {
					t.Fatal("binary headers", d.Headers)
				}
			case i == 0:
				want := sdt.Map{
					"msgType": "FP", "tracon": "PCT", "srcTracon": "N90", "mex": "TAIS",
					"sendTo": "all", "blockAtFAA": false, "msgSeqID": json.Number("9007199254740993"),
					"globalID": "00123", "starsSeqNum": json.Number("0"), "timeline": "11,12",
					"pubNode": "node", "srcVersion": "210", "version": "4.0",
				}
				if !maps.Equal(d.Headers, want) {
					t.Fatal("text headers", d.Headers)
				}
			case bytes.Contains(line, []byte(`"headers":`)):
				t.Fatal("unexpected headers on legacy record")
			}
			if binary {
				i = 100
				if d.Body != base64.StdEncoding.EncodeToString(data) || d.Encoding != "base64" || d.Root != nil || d.Facility != "unknown" || !d.Received.Equal(at.Add(time.Second)) {
					t.Fatal("binary")
				}
			} else if d.Body != text || d.Encoding != "text" || aws.ToString(d.Root) != "TATrackAndFlightPlan" || d.Facility != "N90" || !d.Received.Equal(at) {
				t.Fatal("text")
			}
			if d.Version != 1 || d.Writer != "w" || d.Queue != "queue" || d.Sequence != uint64(i+1) || d.Redelivered != (i == 99) || aws.ToString(d.ID) != fmt.Sprintf("ID:%d", i) || d.Timestamp != int64(1000+i) {
				t.Fatal("metadata", i)
			}
		}
	}
}

func TestQueues(t *testing.T) {
	path := filepath.Join(t.TempDir(), "queues.json")
	a, b := t.TempDir(), t.TempDir()
	write := func(dir string) {
		check(t, os.WriteFile(path, []byte(fmt.Sprintf(`[{"queue":"a","spool":%q},{"queue":"b","spool":%q,"jmsUrlEnv":"OTHER","usernameEnv":"USER2","passwordEnv":"PASS2"}]`, a, dir)), 0600))
	}
	write(a)
	if _, _, err := readQueues([]string{"--queues", path}); err == nil {
		t.Fatal("duplicate spool")
	}
	write(b)
	t.Setenv("TAIS_BUCKET", "test")
	t.Setenv("AWS_REGION", "us-east-1")
	t.Setenv("AWS_EC2_METADATA_DISABLED", "true")
	t.Setenv("OTHER", "")
	check(t, TAIS.run(context.Background(), []string{"--drain", path}))
	qs, _, err := readQueues([]string{"--queues", path})
	check(t, err)
	t.Setenv("TAIS_JMS_URL", "smfs://primary:55443")
	t.Setenv("TAIS_VPN", "vpn")
	t.Setenv("SCDS_USERNAME", "user")
	t.Setenv("SCDS_PASSWORD", "pass")
	t.Setenv("USER2", "u2")
	t.Setenv("PASS2", "p2")
	primary, err := qs[0].resolve()
	check(t, err)
	for _, url := range []string{"", "tcp://bad", "smfs://bad:65536", "smfs://ok,http://bad"} {
		t.Setenv("OTHER", url)
		if _, err := qs[1].resolve(); err == nil {
			t.Fatal("invalid broker", url)
		}
	}
	t.Setenv("OTHER", "tcps://secondary:55443")
	second, err := qs[1].resolve()
	check(t, err)
	if primary != (broker{"tcps://primary:55443", "vpn", "user", "pass"}) || second != (broker{"tcps://secondary:55443", "vpn", "u2", "p2"}) {
		t.Fatal("wrong connection group")
	}
}

func TestInterruptedCleanup(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "1797157500_N90_part.ready")
	check(t, os.WriteFile(path, []byte("{}\n"), 0600))
	digest, err := compress(path, 1, new(lines))
	check(t, err)
	raw, err := os.ReadFile(path + "." + digest + ".zst")
	check(t, err)
	key, err := TAIS.archiveKey(filepath.Base(path))
	check(t, err)
	check(t, os.Remove(path))
	u := uploader{client: &store{t: t, parts: map[string][]byte{key: raw}}, bucket: "test", level: 1}
	check(t, u.drain(context.Background(), []*queue{{Spool: dir}}))
	files, err := os.ReadDir(dir)
	check(t, err)
	if len(files) != 0 {
		t.Fatal(files)
	}
}

func BenchmarkCompression(b *testing.B) {
	path := os.Getenv("TAIS_BENCH_JSONL")
	if path == "" {
		b.Skip("set TAIS_BENCH_JSONL to an uncompressed journal")
	}
	for level := 1; level <= 3; level++ {
		b.Run(fmt.Sprintf("level%d", level), func(b *testing.B) {
			dir := b.TempDir()
			part := filepath.Join(dir, "input.ready")
			if err := os.Symlink(path, part); err != nil {
				b.Fatal(err)
			}
			input, err := os.Stat(part)
			if err != nil {
				b.Fatal(err)
			}
			b.SetBytes(input.Size())
			var digest string
			for b.Loop() {
				digest, err = compress(part, level, new(lines))
				if err != nil {
					b.Fatal(err)
				}
			}
			info, err := os.Stat(part + "." + digest + ".zst")
			if err != nil {
				b.Fatal(err)
			}
			b.ReportMetric(float64(info.Size()), "bytes/part")
		})
	}
}
