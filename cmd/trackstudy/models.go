package main

import (
	"bufio"
	"fmt"
	"math"
	"os"
	"os/exec"
	"path/filepath"
	"slices"
)

func sigmoid(x, w []float64) float64 {
	v := w[len(x)]
	for j, z := range x {
		v += z * w[j]
	}
	return 1 / (1 + math.Exp(-v))
}

// Compute statistics from available training values only.
func moments(train []example) ([]float64, []float64) {
	d := len(train[0].x)
	mean, sd := make([]float64, d), make([]float64, d)
	count := make([]float64, d)
	for _, s := range train {
		for j, v := range s.x {
			if math.IsNaN(v) {
				continue
			}
			count[j]++
			mean[j] += v
			sd[j] += v * v
		}
	}
	for j := range mean {
		n := max(1, count[j])
		mean[j] /= n
		sd[j] = math.Sqrt(max(0, sd[j]/n-mean[j]*mean[j]))
	}
	return mean, sd
}

func normalizer(train []example) func(example) []float64 {
	mean, sd := moments(train)
	return func(s example) []float64 {
		x := make([]float64, len(mean))
		for j, v := range s.x {
			if !math.IsNaN(v) && sd[j] > 1e-6 {
				x[j] = max(-4, min(4, (v-mean[j])/sd[j]))
			}
		}
		return x
	}
}

// L2 regularization excludes the intercept.
func logistic(train, test []example) []float64 {
	scale := normalizer(train)
	d, n := len(train[0].x), float64(len(train))
	xs := make([][]float64, len(train))
	for i, s := range train {
		xs[i] = scale(s)
	}
	w, grad := make([]float64, d+1), make([]float64, d+1)
	for range 600 {
		clear(grad)
		for i, x := range xs {
			diff := sigmoid(x, w) - float64(train[i].label)
			for j, v := range x {
				grad[j] += diff * v
			}
			grad[d] += diff
		}
		for j := range d {
			w[j] -= .15 * (grad[j]/n + .1*w[j])
		}
		w[d] -= .15 * grad[d] / n
	}
	scores := make([]float64, len(test))
	for i, s := range test {
		scores[i] = sigmoid(scale(s), w)
	}
	return scores
}

func boosted(train, test []example, params ...string) ([]float64, error) {
	dir, err := os.MkdirTemp("", "trackclass")
	if err != nil {
		return nil, err
	}
	defer os.RemoveAll(dir)
	run := func(args ...string) error {
		cmd := exec.Command("lightgbm", append(args, "num_threads=2", "verbosity=-1")...)
		cmd.Dir = dir
		if out, err := cmd.CombinedOutput(); err != nil {
			return fmt.Errorf("%w: %s", err, out)
		}
		return nil
	}
	for name, set := range map[string][]example{"train": train, "test": test} {
		f, err := os.Create(filepath.Join(dir, name))
		if err != nil {
			return nil, err
		}
		w := bufio.NewWriter(f)
		for _, s := range set {
			if name == "train" {
				fmt.Fprint(w, s.label, "\t")
			}
			for j, v := range s.x {
				if j > 0 {
					fmt.Fprint(w, "\t")
				}
				fmt.Fprint(w, v)
			}
			fmt.Fprintln(w)
		}
		if err = w.Flush(); err != nil {
			f.Close()
			return nil, err
		}
		if err = f.Close(); err != nil {
			return nil, err
		}
	}
	if err = run(append([]string{"task=train", "data=train", "objective=binary", "output_model=model"}, params...)...); err != nil {
		return nil, err
	}
	if err = run("task=predict", "data=test", "input_model=model", "output_result=scores"); err != nil {
		return nil, err
	}
	f, err := os.Open(filepath.Join(dir, "scores"))
	if err != nil {
		return nil, err
	}
	defer f.Close()
	scores := make([]float64, len(test))
	r := bufio.NewReader(f)
	for i := range scores {
		if _, err = fmt.Fscan(r, &scores[i]); err != nil {
			return nil, err
		}
	}
	return scores, nil
}

type results struct {
	air, clutter, miss, falseAir, lowAir, lowClutter int
	wins, pairs, loss                                float64
}

func (r *results) add(test []example, scores []float64) {
	for i, s := range test {
		p := scores[i]
		diff := p - float64(s.label)
		r.loss += diff * diff
		if s.label == 0 {
			r.clutter++
			if p >= .5 {
				r.falseAir++
			}
			if p < .1 {
				r.lowClutter++
			}
			continue
		}
		r.air++
		if p < .5 {
			r.miss++
		}
		if p < .1 {
			r.lowAir++
		}
		// Compare only scores from the same fitted model.
		for j, t := range test {
			if t.label == 0 {
				r.pairs++
				if p > scores[j] {
					r.wins++
				} else if p == scores[j] {
					r.wins += .5
				}
			}
		}
	}
}
func (r results) String() string {
	return fmt.Sprintf("AUC %.3f Brier %.3f missed %d/%d false-air %d/%d below .1 aircraft/clutter %d/%d", r.wins/r.pairs, r.loss/float64(r.air+r.clutter), r.miss, r.air, r.falseAir, r.clutter, r.lowAir, r.lowClutter)
}

func evaluate(data, refs []example, series map[string]sequence) error {
	for _, by := range []string{"date", "site"} {
		key := func(s example) string {
			if by == "date" {
				return s.day
			}
			return s.site
		}
		var folds []string
		for _, s := range data {
			if !slices.Contains(folds, key(s)) {
				folds = append(folds, key(s))
			}
		}
		slices.Sort(folds)
		if len(folds) < 2 {
			return fmt.Errorf("need at least two %ss", by)
		}
		modes := []string{"fragment", "path", "shape", "domain", "context", "combined"}
		codes := map[string]embeddings{}
		if series != nil {
			modes = append([]string{"path"}, encoderModes...)
			for _, fold := range folds {
				exclude := fold
				if by == "date" {
					exclude = ""
				}
				if codes[exclude] == nil {
					z, err := encode(series, refs, data, exclude)
					if err != nil {
						return err
					}
					codes[exclude] = z
				}
				codes[fold] = codes[exclude]
			}
		}
		for _, mode := range modes {
			var lr, gb, isolatedLR, isolatedGB results
			for _, fold := range folds {
				var train, test, pool []example
				for _, r := range refs {
					if key(r) != fold {
						pool = append(pool, r)
					}
				}
				if (mode == "context" || mode == "combined") && len(pool) == 0 {
					return fmt.Errorf("no reference outside %s", fold)
				}
				var context func(example) []float64
				if mode == "context" || mode == "combined" {
					var fit []example
					for _, e := range data {
						if key(e) != fold {
							fit = append(fit, e)
						}
					}
					context = contextFor(fit, pool)
				}
				for i, s := range data {
					if z := codes[fold][mode]; z != nil {
						s.x = append(slices.Clone(s.x), z[i]...)
					}
					switch mode {
					case "fragment":
						s.x = s.x[:fragmentSize]
					case "shape":
						s.x = append(slices.Clone(s.x), s.shape...)
					case "domain":
						s.x = append(slices.Clone(s.x), s.domain...)
					case "context", "combined":
						s.x = append(slices.Clone(s.x), context(s)...)
						if mode == "combined" {
							s.x = append(s.x, s.shape...)
							s.x = append(s.x, s.domain...)
						}
					}
					if key(s) == fold {
						test = append(test, s)
					} else {
						train = append(train, s)
					}
				}
				if !slices.ContainsFunc(train, func(s example) bool { return s.label == 0 }) || !slices.ContainsFunc(train, func(s example) bool { return s.label == 1 }) {
					return fmt.Errorf("single-class training fold %s", fold)
				}
				impute(train, test)
				scores, err := boosted(train, test, "num_iterations=35", "num_leaves=4", "min_data_in_leaf=5", "lambda_l2=2")
				if err != nil {
					return err
				}
				pred := logistic(train, test)
				if by == "date" {
					var a, b results
					a.add(test, pred)
					b.add(test, scores)
					fmt.Println(fold, mode, "logistic", a)
					fmt.Println(fold, mode, "LightGBM", b)
				}
				lr.add(test, pred)
				gb.add(test, scores)
				var isolated []example
				var a, b []float64
				for i, t := range test {
					if !t.linked {
						isolated = append(isolated, t)
						a = append(a, pred[i])
						b = append(b, scores[i])
					}
				}
				isolatedLR.add(isolated, a)
				isolatedGB.add(isolated, b)
			}
			fmt.Println(by, mode, "logistic", lr)
			fmt.Println(by, mode, "LightGBM", gb)
			fmt.Println(by, mode, "no-path logistic", isolatedLR)
			fmt.Println(by, mode, "no-path LightGBM", isolatedGB)
		}
	}
	return nil
}

// Fold-local neutral values for both downstream classifiers. Never mutate
// shared features because each held-out split has different statistics.
func impute(train, test []example) {
	mean, _ := moments(train)
	for _, set := range [][]example{train, test} {
		for i := range set {
			x := slices.Clone(set[i].x)
			for j, v := range x {
				if math.IsNaN(v) {
					x[j] = mean[j]
				}
			}
			set[i].x = x
		}
	}
}
