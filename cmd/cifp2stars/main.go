// cifp2stars preserves the FAA FAACIFP18 file as a single Zstandard resource.
package main

import (
	"archive/zip"
	"bufio"
	"bytes"
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"html"
	"io"
	"net/http"
	"net/url"
	"os"
	"path"
	"regexp"
	"strings"
	"time"

	"github.com/klauspost/compress/zstd"
)

const indexURL = "https://www.faa.gov/air_traffic/flight_info/aeronav/digital_products/cifp/download/"
const maxArchiveBytes = 64 << 20
const maxDataBytes = 256 << 20

var rows = regexp.MustCompile(`(?is)<tr\b[^>]*>(.*?)</tr>`)
var cells = regexp.MustCompile(`(?is)<td\b[^>]*>(.*?)</td>`)
var links = regexp.MustCompile(`(?is)href\s*=\s*["']([^"']+)["']`)
var zipName = regexp.MustCompile(`(?i)^CIFP_(\d{6})\.zip$`)
var tags = regexp.MustCompile(`<[^>]+>`)
var headerDate = regexp.MustCompile(`\bEFFECTIVE\s+(\d{2} [A-Z]{3} \d{4})\b`)

type result struct {
	Changed       bool   `json:"changed"`
	EffectiveDate string `json:"effective_date"`
	Records       int    `json:"record_count"`
	Output        string `json:"output"`
}

// Use the published validity interval, not the newest link or a guessed cycle.
func discover(page []byte, base string, now time.Time) (string, string, error) {
	origin, err := url.Parse(base)
	if err != nil {
		return "", "", err
	}
	selected, date := "", ""
	for _, row := range rows.FindAllSubmatch(page, -1) {
		cols := cells.FindAllSubmatch(row[1], -1)
		if len(cols) != 3 {
			continue
		}
		for _, link := range links.FindAllSubmatch(cols[0][1], -1) {
			u, err := url.Parse(html.UnescapeString(string(link[1])))
			if err != nil {
				continue
			}
			u = origin.ResolveReference(u)
			name := zipName.FindStringSubmatch(path.Base(u.Path))
			if name == nil {
				continue
			}
			if u.Scheme != "https" && u.Scheme != "http" {
				continue
			}
			parse := func(raw []byte) (time.Time, error) {
				return time.Parse("Jan 2, 2006", strings.TrimSpace(html.UnescapeString(tags.ReplaceAllString(string(raw), ""))))
			}
			start, e1 := parse(cols[1][1])
			end, e2 := parse(cols[2][1])
			named, e3 := time.Parse("060102", name[1])
			if e1 != nil || e2 != nil || e3 != nil || !start.Equal(named) || !end.After(start) {
				return "", "", fmt.Errorf("invalid CIFP release dates for %s", u)
			}
			if now.Before(start) || !now.Before(end) {
				continue
			}
			if selected != "" && selected != u.String() {
				return "", "", fmt.Errorf("ambiguous current CIFP releases")
			}
			selected, date = u.String(), start.Format("2006-01-02")
		}
	}
	if selected == "" {
		return "", "", fmt.Errorf("no currently effective CIFP release found; check FAA availability or use -in")
	}
	return selected, date, nil
}

func extract(raw []byte) ([]byte, result, error) {
	var status result
	z, err := zip.NewReader(bytes.NewReader(raw), int64(len(raw)))
	if err != nil {
		return nil, status, err
	}
	var member *zip.File
	for _, f := range z.File {
		if strings.Contains(f.Name, "__MACOSX/") || path.Base(f.Name) != "FAACIFP18" || f.FileInfo().IsDir() {
			continue
		}
		if member != nil {
			return nil, status, fmt.Errorf("duplicate FAACIFP18 members")
		}
		member = f
	}
	if member == nil {
		return nil, status, fmt.Errorf("missing FAACIFP18")
	}
	if member.UncompressedSize64 > maxDataBytes {
		return nil, status, fmt.Errorf("FAACIFP18 exceeds size limit")
	}
	r, err := member.Open()
	if err != nil {
		return nil, status, err
	}
	data, err := readLimited(r, maxDataBytes)
	r.Close()
	if err != nil {
		return nil, status, err
	}
	scanner := bufio.NewScanner(bytes.NewReader(data))
	lineNo := 0
	for scanner.Scan() {
		lineNo++
		line := scanner.Bytes()
		if len(line) != 132 {
			return nil, status, fmt.Errorf("line %d: expected 132 bytes, got %d", lineNo, len(line))
		}
		for _, c := range line {
			if c < 32 || c > 126 {
				return nil, status, fmt.Errorf("line %d: non-ASCII record", lineNo)
			}
		}
		if bytes.HasPrefix(line, []byte("HDR")) {
			if bytes.HasPrefix(line, []byte("HDR04")) {
				m := headerDate.FindSubmatch(line)
				if m == nil || status.EffectiveDate != "" {
					return nil, status, fmt.Errorf("missing or duplicate header effective date")
				}
				d, err := time.Parse("02 Jan 2006", string(m[1]))
				if err != nil {
					return nil, status, err
				}
				status.EffectiveDate = d.Format("2006-01-02")
			}
		} else {
			if line[0] != 'S' && line[0] != 'T' {
				return nil, status, fmt.Errorf("line %d: invalid record type", lineNo)
			}
			status.Records++
		}
	}
	if err := scanner.Err(); err != nil {
		return nil, status, err
	}
	if status.EffectiveDate == "" || status.Records == 0 {
		return nil, status, fmt.Errorf("missing effective date or empty CIFP dataset")
	}
	return data, status, nil
}

func run(args []string, stdout, stderr io.Writer) error {
	fs := flag.NewFlagSet("cifp2stars", flag.ContinueOnError)
	fs.SetOutput(stderr)
	in := fs.String("in", "current", "current, a CIFP ZIP URL, or local ZIP path")
	out := fs.String("out", "resources/cfp/cifp.zst", "output resource")
	gh := fs.String("github-output", os.Getenv("GITHUB_OUTPUT"), "GitHub Actions output file")
	timeout := fs.Duration("timeout", 2*time.Minute, "timeout per HTTP request")
	if err := fs.Parse(args); err != nil {
		return err
	}
	if fs.NArg() != 0 || *in == "" || *out == "" || *timeout <= 0 {
		return fmt.Errorf("expected nonempty -in/-out, positive timeout, and no positional arguments")
	}
	client := &http.Client{Timeout: *timeout}
	input, expected := *in, ""
	if input == "current" {
		page, err := fetch(client, indexURL, 4<<20)
		if err != nil {
			return err
		}
		input, expected, err = discover(page, indexURL, time.Now().UTC())
		if err != nil {
			return err
		}
	}
	var raw []byte
	var err error
	if strings.HasPrefix(input, "https://") || strings.HasPrefix(input, "http://") {
		raw, err = fetch(client, input, maxArchiveBytes)
	} else {
		f, e := os.Open(input)
		if e != nil {
			return e
		}
		raw, err = readLimited(f, maxArchiveBytes)
		f.Close()
	}
	if err != nil {
		return err
	}
	data, status, err := extract(raw)
	if err != nil {
		return err
	}
	if expected != "" && status.EffectiveDate != expected {
		return fmt.Errorf("release date %s disagrees with CIFP header %s", expected, status.EffectiveDate)
	}
	encoder, err := zstd.NewWriter(nil, zstd.WithEncoderLevel(zstd.SpeedBetterCompression), zstd.WithEncoderConcurrency(1))
	if err != nil {
		return err
	}
	compressed := encoder.EncodeAll(data, nil)
	encoder.Close()
	status.Changed, err = writeIfChanged(*out, compressed)
	if err != nil {
		return err
	}
	status.Output = *out
	if *gh != "" {
		f, err := os.OpenFile(*gh, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0600)
		if err != nil {
			return err
		}
		_, err = fmt.Fprintf(f, "changed=%t\neffective_date=%s\nrecord_count=%d\n", status.Changed, status.EffectiveDate, status.Records)
		closeErr := f.Close()
		if err != nil {
			return err
		}
		if closeErr != nil {
			return closeErr
		}
	}
	return json.NewEncoder(stdout).Encode(status)
}
func main() {
	if err := run(os.Args[1:], os.Stdout, os.Stderr); err != nil {
		if errors.Is(err, flag.ErrHelp) {
			return
		}
		fmt.Fprintln(os.Stderr, "cifp2stars:", err)
		os.Exit(1)
	}
}
