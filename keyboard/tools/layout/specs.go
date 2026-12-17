package main

import (
	"strings"

	"github.com/juliusplatzer/reds/keyboard/tools/internal/asset"
)

// Reconstruct label rows from the validated measured layout. No second
// transcription of switch locations, names or lettering is needed.
func label(k Key) string {
	var text strings.Builder
	var arrow rune
	for i, g := range k.Legends {
		for _, r := range asset.Inventory {
			if asset.ID(r) != g.ID {
				continue
			}
			if isArrow(r) {
				arrow = r
				break
			}
			if i > 0 && arrow == 0 && g.InkCenter[1]-k.Legends[i-1].InkCenter[1] > .12 {
				text.WriteByte('\n')
			}
			text.WriteRune(r)
			break
		}
	}
	if arrow != 0 {
		text.WriteRune(arrow)
	}
	return text.String()
}
func isArrow(r rune) bool { return strings.ContainsRune("↖↑↗←→↙↓↘", r) }
