package main

import (
	"bufio"
	"fmt"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
	"time"
)

var phaseData map[string][]string

func extra(id string, t float64, state map[string]any, phase string) {
	get := func(key string) float64 {
		if x, ok := state[key].(float64); ok {
			return x
		}
		return -999
	}
	category, _ := state["category"].(string)
	class := 0
	if len(category) == 2 && category[0] == 'A' {
		class, _ = strconv.Atoi(category[1:])
	}
	line := fmt.Sprintln(int64(math.Round(t*1000)), get("track_rate"), get("roll"), get("tas"), get("true_heading"), get("ws"), get("wd"), map[string]int{"climb": 1, "descent": -1}[phase], class)
	phaseData[id] = append(phaseData[id], strings.TrimSpace(line))
}

func phaseWindow(root string, rows []report) error {
	exclude, e := os.ReadFile(os.Getenv("EXCLUDE"))
	if e != nil {
		return e
	}
	for _, id := range strings.Fields(string(exclude)) {
		delete(selected, id)
	}
	for _, id := range sortedKeys(selected) {
		fmt.Fprintln(os.Stderr, "selected", id)
	}
	phaseData = map[string][]string{}
	if e = profile(rows, filepath.Join(root, "traces")); e != nil {
		return e
	}
	observed = [][]report{}
	w := bufio.NewWriter(os.Stdout)
	if e = blocks(rows, false, w); e != nil {
		return e
	}
	return w.Flush()
}

type siteWindow struct {
	site, day, clock, set string
	ms                    int64
}

func windows() []siteWindow {
	var out []siteWindow
	for _, p := range []struct{ day, clock, set, sites string }{
		{"09", "20:20", "train", "A90 C90 I90 MIA N90 NCT PCT SCT"},
		{"10", "15:00", "validation", "A90 C90 N90 SCT"},
		{"11", "22:00", "test", "A80 CVG MIA I90 NCT PCT N90 A90 SCT C90"},
		{"08", "19:00", "replicate", "MIA"},
	} {
		t, e := time.Parse(time.RFC3339, "2026-12-"+p.day+"T"+p.clock+":00Z")
		if e != nil {
			panic(e)
		}
		for _, site := range strings.Fields(p.sites) {
			out = append(out, siteWindow{site, p.day, p.clock, p.set, t.UnixMilli()})
		}
	}
	return out
}
func (s siteWindow) dir(root string) string { return filepath.Join(root, s.site+s.day) }

// Separate processes reset all per-window state. Exclude the whole earlier
// sample (including missing traces) before seeing any later outcomes.
func freeze(root string) error {
	var used strings.Builder
	last := ""
	exe, e := os.Executable()
	if e != nil {
		return e
	}
	for _, s := range windows() {
		dir := s.dir(root)
		exclude := filepath.Join(root, "exclude")
		if last != s.set {
			if e = os.WriteFile(exclude, []byte(used.String()), 0600); e != nil {
				return e
			}
			last = s.set
		}
		cmd := exec.Command(exe, dir, "phase", s.site, "2026-12-"+s.day+"T"+s.clock+":00Z")
		cmd.Env = append(os.Environ(), "EXCLUDE="+exclude)
		log, e := os.Create(dir + "/audit")
		if e != nil {
			return e
		}
		cmd.Stderr = log
		data, e := cmd.Output()
		log.Close()
		if e != nil {
			return fmt.Errorf("%s: %w", dir, e)
		}
		if e = os.WriteFile(dir+"/blocks", data, 0600); e != nil {
			return e
		}
		audit, e := os.ReadFile(dir + "/audit")
		if e != nil {
			return e
		}
		for _, line := range strings.Split(string(audit), "\n") {
			if strings.HasPrefix(line, "selected ") {
				used.WriteString(line[9:] + "\n")
			}
		}
	}
	return nil
}

// Ascertainment by observed gap is exclusively for the coverage audit.
func outages(root string) error {
	for _, s := range windows() {
		dir := s.dir(root)
		observed = nil
		if e := study(dir, "outages", s.site, "2026-12-"+s.day+"T"+s.clock+":00Z"); e != nil {
			return e
		}
		cmd := exec.Command(os.Getenv("SCORER"), dir+"/traces", "0", strconv.FormatInt(s.ms, 10))
		var input strings.Builder
		for _, g := range observed {
			id := address(g[0].address, g[0].address)
			if selected[id] && g[1].stamp-g[0].stamp > 20e6 {
				fmt.Fprintln(&input, id, 0, g[1].receipt/1000, 2)
				fmt.Fprintln(&input, g[0].anchor())
				fmt.Fprintln(&input, g[1].anchor())
			}
		}
		cmd.Stdin = strings.NewReader(input.String())
		out, e := cmd.CombinedOutput()
		if e != nil {
			return e
		}
		for _, line := range strings.Split(string(out), "\n") {
			if strings.HasPrefix(line, "observed ") {
				fmt.Println(s.site, s.day, line)
			}
		}
	}
	return nil
}
