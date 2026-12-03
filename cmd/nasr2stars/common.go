package main

import (
	"archive/zip"
	"bytes"
	"encoding/csv"
	"fmt"
	"html"
	"io"
	"math"
	"net/http"
	"net/url"
	"os"
	"path"
	"path/filepath"
	"regexp"
	"strconv"
	"strings"
	"time"
	"unicode/utf8"
)

const subscriptionURL = "https://www.faa.gov/air_traffic/flight_info/aeronav/aero_data/NASR_Subscription/"
const maxArchiveBytes = 64 << 20
const maxTableBytes = 128 << 20

type record map[string]any
type field struct {
	source, name string
	number       bool
}

func readLimited(r io.Reader, limit int64) ([]byte, error) {
	data, err := io.ReadAll(io.LimitReader(r, limit+1))
	if err != nil {
		return nil, err
	}
	if int64(len(data)) > limit {
		return nil, fmt.Errorf("input exceeds %d bytes", limit)
	}
	return data, nil
}

func fetch(client *http.Client, address string, limit int64) ([]byte, error) {
	req, err := http.NewRequest(http.MethodGet, address, nil)
	if err != nil {
		return nil, err
	}
	req.Header.Set("User-Agent", "stars-nasr2stars/1")
	// FAA downloads can intermittently return 503. GET is idempotent; retry
	// transport failures, rate limits and server failures with bounded waits.
	for attempt := 0; attempt < 3; attempt++ {
		if attempt > 0 {
			time.Sleep(time.Duration(attempt) * time.Second)
		}
		resp, requestErr := client.Do(req)
		if requestErr != nil {
			err = requestErr
			continue
		}
		if resp.StatusCode == http.StatusOK {
			data, readErr := readLimited(resp.Body, limit)
			resp.Body.Close()
			return data, readErr
		}
		resp.Body.Close()
		err = fmt.Errorf("GET %s: HTTP %d", address, resp.StatusCode)
		if resp.StatusCode != http.StatusTooManyRequests && resp.StatusCode < 500 {
			return nil, err
		}
	}
	return nil, err
}

var currentSection = regexp.MustCompile(`(?is)<h2\b[^>]*>\s*Current\s*</h2>(.*?)(?:<h2\b|$)`)
var hrefs = regexp.MustCompile(`(?is)\bhref\s*=\s*["']([^"']+)["']`)

func findLink(base, text string, accept func(*url.URL) bool) (string, error) {
	b, err := url.Parse(base)
	if err != nil {
		return "", err
	}
	found := ""
	for _, m := range hrefs.FindAllStringSubmatch(text, -1) {
		u, err := url.Parse(html.UnescapeString(m[1]))
		if err != nil {
			continue
		}
		u = b.ResolveReference(u)
		if (u.Scheme == "https" || u.Scheme == "http") && accept(u) {
			if found != "" && found != u.String() {
				return "", fmt.Errorf("ambiguous download links on %s", base)
			}
			found = u.String()
		}
	}
	if found == "" {
		return "", fmt.Errorf("required link not found on %s; FAA page layout may have changed", base)
	}
	return found, nil
}

func discoverCurrent(client *http.Client, index, product string) (string, string, error) {
	page, err := fetch(client, index, 4<<20)
	if err != nil {
		return "", "", err
	}
	section := currentSection.FindStringSubmatch(string(page))
	if len(section) != 2 {
		return "", "", fmt.Errorf("FAA Current section not found on %s", index)
	}
	release, err := findLink(index, section[1], func(u *url.URL) bool {
		_, err := time.Parse("2006-01-02", path.Base(strings.TrimRight(u.Path, "/")))
		return err == nil
	})
	if err != nil {
		return "", "", err
	}
	u, _ := url.Parse(release)
	date := path.Base(strings.TrimRight(u.Path, "/"))
	// FAA relative links on a dated subscription page use a directory base.
	u.Path = strings.TrimRight(u.Path, "/") + "/"
	page, err = fetch(client, u.String(), 4<<20)
	if err != nil {
		return "", "", err
	}
	archive, err := findLink(u.String(), string(page), func(u *url.URL) bool {
		return strings.HasSuffix(strings.ToUpper(u.Path), "_"+strings.ToUpper(product)+"_CSV.ZIP")
	})
	return archive, date, err
}

type table struct {
	name    string
	columns map[string]int
	rows    [][]string
}

func (t table) value(row []string, name string) string { return row[t.columns[name]] }

func readTable(z *zip.Reader, name string, fields []field, keys []string) (table, error) {
	t := table{name: name, columns: make(map[string]int)}
	var file *zip.File
	for _, f := range z.File {
		if strings.EqualFold(path.Base(f.Name), name) && !strings.Contains(f.Name, "__MACOSX/") {
			if file != nil {
				return t, fmt.Errorf("duplicate table %s in ZIP", name)
			}
			file = f
		}
	}
	if file == nil {
		return t, fmt.Errorf("missing table %s", name)
	}
	if file.UncompressedSize64 > maxTableBytes {
		return t, fmt.Errorf("%s exceeds size limit", name)
	}
	r, err := file.Open()
	if err != nil {
		return t, err
	}
	raw, err := readLimited(r, maxTableBytes)
	r.Close()
	if err != nil {
		return t, fmt.Errorf("%s: %w", name, err)
	}
	return parseTable(raw, name, fields, keys)
}

func parseTable(raw []byte, name string, fields []field, keys []string) (table, error) {
	t := table{name: name, columns: make(map[string]int)}
	raw = bytes.TrimPrefix(raw, []byte{0xef, 0xbb, 0xbf})
	if !utf8.Valid(raw) {
		return t, fmt.Errorf("%s: invalid UTF-8", name)
	}
	csvReader := csv.NewReader(bytes.NewReader(raw))
	header, err := csvReader.Read()
	if err != nil {
		return t, fmt.Errorf("%s header: %w", name, err)
	}
	for i, col := range header {
		col = strings.TrimSpace(col)
		if _, exists := t.columns[col]; exists || col == "" {
			return t, fmt.Errorf("%s: empty or duplicate column %q", name, col)
		}
		t.columns[col] = i
	}
	required := append([]string{}, keys...)
	for _, f := range fields {
		required = append(required, f.source)
	}
	for _, col := range required {
		if _, exists := t.columns[col]; !exists {
			return t, fmt.Errorf("%s: missing column %s", name, col)
		}
	}
	t.rows, err = csvReader.ReadAll()
	if err != nil {
		return t, fmt.Errorf("%s: %w", name, err)
	}
	for _, row := range t.rows {
		for i := range row {
			row[i] = strings.TrimSpace(row[i])
		}
	}
	return t, nil
}

func project(t table, row []string, fields []field) (record, error) {
	dst := make(record)
	for _, f := range fields {
		text := t.value(row, f.source)
		dst[f.name] = nil
		if text == "" {
			continue
		}
		if !f.number {
			dst[f.name] = text
			continue
		}
		n, err := strconv.ParseFloat(text, 64)
		if err != nil || math.IsNaN(n) || math.IsInf(n, 0) {
			return nil, fmt.Errorf("%s: invalid number %q", f.source, text)
		}
		if strings.HasSuffix(f.name, "latitude_deg") && (n < -90 || n > 90) {
			return nil, fmt.Errorf("%s: latitude outside [-90,90]", f.source)
		}
		if strings.HasSuffix(f.name, "longitude_deg") && (n < -180 || n > 180) {
			return nil, fmt.Errorf("%s: longitude outside [-180,180]", f.source)
		}
		dst[f.name] = n
	}
	return dst, nil
}

func writeIfChanged(name string, data []byte) (bool, error) {
	old, err := os.ReadFile(name)
	if err == nil && bytes.Equal(old, data) {
		return false, nil
	}
	if err != nil && !os.IsNotExist(err) {
		return false, err
	}
	if err := os.MkdirAll(filepath.Dir(name), 0o755); err != nil {
		return false, err
	}
	f, err := os.CreateTemp(filepath.Dir(name), ".nasr2stars-*")
	if err != nil {
		return false, err
	}
	defer os.Remove(f.Name())
	defer f.Close()
	if _, err := f.Write(data); err != nil {
		return false, err
	}
	if err := f.Chmod(0o644); err != nil {
		return false, err
	}
	if err := f.Close(); err != nil {
		return false, err
	}
	if err := os.Rename(f.Name(), name); err != nil {
		return false, err
	}
	return true, nil
}
