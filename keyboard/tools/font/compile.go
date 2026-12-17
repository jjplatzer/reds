package main

import (
	"bytes"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strings"
)

// Compile the original stroke master in a temporary directory. Never expand
// the extended master (custom symbols are already represented by contours).
func compile() (string, func(), error) {
	dir, e := os.MkdirTemp("", "gorton-native-*")
	if e != nil {
		return "", func() {}, e
	}
	cleanup := func() { os.RemoveAll(dir) }
	fail := func(e error) (string, func(), error) { cleanup(); return "", func() {}, e }
	for _, p := range []struct{ src, dst string }{{"../assets/fonts/GortonDigital.sfd", "original.sfd"}, {"../assets/fonts/generateStrokes-native.ff", "generateStrokes.ff"}} {
		b, e := os.ReadFile(p.src)
		if e != nil {
			return fail(e)
		}
		if p.dst == "original.sfd" {
			// At 700 units the A crossbar nearly fills its counter and the
			// S terminals touch its spine. Lower the bar along the legs and
			// shorten both terminals before stroking the temporary master.
			for _, edit := range [][3]string{
				{"A", " 1509 840 l 4\n 282 840 l 4", " 1556 700 l 4\n 235 700 l 4"},
				{"S", "Fore\nSplineSet\n0 750.209960938 m 0\n 49.0908203125 557.622070312 l 0", "Fore\nSplineSet\n49.0908203125 557.622070312 m 0"},
				{"S", " 1487.99999463 2171.5273752 1531 2076 1552.02832031 1933.42675781 c 1024\nEndSplineSet", "EndSplineSet"},
			} {
				start := bytes.Index(b, []byte("\nStartChar: "+edit[0]+"\n"))
				if start < 0 {
					return fail(fmt.Errorf("missing glyph %s", edit[0]))
				}
				end := bytes.Index(b[start:], []byte("\nEndChar"))
				if end < 0 || bytes.Count(b[start:start+end], []byte(edit[1])) != 1 {
					return fail(fmt.Errorf("unexpected Gorton centerline: %s", edit[0]))
				}
				b = append(b[:start], bytes.Replace(b[start:], []byte(edit[1]), []byte(edit[2]), 1)...)
			}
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
SelectMore(0u0032, 0u0039)
SelectMoreSingletons(0u0020, 0u002B, 0u002F, 0u0030)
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
	cmd := exec.Command(exe, "-lang=ff", "-script", "generateStrokes.ff", "native.sfd", fmt.Sprint(stroke))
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
