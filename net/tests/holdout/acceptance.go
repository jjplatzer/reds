package main

import (
	"bufio"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

type timing struct {
	total, display, fits            int
	fit, bytes, peak, prior, cached float64
}

// The calibrated coefficient file is produced by phase two, never fitted
// on acceptance windows. A missing path contributes only to coverage.
func accept(root, coeff string) error {
	groups := map[string]*phaseSummary{}
	times := map[string]*timing{}
	for _, day := range []string{"06", "07", "12"} {
		sites := "A90 C90 I90 MIA N90 NCT PCT SCT"
		if day == "12" {
			sites = "A80 CVG"
		}
		stamp := map[string]string{"06": "23:55", "07": "21:00", "12": "23:00"}[day]
		t, err := time.Parse(time.RFC3339, "2026-12-"+day+"T"+stamp+":00Z")
		if err != nil {
			return err
		}
		for _, site := range strings.Fields(sites) {
			dir := filepath.Join(root, site+day)
			cmd := exec.Command(os.Getenv("SCORER"), dir+"/traces", "0", strconv.FormatInt(t.UnixMilli(), 10), coeff, "accept")
			input, e := os.Open(dir + "/blocks")
			if e != nil {
				return e
			}
			cmd.Stdin = input
			pipe, e := cmd.StdoutPipe()
			if e != nil {
				input.Close()
				return e
			}
			e = cmd.Start()
			input.Close()
			if e != nil {
				return e
			}
			var id, band string
			var first, used bool
			var keys []string
			scanner := bufio.NewScanner(pipe)
			for scanner.Scan() {
				f := strings.Fields(scanner.Text())
				if len(f) == 10 && f[0] == "B" {
					id, band = f[1], f[2]
					first = true
					used = f[4] == "1"
					keys = []string{day + "-" + band}
					if day != "12" {
						keys = append(keys, "independent-"+band)
					}
					for _, key := range keys {
						if times[key] == nil {
							times[key] = &timing{}
						}
						s := times[key]
						s.total++
						if f[3] == "1" {
							s.display++
						}
						if used {
							s.fits++
							s.fit += numberField(f[5])
							size := numberField(f[6])
							s.bytes += size
							s.peak = max(s.peak, size)
							s.prior += numberField(f[7])
							s.cached += numberField(f[8])
						}
					}
					continue
				}
				if len(f) != 25 || f[0] != "P" || len(keys) == 0 {
					pipe.Close()
					cmd.Wait()
					return fmt.Errorf("invalid acceptance record")
				}
				for _, key := range keys {
					for _, support := range []string{"displayed", "common"} {
						if support == "common" && !used {
							continue
						}
						for i, model := range []string{"existing", "candidate", "ridge", "selected"} {
							name := key + "," + support + "," + model
							if groups[name] == nil {
								groups[name] = &phaseSummary{}
							}
							g := groups[name]
							v := make([]float64, 7)
							if used {
								v[0] = 1
							}
							for j := 1; j <= 6; j++ {
								v[j] = numberField(f[i*6+j])
							}
							ref := numberField(f[1])
							if model == "ridge" {
								ref = numberField(f[19])
							}
							g.add(id, first, v, ref)
							if first && v[6] >= 0 {
								g.jump += v[6]
								g.count++
							}
						}
					}
				}
				first = false
			}
			pipe.Close()
			if e = cmd.Wait(); e != nil {
				return e
			}
			if e = scanner.Err(); e != nil {
				return e
			}
		}
	}
	fmt.Fprintln(os.Stderr, "day-band total displayed fits fit_ns mean_bytes peak_bytes old_ns cached_ns")
	for _, key := range sortedKeys(times) {
		s := times[key]
		n := float64(s.fits)
		fmt.Fprintln(os.Stderr, key, s.total, s.display, s.fits, s.fit/n, s.bytes/n, s.peak, s.prior/n, s.cached/n)
	}
	fmt.Println("day-band,support,model,jump,blocks,fits,points,aircraft,mae,rmse,median,p95,p99,along,cross,velocity,roughness,gain,low,high")
	for _, key := range sortedKeys(groups) {
		g := groups[key]
		g.print(fmt.Sprintf("%s,%.3f", key, g.jump/float64(g.count)))
	}
	return nil
}
