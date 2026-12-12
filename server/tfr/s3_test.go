package main

import (
	"context"
	"crypto/sha256"
	"encoding/base64"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"sync/atomic"
	"testing"
)

// Exercise CLI flags, checksum fields and list pagination against a local S3
// endpoint. All keys and credentials belong to the fixture.
func TestAWSCLIProtocol(t *testing.T) {
	if _, err := exec.LookPath("aws"); err != nil {
		t.Skip("requires AWS CLI v2")
	}
	body := "compressed fixture"
	hash := sha256.Sum256([]byte(body))
	checksum := base64.StdEncoding.EncodeToString(hash[:])
	var puts atomic.Int32
	var corrupt atomic.Bool
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		switch r.Method {
		case http.MethodPut:
			if r.Header.Get("If-None-Match") != "*" || r.Header.Get("X-Amz-Checksum-Sha256") != checksum {
				t.Error("missing conditional PUT or SHA-256")
			}
			if puts.Add(1) > 1 {
				w.WriteHeader(412)
				return
			}
			b, _ := io.ReadAll(r.Body)
			if string(b) != body {
				t.Errorf("unexpected body %q", b)
			}
		case http.MethodHead:
			if r.Header.Get("X-Amz-Checksum-Mode") != "ENABLED" {
				t.Error("missing HEAD checksum mode")
			}
			if !corrupt.Load() {
				w.Header().Set("X-Amz-Checksum-Sha256", checksum)
			}
		case http.MethodGet:
			q := r.URL.Query()
			if q.Get("list-type") == "2" {
				if q.Get("max-keys") != "1" || q.Get("prefix") != archivePrefix+"index/" || q.Get("start-after") != "cursor" {
					t.Error("unbounded or incorrect index lookup", q)
				}
				fmt.Fprint(w, "<ListBucketResult><IsTruncated>false</IsTruncated><Contents><Key>marker</Key></Contents></ListBucketResult>")
				return
			}
			w.Header().Set("X-Amz-Checksum-Sha256", checksum)
			io.WriteString(w, body)
		default:
			t.Error(r.Method)
			w.WriteHeader(405)
		}
	}))
	defer srv.Close()
	for k, v := range map[string]string{"AWS_ENDPOINT_URL_S3": srv.URL, "AWS_REGION": "us-east-1", "AWS_ACCESS_KEY_ID": "fixture", "AWS_SECRET_ACCESS_KEY": "fixture", "AWS_CONFIG_FILE": os.DevNull, "AWS_SHARED_CREDENTIALS_FILE": os.DevNull, "AWS_MAX_ATTEMPTS": "1", "AWS_EC2_METADATA_DISABLED": "true"} {
		t.Setenv(k, v)
	}
	c := s3{"fixture-bucket"}
	ctx := context.Background()
	path := filepath.Join(t.TempDir(), "object")
	if err := os.WriteFile(path, []byte(body), 0600); err != nil {
		t.Fatal(err)
	}
	for i := 0; i < 2; i++ {
		if err := c.put(ctx, "object", path, checksum, true); err != nil {
			t.Fatal(err)
		}
	}
	corrupt.Store(true)
	if err := c.put(ctx, "object", path, checksum, true); err == nil {
		t.Fatal("unverified collision accepted")
	}
	if marker, err := c.first(ctx, "cursor"); err != nil || marker != "marker" {
		t.Fatal(marker, err)
	}
	if err := c.get(ctx, "object", path); err != nil {
		t.Fatal(err)
	}
	b, err := os.ReadFile(path)
	if err != nil || string(b) != body {
		t.Fatal("download failed", err)
	}
}
