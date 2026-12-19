package main

import (
	"encoding/json"
	"fmt"
	"io"
	"os"
	"slices"
	"sort"
)

type judgments struct {
	Segments []struct {
		ID, Revised string
		Original    annotation
	}
	Associations []struct{ From, To, Decision string }
}

// Use links for blocking dependent cases only. One vote per physical-source
// hypothesis prevents a long chain dominating a small training set.
func (j judgments) labeled(samples []example, prior map[string]annotation) ([]example, error) {
	parent := map[string]string{}
	root := func(id string) string {
		for parent[id] != "" {
			id = parent[id]
		}
		return id
	}
	for _, a := range j.Associations {
		if a.Decision == "Same" {
			x, y := root(a.From), root(a.To)
			if x != y {
				parent[x] = y
			}
		}
	}
	for _, a := range j.Associations {
		if a.Decision == "Different" && root(a.From) == root(a.To) {
			return nil, fmt.Errorf("conflicting link %s", a.From)
		}
	}
	revised := map[string]string{}
	for _, s := range j.Segments {
		p, ok := prior[s.ID]
		if !ok || s.Original.Label != p.Label {
			return nil, fmt.Errorf("unmatched prior %s", s.ID)
		}
		if _, ok := revised[s.ID]; ok {
			return nil, fmt.Errorf("duplicate revision %s", s.ID)
		}
		revised[s.ID] = s.Revised
	}
	sort.Slice(samples, func(i, k int) bool { return samples[i].id < samples[k].id })
	selected := map[string]example{}
	var out []example
	for _, s := range samples {
		name := revised[s.id]
		if name == "" {
			name = prior[s.id].Label
		}
		switch name {
		case "Aircraft":
			s.label = 1
		case "Clutter":
			s.label = 0
		case "Vehicle", "Uncertain":
			continue
		default:
			return nil, fmt.Errorf("missing label %s", s.id)
		}
		id := root(s.id)
		if other, ok := selected[id]; ok {
			if other.label != s.label || other.site != s.site || other.day != s.day {
				return nil, fmt.Errorf("inconsistent group %s", id)
			}
			continue
		}
		selected[id] = s
		out = append(out, s)
	}
	return out, nil
}

func classify(in io.Reader, priorFile, reviewFile, mode string) error {
	pu := mode == "pu"
	var series map[string]sequence
	if mode == "tcn" {
		series = make(map[string]sequence)
	}
	raw, err := os.ReadFile(reviewFile)
	if err != nil {
		return err
	}
	var review judgments
	if err = json.Unmarshal(raw, &review); err != nil {
		return err
	}
	var prior []annotation
	raw, err = os.ReadFile(priorFile)
	if err != nil {
		return err
	}
	if err = json.Unmarshal(raw, &prior); err != nil {
		return err
	}
	lookup := map[string]annotation{}
	for _, a := range prior {
		if _, ok := lookup[a.ID]; ok {
			return fmt.Errorf("duplicate prior %s", a.ID)
		}
		lookup[a.ID] = a
	}
	var samples, refs, positives []example
	var reviewed []*track
	short := map[string]example{}
	n := 0
	err = windows(in, func(tracks []*track) error {
		n++
		gr := makeGraph(tracks)
		for _, g := range tracks {
			if pu && g.identified() {
				if p, ok := positiveFragment(g); ok {
					positives = append(positives, p)
				}
			}
			if !g.anonymous || g.conflict || len(g.points) < 2 {
				continue
			}
			if series != nil {
				series[g.id()] = observations(g)
			}
			if a, ok := lookup[g.id()]; ok {
				if !g.first.New || g.drop == 0 || !slices.Equal(a.Points, coords(g)) {
					return fmt.Errorf("changed generation %s", g.id())
				}
				samples = append(samples, features(g, gr))
				reviewed = append(reviewed, g)
				if pu {
					short[g.id()] = motion(g)
				}
			} else if pu {
				refs = append(refs, motion(g))
			} else {
				refs = append(refs, features(g, gr))
			}
		}
		return nil
	})
	if err != nil {
		return err
	}
	if len(samples) == 0 || len(samples) != len(prior) {
		return fmt.Errorf("matched %d of %d priors", len(samples), len(prior))
	}
	if mode == "classify" {
		geo, err := locations(reviewed)
		if err != nil {
			return err
		}
		for i, g := range reviewed {
			samples[i].domain = domainFeatures(g, geo[i])
		}
	}
	data, err := review.labeled(samples, lookup)
	if err != nil {
		return err
	}
	if len(data) == 0 {
		return fmt.Errorf("no binary labels")
	}
	first := samples[0].day
	for _, s := range samples {
		first = min(first, s.day)
	}
	refs = slices.DeleteFunc(refs, func(r example) bool { return r.day >= first })
	if len(refs) == 0 {
		return fmt.Errorf("supply earlier unlabeled windows")
	}
	bySite := map[string]int{}
	for _, r := range refs {
		bySite[r.site]++
	}
	fmt.Printf("%d windows, %d reviewed, %d binary groups, %d earlier unlabeled fragments %v\n", n, len(samples), len(data), len(refs), bySite)
	if pu {
		return evaluatePU(data, refs, positives, first, short)
	}
	return evaluate(data, refs, series)
}
