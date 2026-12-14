// Command generate captures reference data through a temporary Go overlay.
package main

import (
	"encoding/json"
	"fmt"
	"os"
	"os/exec"
	"path/filepath"
	"strconv"
	"strings"
)

func main() {
	if err := run(os.Args[1:]); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}

func run(args []string) error {
	fontB := len(args) == 4 && args[0] == "dcb" && args[3] == "--font-b"
	if (len(args) != 3 && !fontB) || (args[0] != "maps" && args[0] != "dcb") {
		return fmt.Errorf("usage: generate maps|dcb CHECKOUT OUTPUT [--font-b]")
	}
	reds, err := filepath.Abs(args[1])
	if err != nil {
		return err
	}
	output, err := filepath.Abs(args[2])
	if err != nil {
		return err
	}
	work, err := os.MkdirTemp("", "stars-reference-")
	if err != nil {
		return err
	}
	defer os.RemoveAll(work)
	overlay := map[string]string{}
	template, test, file := "mapref", "TestMapReference", "mapreference_test.go"
	if args[0] == "maps" {
		cmd := exec.Command("go", "run", "./cmd/crc2stars", "install", "stars/tests/reference/videomaps.json", filepath.Join(work, "resources/videomaps"))
		cmd.Stderr = os.Stderr
		if err = cmd.Run(); err != nil {
			return err
		}
	} else {
		template, test, file = "reference", "TestReferenceDCB", "reference_test.go"
		if err = os.MkdirAll(output, 0755); err != nil {
			return err
		}
		path := filepath.Join(reds, "stars/dcb.go")
		src, err := os.ReadFile(path)
		if err != nil {
			return err
		}
		const sig = "func (d *dcbDrawer) button(text string, flags dcbFlags, selected bool, onClick func()) {"
		if strings.Count(string(src), sig) != 1 {
			return fmt.Errorf("legacy DCB button signature changed")
		}
		patch := "var referenceButton func(string, dcbFlags, bool, float32, float32)\n" + sig + "\nif referenceButton != nil { referenceButton(text, flags, selected, d.cursor.X, d.cursor.Y) }"
		overlay[path] = filepath.Join(work, "dcb.go")
		if err = os.WriteFile(overlay[path], []byte(strings.Replace(string(src), sig, patch, 1)), 0600); err != nil {
			return err
		}
	}
	data, err := os.ReadFile("stars/tests/" + template + ".go.in")
	if err != nil {
		return err
	}
	config, err := filepath.Abs("resources/config/N90.json.zst")
	if err != nil {
		return err
	}
	escape := func(s string) string { q := strconv.Quote(s); return q[1 : len(q)-1] }
	src := strings.NewReplacer("@CONFIG@", escape(config), "@OUTPUT@", escape(output), "@ROOT@", escape(work)).Replace(string(data))
	if fontB {
		src = strings.ReplaceAll(src, "systemFont:newSystemFont(false)", "systemFont:newSystemFont(true),useFontSetB:true")
	}
	tmp := filepath.Join(work, "reference_test.go")
	if err = os.WriteFile(tmp, []byte(src), 0600); err != nil {
		return err
	}
	overlay[filepath.Join(reds, "stars", file)] = tmp
	data, err = json.Marshal(map[string]any{"Replace": overlay})
	if err != nil {
		return err
	}
	path := filepath.Join(work, "overlay.json")
	if err = os.WriteFile(path, data, 0600); err != nil {
		return err
	}
	cmd := exec.Command("go", "test", "-overlay", path, "./stars", "-run", "^"+test+"$", "-count=1", "-v")
	cmd.Dir = reds
	cmd.Stdout = os.Stdout
	cmd.Stderr = os.Stderr
	return cmd.Run()
}
