// Exercise taischeck and AWS CLI pagination against signed loopback requests.
package main

import (
	"bytes"
	"context"
	"encoding/json"
	"fmt"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"

	"github.com/klauspost/compress/zstd"
)

const start = "2026-11-20T23:59:00Z"

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func run() error {
	if len(os.Args) != 2 {
		return fmt.Errorf("usage: s3 TAISCHECK")
	}
	enc, err := zstd.NewWriter(nil, zstd.WithEncoderConcurrency(1))
	if err != nil {
		return err
	}
	defer enc.Close()
	var keys []string
	objects := map[string][]byte{}
	for i, stamp := range []string{start, start, "2026-11-21T00:01:59.999999999Z", "2026-11-21T00:02:00Z"} {
		prefix := []string{"20/23/2355", "21/00/0000"}[i/2]
		key := fmt.Sprintf("tais/v1/N90/2026/11/%s-00000000-0000-0000-0000-%012d.jsonl.zst", prefix, i)
		keys = append(keys, key)
		raw, err := json.Marshal(map[string]any{"version": 1, "receivedAt": stamp, "sequence": i, "writer": "test", "queue": "Q", "messageId": strconv.Itoa(i), "jmsTimestamp": 0, "redelivered": false, "root": "Track", "facility": "N90", "encoding": "text", "body": "<Track/>"})
		if err != nil {
			return err
		}
		objects[key] = enc.EncodeAll(append(raw, '\n'), nil)
	}
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if !strings.HasPrefix(r.Header.Get("Authorization"), "AWS4-HMAC-SHA256") {
			w.WriteHeader(403)
			return
		}
		q := r.URL.Query()
		if strings.TrimSuffix(r.URL.Path, "/") == "/archive" && q.Get("list-type") == "2" {
			var matches []string
			for _, key := range keys {
				if strings.HasPrefix(key, q.Get("prefix")) {
					matches = append(matches, key)
				}
			}
			offset, _ := strconv.Atoi(q.Get("continuation-token"))
			more := offset+1 < len(matches)
			fmt.Fprintf(w, "<ListBucketResult><IsTruncated>%t</IsTruncated>", more)
			if more {
				fmt.Fprintf(w, "<NextContinuationToken>%d</NextContinuationToken>", offset+1)
			}
			if offset >= 0 && offset < len(matches) {
				fmt.Fprintf(w, "<Contents><Key>%s</Key></Contents>", matches[offset])
			}
			fmt.Fprint(w, "</ListBucketResult>")
			return
		}
		if data, ok := objects[strings.TrimPrefix(r.URL.Path, "/archive/")]; ok {
			w.Write(data)
		} else {
			http.NotFound(w, r)
		}
	}))
	defer srv.Close()
	dir, err := os.MkdirTemp("", "s3-test-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(dir)
	ctx, cancel := context.WithTimeout(context.Background(), 75*time.Second)
	defer cancel()
	cmd := exec.CommandContext(ctx, os.Args[1], "N90", start)
	for _, v := range os.Environ() {
		if !strings.HasPrefix(v, "AWS_") && !strings.HasPrefix(v, "STARS_TAIS") {
			cmd.Env = append(cmd.Env, v)
		}
	}
	cmd.Env = append(cmd.Env, "TAIS_BUCKET=archive", "AWS_REGION=us-east-1", "AWS_ACCESS_KEY_ID=fixture", "AWS_SECRET_ACCESS_KEY=fixture", "AWS_EC2_METADATA_DISABLED=true", "AWS_CONFIG_FILE="+filepath.Join(dir, "config"), "AWS_SHARED_CREDENTIALS_FILE="+filepath.Join(dir, "credentials"), "AWS_ENDPOINT_URL_S3="+srv.URL, "NO_PROXY=127.0.0.1")
	var stderr bytes.Buffer
	cmd.Stderr = &stderr
	err = cmd.Run()
	fmt.Print(stderr.String())
	if err != nil {
		return err
	}
	if !strings.Contains(stderr.String(), "3 deliveries in 180 seconds") {
		return fmt.Errorf("unexpected playback window")
	}
	return nil
}
