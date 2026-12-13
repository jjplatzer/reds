package recorder

import (
	"bytes"
	"compress/gzip"
	"encoding/xml"
	"errors"
	"io"
	"os"
	"path/filepath"
	"regexp"
	"slices"
	"strings"

	"github.com/google/uuid"
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

const itwsLimit = 32 << 20

var weatherCode = regexp.MustCompile("^[A-Za-z0-9_-]{1,32}$")
var separators = regexp.MustCompile("[,\\s\\v]+")

func itwsQueue(args []string) ([]*queue, bool, error) {
	drain := len(args) == 1 && args[0] == "--drain"
	if len(args) != 0 && !drain {
		return nil, false, errors.New("usage: itws [--drain]")
	}
	dir, err := required("ITWS_SPOOL")
	if err != nil {
		return nil, false, err
	}
	if !filepath.IsAbs(dir) {
		return nil, false, errors.New("expected absolute ITWS_SPOOL")
	}
	q := &queue{feed: ITWS, Spool: dir, writer: uuid.NewString(), Queue: "offline"}
	if !drain {
		q.Queue, err = required("ITWS_QUEUE")
		if err != nil {
			return nil, false, err
		}
		if err = os.MkdirAll(dir, 0700); err != nil {
			return nil, false, err
		}
	}
	return []*queue{q}, drain, nil
}

func codes(raw string) []string {
	var sites []string
	raw = strings.TrimRight(strings.TrimSpace(raw), ", \t\r\n\v\f")
	for raw != "" {
		code := raw
		if sep := separators.FindStringIndex(raw); sep != nil {
			code, raw = raw[:sep[0]], raw[sep[1]:]
		} else {
			raw = ""
		}
		if !weatherCode.MatchString(code) {
			return nil
		}
		code = strings.ToUpper(code)
		if !slices.Contains(sites, code) {
			if len(sites) == 64 {
				return nil
			}
			sites = append(sites, code)
		}
	}
	slices.Sort(sites)
	return sites
}

// Only the first direct product_header can identify the serving sites.
func product(r io.Reader) []string {
	dec := xml.NewDecoder(r)
	depth := 0
	for {
		tok, err := dec.Token()
		if err != nil {
			return nil
		}
		switch t := tok.(type) {
		case xml.StartElement:
			depth++
			switch depth {
			case 1:
				if t.Name.Local != "itws_msg" {
					return nil
				}
			case 2:
				if t.Name.Local == "product_header" {
					continue
				}
				if dec.Skip() != nil {
					return nil
				}
				depth--
			case 3:
				if t.Name.Local == "product_header_itws_sites" {
					var value string
					if dec.DecodeElement(&value, &t) != nil {
						return nil
					}
					return codes(value)
				}
			}
		case xml.EndElement:
			if depth <= 2 {
				return nil
			}
			depth--
		}
	}
}

func productSites(body any) []string {
	if text, ok := body.(string); ok {
		return product(strings.NewReader(text))
	}
	data := body.([]byte)
	r := bytes.NewReader(data)
	if !bytes.HasPrefix(data, []byte{31, 139}) {
		return product(r)
	}
	gz, err := gzip.NewReader(r)
	if err != nil {
		return nil
	}
	defer gz.Close()
	limited := &io.LimitedReader{R: gz, N: itwsLimit + 1}
	sites := product(limited)
	// Check CRC and expanded length even when the XML header was valid.
	if _, err = io.Copy(io.Discard, limited); err != nil || limited.N == 0 {
		return nil
	}
	return sites
}

func (s *spool) weather(d *delivery, headers sdt.Map) error {
	if headers == nil {
		headers = sdt.Map{}
	}
	sites := productSites(d.Body)
	if len(sites) == 0 {
		fallback, _ := headers["ITWSsite"].(string)
		sites = codes(fallback)
	}
	if len(sites) == 0 {
		sites = []string{"unknown"}
	}
	record := struct {
		metadata
		Headers  sdt.Map  `json:"headers"`
		Sites    []string `json:"sites"`
		Encoding string   `json:"encoding"`
		Body     any      `json:"body"`
	}{d.metadata, headers, sites, d.Encoding, d.Body}
	return s.write(d.Received, sites, record)
}
