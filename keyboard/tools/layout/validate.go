package main

import (
	"fmt"
	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

func validate(l Layout) error {
	seen := map[string]bool{}
	allowed := map[string]bool{}
	for _, r := range asset.Inventory {
		allowed[asset.ID(r)] = true
	}
	for _, k := range l.Keys {
		if seen[k.ID] {
			return fmt.Errorf("duplicate key %s", k.ID)
		}
		seen[k.ID] = true
		if k.Position[0] < 0 || k.Position[1] < 0 || k.Position[0]+k.Size[0] > l.Enclosure.Size[0] || k.Position[1]+k.Size[1] > l.Enclosure.Size[1] {
			return fmt.Errorf("key outside enclosure: %s", k.ID)
		}
		for _, g := range k.Legends {
			if !allowed[g.ID] {
				return fmt.Errorf("unknown glyph %s", g.ID)
			}
			for d := 0; d < 2; d++ {
				if g.InkSize[d] <= 0 || g.InkCenter[d]-g.InkSize[d]/2 < -1e-8 || g.InkCenter[d]+g.InkSize[d]/2 > k.Size[d]+1e-8 {
					return fmt.Errorf("glyph %s outside key %s", g.ID, k.ID)
				}
			}
		}
	}
	return nil
}
