// Command callsigns builds REDS' offline telephony dictionary from FAA JO 7340.2.
package main

import (
	"bytes"
	"encoding/csv"
	"flag"
	"fmt"
	"html"
	"io"
	"log"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"sort"
	"strings"
	"time"

	"github.com/klauspost/compress/zstd"
)

const faaURL = "https://www.faa.gov/air_traffic/publications/atpubs/cnt_html/chap3_section_3.html"

var (
	// Match the identifier and telephony columns explicitly. A missing cell
	// must never shift the remaining assignments by one row.
	faaRow     = regexp.MustCompile(`(?s)<tr class="row">.*?</tr>`)
	faaCell    = regexp.MustCompile(`<td class="entry" headers="chap3_section_3__[a-z]__entry__([14])">(?:<p class="p">([^<]*)</p>)?</td>`)
	identifier = regexp.MustCompile(`^[A-Z]{3}$`)
	spoken     = regexp.MustCompile(`^[A-Z][A-Z0-9 '-]*$`)
)

type assignments map[string]string

func (a assignments) add(id, name string) error {
	name = strings.Join(strings.Fields(html.UnescapeString(name)), " ")
	if !identifier.MatchString(id) || (name != "" && !spoken.MatchString(name)) {
		return fmt.Errorf("invalid assignment %q / %q", id, name)
	}
	if _, ok := a[id]; ok {
		return fmt.Errorf("duplicate identifier %s", id)
	}
	a[id] = name
	return nil
}

func parseFAA(page []byte) (assignments, error) {
	a := assignments{}
	for _, row := range faaRow.FindAll(page, -1) {
		if !bytes.Contains(row, []byte("<td")) {
			continue
		}
		cells := faaCell.FindAllSubmatch(row, -1)
		if bytes.Count(row, []byte("<td")) != 4 || len(cells) != 2 || string(cells[0][1]) != "1" || string(cells[1][1]) != "4" {
			return nil, fmt.Errorf("unexpected FAA row after %d assignments", len(a))
		}
		if err := a.add(string(cells[0][2]), string(cells[1][2])); err != nil {
			return nil, err
		}
	}
	if len(a) == 0 || 4*len(a) != bytes.Count(page, []byte(`<td`)) || !bytes.Contains(page, []byte("</html>")) {
		return nil, fmt.Errorf("incomplete FAA table")
	}
	return a, nil
}

func source(file string) ([]byte, error) {
	if file != "" {
		return os.ReadFile(file)
	}
	client := http.Client{Timeout: 30 * time.Second}
	response, err := client.Get(faaURL)
	if err != nil {
		return nil, err
	}
	defer response.Body.Close()
	if response.StatusCode != http.StatusOK {
		return nil, fmt.Errorf("%s: %s", faaURL, response.Status)
	}
	const limit = 8 << 20
	data, err := io.ReadAll(io.LimitReader(response.Body, limit+1))
	if len(data) > limit {
		return nil, fmt.Errorf("%s exceeds 8 MiB", faaURL)
	}
	return data, err
}

func encode(a assignments) ([]byte, int, error) {
	var ids []string
	var initials [26]bool
	for id, name := range a {
		if name != "" {
			ids = append(ids, id)
			initials[id[0]-'A'] = true
		}
	}
	sort.Strings(ids)
	var out bytes.Buffer
	writer := csv.NewWriter(&out)
	writer.Write([]string{"icao", "telephony"})
	for _, id := range ids {
		writer.Write([]string{id, a[id]})
	}
	writer.Flush()
	for i, ok := range initials {
		if !ok {
			return nil, 0, fmt.Errorf("missing letter %c", 'A'+i)
		}
	}
	return out.Bytes(), len(ids), writer.Error()
}

func save(path string, data []byte) error {
	if strings.HasSuffix(path, ".zst") {
		encoder, err := zstd.NewWriter(nil, zstd.WithEncoderConcurrency(1))
		if err != nil {
			return err
		}
		data = encoder.EncodeAll(data, nil)
		encoder.Close()
	}
	f, err := os.CreateTemp(filepath.Dir(path), ".callsigns-*")
	if err != nil {
		return err
	}
	defer os.Remove(f.Name())
	if _, err = f.Write(data); err == nil {
		err = f.Chmod(0644)
	}
	if closeErr := f.Close(); err == nil {
		err = closeErr
	}
	if err != nil {
		return err
	}
	return os.Rename(f.Name(), path)
}

func main() {
	input := flag.String("input", "", "read a saved FAA Chapter 3 Section 3 HTML file instead of downloading")
	out := flag.String("out", "resources/meta/callsigns.csv.zst", "output CSV, compressed if the name ends in .zst")
	flag.Parse()
	page, err := source(*input)
	if err != nil {
		log.Fatal(err)
	}
	a, err := parseFAA(page)
	if err != nil {
		log.Fatal(err)
	}
	data, count, err := encode(a)
	if err != nil {
		log.Fatal(err)
	}
	if count < 5500 {
		log.Fatalf("only %d spoken designators, refusing to replace catalogue", count)
	}
	if err := save(*out, data); err != nil {
		log.Fatal(err)
	}
	fmt.Printf("%d assignments, %d spoken, %d without telephony\n", len(a), count, len(a)-count)
}
