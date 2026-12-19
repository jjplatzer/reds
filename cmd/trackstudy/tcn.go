package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"math"
	"os"
	"os/exec"
)

// Six rotation-invariant motion channels, six availability flags,
// elapsed time and a mask token. Never encode a missing reading as a stop.
type sequence [][14]float64

func observations(g *track) sequence {
	points := g.points[:min(len(g.points), 16)]
	rows := make(sequence, len(points))
	var last vector
	var prevDT float64
	for i, p := range points {
		r := &rows[i]
		w, ok := reported(p)
		if ok {
			r[0], r[6] = math.Asinh(w.speed()/30), 1
		}
		if i == 0 {
			continue
		}
		q := points[i-1]
		dt := float64(p.Time-q.Time) / 1000
		v := velocity(q, p)
		r[12] = math.Log1p(dt) / 3
		r[1], r[7] = math.Asinh(v.speed()/30), 1
		if i > 1 {
			mid := (prevDT + dt) / 2
			r[2], r[8] = math.Asinh((v.speed()-last.speed())/mid), 1
			if min(v.speed(), last.speed()) >= 1 {
				r[3], r[9] = math.Asinh(turn(last, v)/3/mid), 1
			}
		}
		if ok {
			r[4], r[10] = math.Asinh((w.speed()-v.speed())/10), 1
			if min(w.speed(), v.speed()) >= 1 {
				r[5], r[11] = turn(v, w)/180, 1
			}
		}
		last, prevDT = v, dt
	}
	return rows
}

type embeddings map[string][][]float64

// A date fold can share the frozen encoder because all references predate
// both review dates. A site fold must exclude that site even in pretraining.
func partition(series map[string]sequence, refs, data []example, exclude string) ([]sequence, []sequence, error) {
	held := map[string]bool{}
	for _, e := range data {
		held[e.id] = true
	}
	var train, query []sequence
	for _, e := range refs {
		if held[e.id] {
			return nil, nil, fmt.Errorf("review case in encoder training pool")
		}
		if e.site != exclude {
			train = append(train, series[e.id])
		}
	}
	if len(train) < 2 {
		return nil, nil, fmt.Errorf("insufficient unlabeled fragments outside %q", exclude)
	}
	for _, e := range data {
		query = append(query, series[e.id])
	}
	return train, query, nil
}
func encode(series map[string]sequence, refs, data []example, exclude string) (embeddings, error) {
	train, query, err := partition(series, refs, data, exclude)
	if err != nil {
		return nil, err
	}
	input, err := json.Marshal([][]sequence{train, query})
	if err != nil {
		return nil, err
	}
	cmd := exec.Command("python3", "-B", "cmd/trackstudy/tcn.py")
	cmd.Stdin = bytes.NewReader(input)
	cmd.Stderr = os.Stderr
	raw, err := cmd.Output()
	if err != nil {
		return nil, fmt.Errorf("training encoder: %w", err)
	}
	var out embeddings
	if err = json.Unmarshal(raw, &out); err != nil {
		return nil, err
	}
	for _, name := range encoderModes {
		if len(out[name]) != len(data) {
			return nil, fmt.Errorf("invalid encoder row count for %s", name)
		}
		for _, v := range out[name] {
			if len(v) != 4 {
				return nil, fmt.Errorf("invalid embedding width")
			}
		}
	}
	fmt.Printf("encoder excluded=%q train=%d query=%d\n", exclude, len(train), len(query))
	return out, nil
}

var encoderModes = []string{"random-17", "random-29", "random-43", "masked-17", "joint-17", "joint-29", "joint-43"}
