// nasr2stars converts FAA NASR CSV archives into compressed STARS JSON resources.
package main

import (
	"encoding/json"
	"errors"
	"flag"
	"fmt"
	"io"
	"net/http"
	"os"
	"sort"
	"strings"
	"time"

	"github.com/klauspost/compress/zstd"
)

type APTCounts struct {
	Airports int `json:"airport_count"`
	Runways  int `json:"runway_count"`
	Ends     int `json:"runway_end_count"`
}

type ATCCounts struct {
	Facilities int `json:"facility_count"`
}

type CDRCounts struct {
	Routes int `json:"route_count"`
}

type result struct {
	Changed       bool   `json:"changed"`
	EffectiveDate string `json:"effective_date"`
	*APTCounts
	*ATCCounts
	*CDRCounts
	Output string `json:"output"`
}

func main() {
	if err := run(os.Args[1:], os.Stdout, os.Stderr); err != nil {
		if errors.Is(err, flag.ErrHelp) {
			return
		}
		fmt.Fprintln(os.Stderr, "nasr2stars:", err)
		os.Exit(1)
	}
}

func run(args []string, stdout, stderr io.Writer) error {
	fs := flag.NewFlagSet("nasr2stars", flag.ContinueOnError)
	fs.SetOutput(stderr)
	product := fs.String("product", "apt", "NASR product: apt, atc or cdr")
	in := fs.String("in", "current", "current, a product CSV ZIP URL, or a local ZIP path (CDR also accepts CSV)")
	out := fs.String("out", "", "output resource (default: resources/geo/apt.json.zst resources/meta/atc.json.zst, or resources/cfp/cdr.json.zst)")
	effectiveDate := fs.String("effective-date", "", "CDR release date YYYY-MM-DD; required for explicit ZIP/CSV input")
	gh := fs.String("github-output", os.Getenv("GITHUB_OUTPUT"), "GitHub Actions output file (defaults to GITHUB_OUTPUT)")
	timeout := fs.Duration("timeout", 2*time.Minute, "timeout per HTTP request")
	if err := fs.Parse(args); err != nil {
		return err
	}
	convert := convertAPT
	defaultOut := "resources/geo/apt.json.zst"
	switch *product {
	case "apt":
	case "atc":
		convert = convertATC
		defaultOut = "resources/meta/atc.json.zst"
	case "cdr":
		defaultOut = "resources/cfp/cdr.json.zst"
	default:
		return fmt.Errorf("unknown product %q: expected apt, atc or cdr", *product)
	}
	// An explicitly empty -out is an error; an omitted flag uses the product default.
	outSet := false
	fs.Visit(func(f *flag.Flag) {
		if f.Name == "out" {
			outSet = true
		}
	})
	if !outSet {
		*out = defaultOut
	}
	if fs.NArg() != 0 || *in == "" || *out == "" || *timeout <= 0 {
		return fmt.Errorf("expected nonempty -in/-out, a positive timeout, and no positional arguments")
	}
	client := &http.Client{Timeout: *timeout}
	input, expectedDate := *in, ""
	if input == "current" {
		var err error
		input, expectedDate, err = discoverCurrent(client, subscriptionURL, *product)
		if err != nil {
			return err
		}
	}
	if *product == "cdr" {
		date := expectedDate
		if date == "" {
			date = *effectiveDate
		}
		if *effectiveDate != "" && date != *effectiveDate {
			return fmt.Errorf("-effective-date disagrees with discovered release")
		}
		if _, err := time.Parse("2006-01-02", date); err != nil {
			return fmt.Errorf("CDR requires -effective-date YYYY-MM-DD for explicit input: %w", err)
		}
		convert = func(raw []byte) ([]byte, result, error) { return convertCDR(raw, date) }
	} else if *effectiveDate != "" {
		return fmt.Errorf("-effective-date is only supported for CDR")
	}
	var raw []byte
	var err error
	if strings.HasPrefix(input, "https://") || strings.HasPrefix(input, "http://") {
		raw, err = fetch(client, input, maxArchiveBytes)
	} else {
		var f *os.File
		f, err = os.Open(input)
		if err == nil {
			raw, err = readLimited(f, maxArchiveBytes)
			f.Close()
		}
	}
	if err != nil {
		return fmt.Errorf("read %s: %w", input, err)
	}
	data, status, err := convert(raw)
	if err != nil {
		return err
	}
	if expectedDate != "" && status.EffectiveDate != expectedDate {
		return fmt.Errorf("current release is %s, but CSV effective date is %s", expectedDate, status.EffectiveDate)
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
		f, err := os.OpenFile(*gh, os.O_WRONLY|os.O_CREATE|os.O_APPEND, 0o600)
		if err != nil {
			return err
		}
		// JSON field names and GitHub step output names are identical.
		encoded, err := json.Marshal(status)
		if err != nil {
			f.Close()
			return err
		}
		var outputs map[string]json.RawMessage
		if err := json.Unmarshal(encoded, &outputs); err != nil {
			f.Close()
			return err
		}
		// Use sorted keys so the output file is reproducible as well.
		keys := make([]string, 0, len(outputs))
		for key := range outputs {
			if key != "output" {
				keys = append(keys, key)
			}
		}
		sort.Strings(keys)
		for _, key := range keys {
			value := string(outputs[key])
			if key == "effective_date" {
				value = status.EffectiveDate
			}
			if _, err = fmt.Fprintf(f, "%s=%s\n", key, value); err != nil {
				break
			}
		}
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
