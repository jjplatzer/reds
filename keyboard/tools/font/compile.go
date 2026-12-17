package main

import (
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

// Compile the original stroke master in a temporary directory. Never expand
// the extended master (custom symbols are already represented by contours).
func compile(sfd, ff string, width int) (string, func(), error) {
	dir, e := os.MkdirTemp("", "gorton-native-*")
	if e != nil {
		return "", func() {}, e
	}
	cleanup := func() { os.RemoveAll(dir) }
	fail := func(e error) (string, func(), error) { cleanup(); return "", func() {}, e }
	for _, p := range []struct{ src, dst string }{{sfd, "original.sfd"}, {ff, "generateStrokes.ff"}} {
		b, e := os.ReadFile(p.src)
		if e != nil {
			return fail(e)
		}
		if e = os.WriteFile(filepath.Join(dir, p.dst), b, 0600); e != nil {
			return fail(e)
		}
	}
	exe, e := exec.LookPath("fontforge")
	if e != nil {
		return fail(e)
	}
	// Subset before stroking; unrelated source glyphs previously triggered
	// overflow in FontForge. Use its native scripting language, not Python.
	subset := `Open($1)
SelectAll()
UnlinkReference()
SelectNone()
SelectMore(0u0041, 0u005A)
SelectMore(0u0030, 0u0039)
SelectMoreSingletons(0u0020, 0u002B, 0u002F, 0u2022)
SelectInvert()
Clear()
Save($2)
`
	if e = os.WriteFile(filepath.Join(dir, "subset.ff"), []byte(subset), 0600); e != nil {
		return fail(e)
	}
	sub := exec.Command(exe, "-lang=ff", "-script", "subset.ff", "original.sfd", "native.sfd")
	sub.Dir = dir
	sub.Env = append(os.Environ(), "LC_ALL=C", "LANG=C")
	if b, e := sub.CombinedOutput(); e != nil {
		return fail(fmt.Errorf("FontForge subset: %w\n%s", e, b))
	}
	cmd := exec.Command(exe, "-lang=ff", "-script", "generateStrokes.ff", "native.sfd", fmt.Sprint(width))
	cmd.Dir = dir
	cmd.Env = append(os.Environ(), "LC_ALL=C", "LANG=C")
	b, e := cmd.CombinedOutput()
	if e != nil {
		return fail(fmt.Errorf("FontForge: %w\n%s", e, b))
	}
	if strings.Contains(string(b), "Internal Error") {
		fmt.Fprintln(os.Stderr, "WARNING: native FontForge reported errors; inspect generated atlas")
	}
	matches, _ := filepath.Glob(filepath.Join(dir, "*Heavy.otf"))
	if len(matches) != 1 {
		return fail(fmt.Errorf("expected one Heavy OTF, got %v", matches))
	}
	return matches[0], cleanup, nil
}
