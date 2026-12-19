package main

import (
	"math"
	"sort"
)

// HDBSCAN* with Euclidean distance, five samples including self, minimum
// cluster size eight and excess-of-mass selection below the root.
func cluster(x [][]float64) []int {
	n := len(x)
	labels := make([]int, n)
	if n < 16 {
		return labels
	}
	distance := func(i, j int) float64 {
		var d float64
		for k, v := range x[i] {
			a := v - x[j][k]
			d += a * a
		}
		return math.Sqrt(d)
	}
	core, tmp := make([]float64, n), make([]float64, n)
	for i := range x {
		for j := range x {
			tmp[j] = distance(i, j)
		}
		sort.Float64s(tmp)
		core[i] = tmp[4]
	}
	// Prim over implicit mutual-reachability edges keeps memory linear.
	type edge struct {
		a, b   int
		weight float64
	}
	var edges []edge
	parent := make([]int, n)
	for i := range tmp {
		tmp[i] = math.Inf(1)
	}
	v := 0
	for range n - 1 {
		tmp[v] = -1
		next := -1
		for j := range x {
			if tmp[j] < 0 {
				continue
			}
			if w := max(core[v], core[j], distance(v, j)); w < tmp[j] {
				tmp[j] = w
				parent[j] = v
			}
			if next < 0 || tmp[j] < tmp[next] {
				next = j
			}
		}
		edges = append(edges, edge{parent[next], next, tmp[next]})
		v = next
	}
	sort.SliceStable(edges, func(i, j int) bool { return edges[i].weight < edges[j].weight })
	type node struct {
		left, right, size int
		lambda            float64
	}
	tree := make([]node, n)
	roots := make([]int, n)
	for i := range roots {
		roots[i] = i
		tree[i].size = 1
	}
	root := func(i int) int {
		for i != roots[i] {
			roots[i] = roots[roots[i]]
			i = roots[i]
		}
		return i
	}
	for _, e := range edges {
		a, b := root(e.a), root(e.b)
		roots[a], roots[b] = len(tree), len(tree)
		roots = append(roots, len(tree))
		tree = append(tree, node{a, b, tree[a].size + tree[b].size, 1 / max(1e-9, e.weight)})
	}
	// Small branches peel off as noise unless their parent wins selection.
	var chosen []int
	var selectNode func(int, float64) float64
	selectNode = func(start int, birth float64) float64 {
		var mass, children float64
		at := len(chosen)
		for i := start; ; {
			t := tree[i]
			a, b := t.left, t.right
			if tree[a].size < tree[b].size {
				a, b = b, a
			}
			if tree[b].size >= 8 {
				mass += float64(t.size) * (t.lambda - birth)
				children = selectNode(a, t.lambda) + selectNode(b, t.lambda)
				break
			}
			mass += float64(tree[b].size) * (t.lambda - birth)
			if tree[a].size < 8 {
				mass += float64(tree[a].size) * (t.lambda - birth)
				break
			}
			i = a
		}
		if start != len(tree)-1 && mass > 0 && mass >= children {
			chosen = append(chosen[:at], start)
			return mass
		}
		return children
	}
	selectNode(len(tree)-1, 0)
	var mark func(int, int)
	mark = func(i, k int) {
		if i < n {
			labels[i] = k
			return
		}
		mark(tree[i].left, k)
		mark(tree[i].right, k)
	}
	for i, j := range chosen {
		mark(j, i+1)
	}
	return labels
}
