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

const faaBase = "https://www.faa.gov/air_traffic/publications/atpubs/cnt_html/"

var (
	faaRow     = regexp.MustCompile(`(?s)<tr class="row">.*?</tr>`)
	identifier = regexp.MustCompile(`^[A-Z]{3}$`)
	specialID  = regexp.MustCompile(`^[A-Z]{4,5}$`)
	spoken     = regexp.MustCompile(`^[A-Z][A-Z0-9 '-]*$`)
	alphabet   = strings.Fields("ALPHA BRAVO CHARLIE DELTA ECHO FOXTROT GOLF HOTEL INDIA JULIETT KILO LIMA MIKE NOVEMBER OSCAR PAPA QUEBEC ROMEO SIERRA TANGO UNIFORM VICTOR WHISKY X-RAY YANKEE ZULU")
)

func phonetic(id string) string {
	return alphabet[id[0]-'A'] + " " + alphabet[id[1]-'A'] + " " + alphabet[id[2]-'A']
}

type assignments struct {
	names      map[string]string
	unassigned map[string]bool
}

func parseFAA(page []byte, section int) (assignments, error) {
	a := assignments{map[string]string{}, map[string]bool{}}
	// Section 1 is ordered by operator, Section 4 by telephony.
	columns := `1__[a-z]+__entry__([34])`
	first := "3"
	if section == 4 {
		columns = `4__entry__([12])`
		first = "1"
	}
	cell := regexp.MustCompile(`<td class="entry" headers="chap3_section_` + columns + `">(?:<p class="p">([^<]*)</p>)?</td>`)
	rows := 0
	for _, row := range faaRow.FindAll(page, -1) {
		if !bytes.Contains(row, []byte("<td")) {
			continue
		}
		rows++
		cells := cell.FindAllSubmatch(row, -1)
		if bytes.Count(row, []byte("<td")) != 4 || len(cells) != 2 || string(cells[0][1]) != first || bytes.Equal(cells[0][1], cells[1][1]) {
			return a, fmt.Errorf("unexpected FAA row %d in section %d", rows, section)
		}
		name := strings.Join(strings.Fields(html.UnescapeString(string(cells[0][2]))), " ")
		id := string(cells[1][2])
		if name != "" && !spoken.MatchString(name) {
			return a, fmt.Errorf("invalid telephony %q", name)
		}
		if section == 1 && (id == "..." || id == "--") && name != "" {
			a.unassigned[name] = true
			continue
		}
		if section == 1 && !identifier.MatchString(id) || section == 4 && (!specialID.MatchString(id) || name == "") {
			return a, fmt.Errorf("invalid assignment %q / %q", id, name)
		}
		if _, ok := a.names[id]; ok {
			return a, fmt.Errorf("duplicate identifier %s", id)
		}
		a.names[id] = name
	}
	if rows == 0 || 4*rows != bytes.Count(page, []byte("<td")) || !bytes.Contains(page, []byte("</html>")) {
		return a, fmt.Errorf("incomplete FAA table")
	}
	return a, nil
}

func source(dir string, section int) ([]byte, error) {
	file := fmt.Sprintf("chap3_section_%d.html", section)
	if dir != "" {
		return os.ReadFile(filepath.Join(dir, file))
	}
	faaURL := faaBase + file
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

func encode(a, special assignments) ([]byte, int, error) {
	var ids, unassigned []string
	var initials [26]bool
	for id := range a.names {
		ids = append(ids, id)
		initials[id[0]-'A'] = true
	}
	for i, ok := range initials {
		if !ok {
			return nil, 0, fmt.Errorf("missing letter %c", 'A'+i)
		}
	}
	for id := range special.names {
		ids = append(ids, id)
	}
	for name := range a.unassigned {
		unassigned = append(unassigned, name)
	}
	sort.Strings(ids)
	sort.Strings(unassigned)
	var out bytes.Buffer
	writer := csv.NewWriter(&out)
	writer.Write([]string{"identifier", "telephony"})
	generated := 0
	for _, id := range ids {
		name, ok := a.names[id]
		if !ok {
			name = special.names[id]
		} else if name == "" {
			name = phonetic(id)
			generated++
		}
		writer.Write([]string{id, name})
	}
	for _, name := range unassigned {
		writer.Write([]string{"", name})
	}
	writer.Flush()
	return out.Bytes(), generated, writer.Error()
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
	input := flag.String("input", "", "directory with saved FAA chap3_section_1.html and chap3_section_4.html")
	out := flag.String("out", "resources/meta/callsigns.csv.zst", "output CSV, compressed if the name ends in .zst")
	flag.Parse()
	load := func(section int) assignments {
		page, err := source(*input, section)
		if err != nil {
			log.Fatal(err)
		}
		a, err := parseFAA(page, section)
		if err != nil {
			log.Fatal(err)
		}
		return a
	}
	a, special := load(1), load(4)
	// Section 4 supplies identifiers for some name-only entries in Section 1.
	for _, name := range special.names {
		delete(a.unassigned, name)
	}
	data, generated, err := encode(a, special)
	if err != nil {
		log.Fatal(err)
	}
	if len(a.names)-generated < 5500 || len(special.names) < 20 {
		log.Fatal("incomplete assignments, refusing to replace catalogue")
	}
	if err := save(*out, data); err != nil {
		log.Fatal(err)
	}
	fmt.Printf("%d three-letter assignments (%d phonetic), %d special, %d name-only\n", len(a.names), generated, len(special.names), len(a.unassigned))
}
