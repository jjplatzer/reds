package recorder

import (
	"bytes"
	"context"
	"encoding/binary"
	"encoding/json"
	"fmt"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"

	"github.com/DataDog/zstd"
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

func indexOf(t *testing.T, data []byte) map[string][2]int {
	t.Helper()
	if len(data) < indexPage || binary.LittleEndian.Uint32(data) != skippableMagic {
		t.Fatal("missing zstd index")
	}
	end := 8 + int(binary.LittleEndian.Uint32(data[4:]))
	if end%indexPage != 0 || end > len(data) {
		t.Fatal("invalid index length")
	}
	var index map[string][2]int
	check(t, json.Unmarshal(data[8:end], &index))
	return index
}

func TestNationalArchive(t *testing.T) {
	for _, feed := range []Feed{SMES, TDES} {
		t.Run(feed.prefix(), func(t *testing.T) {
			dir := t.TempDir()
			t.Setenv(feed.prefix()+"_SPOOL", dir)
			t.Setenv("SMES_AT_QUEUE", "private-AT")
			t.Setenv("SMES_SE_QUEUE", "private-SE")
			t.Setenv("TDES_DE_QUEUE", "private-DE")
			qs, drain, err := feed.nationalQueues(nil)
			check(t, err)
			if drain || (feed == SMES && len(qs) != 2) || (feed == TDES && len(qs) != 1) {
				t.Fatal("queue count")
			}
			for _, q := range qs {
				q.disk, err = openSpool(q.Spool, nil)
				check(t, err)
				at := time.Date(2026, 12, 30, 13, 31, 9, 0, time.UTC)
				for i, airport := range []string{"KDTW", "KJFK", "kdtw", "../", "KDTW"} {
					m := &sample{id: i, text: fmt.Sprintf("<flight>%d\n</flight>", i), props: sdt.Map{"airport": airport, "msgType": q.stream, "msgSeqID": int64(i), "unrelated": "secret"}}
					if i == 3 {
						m.data = []byte{0xff, 0}
					}
					_, err = q.record(incoming{m, at})
					check(t, err)
				}
				if _, err = q.record(incoming{&sample{props: sdt.Map{"msgType": "bad"}}, at}); err == nil {
					t.Fatal("wrong subscription")
				}
				check(t, q.disk.sync())
				q.disk.close() // simulate restart with a synced .open journal
				t.Setenv(feed.prefix()+"_"+q.stream+"_QUEUE", "")
			}
			qs, drain, err = feed.nationalQueues([]string{"--drain"})
			check(t, err)
			if !drain {
				t.Fatal("unexpected live receiver")
			}
			for _, q := range qs {
				q.disk, err = openSpool(q.Spool, nil)
				check(t, err)
				defer q.disk.close()
			}
			storage := &store{t: t, parts: map[string][]byte{}, offline: true}
			u := uploader{client: storage, bucket: "test", level: 1}
			if u.drain(context.Background(), qs) == nil {
				t.Fatal("expected storage failure")
			}
			storage.offline = false
			check(t, u.drain(context.Background(), qs))
			if len(storage.parts) != len(qs) {
				t.Fatal("expected one nationwide object per stream")
			}
			for _, q := range qs {
				prefix := strings.ToLower(feed.prefix()) + "/v1/" + q.stream + "/2026/12/30/13/1330-"
				var data []byte
				for key, part := range storage.parts {
					if strings.HasPrefix(key, prefix) {
						data = part
					}
				}
				index := indexOf(t, data)
				if len(index) != 3 {
					t.Fatal(index)
				}
				for site, want := range map[string][]int{"KDTW": {1, 3, 5}, "KJFK": {2}, "unknown": {4}} {
					span := index[site]
					raw, err := zstd.Decompress(nil, data[span[0]:span[0]+span[1]])
					check(t, err)
					if bytes.Contains(raw, []byte("private-")) || bytes.Contains(raw, []byte("secret")) {
						t.Fatal("metadata leak")
					}
					rows := bytes.Split(bytes.TrimSuffix(raw, []byte("\n")), []byte("\n"))
					if len(rows) != len(want) {
						t.Fatal("bad row count")
					}
					for i, line := range rows {
						var d delivery
						check(t, json.Unmarshal(line, &d))
						if d.Facility != site || d.Sequence != uint64(want[i]) || d.Headers["msgType"] != q.stream || d.Queue != q.stream {
							t.Fatal("wrong range or order")
						}
						if site == "unknown" && (d.Encoding != "base64" || d.Body != "/wA=") {
							t.Fatal("binary payload lost")
						}
					}
				}
			}
		})
	}
}

func TestNationalConfiguration(t *testing.T) {
	t.Setenv("SMES_SPOOL", t.TempDir())
	t.Setenv("SMES_AT_QUEUE", "same")
	t.Setenv("SMES_SE_QUEUE", "same")
	if _, _, err := SMES.nationalQueues(nil); err == nil {
		t.Fatal("duplicate subscription")
	}
	if _, err := TDES.archiveKey("1800000000_AT_bad.ready"); err == nil {
		t.Fatal("wrong stream")
	}
}

func TestMultiPageIndex(t *testing.T) {
	path := filepath.Join(t.TempDir(), "sample.ready")
	var b strings.Builder
	for i := range 250 {
		fmt.Fprintf(&b, "{\"facility\":\"K%03d\"}\n", i)
	}
	check(t, os.WriteFile(path, []byte(b.String()), 0600))
	var n lines
	digest, err := compressPart(path, 1, &n, true)
	check(t, err)
	data, err := os.ReadFile(path + "." + digest + ".zst")
	check(t, err)
	index := indexOf(t, data)
	if n != 250 || len(index) != 250 || index["K000"][0] <= indexPage {
		t.Fatal("index expansion")
	}
}
