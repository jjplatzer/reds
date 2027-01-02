package recorder

import (
	"bytes"
	"context"
	"encoding/json"
	"strings"
	"testing"
	"time"

	"github.com/DataDog/zstd"
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

func TestSFDPSQueues(t *testing.T) {
	t.Setenv("SFDPS_SPOOL", t.TempDir())
	t.Setenv("SFDPS_FIXM_QUEUE", "private-flight")
	t.Setenv("SFDPS_AIXM_QUEUE", "private-airspace")
	t.Setenv("SFDPS_ERADP_QUEUE", "")
	t.Setenv("SFDPS_ERGMP_QUEUE", "")
	qs, _, err := SFDPS.nationalQueues(nil)
	check(t, err)
	if len(qs) != 2 {
		t.Fatal("expected only FIXM and AIXM")
	}
	t.Setenv("SFDPS_ERADP_QUEUE", "private-airspace")
	if _, _, err = SFDPS.nationalQueues(nil); err == nil {
		t.Fatal("duplicate queue accepted")
	}
	t.Setenv("SFDPS_ERADP_QUEUE", "")
	t.Setenv("SFDPS_ERGMP_QUEUE", "private-general")
	qs, _, err = SFDPS.nationalQueues(nil)
	check(t, err)
	if len(qs) != 3 || qs[2].stream != "ERGMP" {
		t.Fatal("ERGMP must work without the altimeter feed")
	}
	t.Setenv("SFDPS_ERADP_QUEUE", "private-altimeters")
	qs, _, err = SFDPS.nationalQueues(nil)
	check(t, err)
	if len(qs) != 4 {
		t.Fatal("missing ERADP")
	}
	products := map[string]struct{ dataType, messageType string }{
		"FIXM":  {"FlightFIXM", "BATCH_TH_FIXM"},
		"AIXM":  {"AirspaceAIXM", "SH_AIXM"},
		"ERADP": {"ERADP", "HA"},
		"ERGMP": {"ERGMP", "UI"},
	}
	for _, q := range qs {
		q.disk, err = openSpool(q.Spool, nil)
		check(t, err)
		for i, site := range []string{"ZLA", "zme", "../"} {
			h := sdt.Map{
				"FDPS_SourceFacility": site,
				"FDPS_DataType":       products[q.stream].dataType,
				"FDPS_MessageType":    products[q.stream].messageType,
				"FDPS_Authoritative":  "false",
				"FDPS_SequenceNo":     int64(i),
				"destination":         "secret",
			}
			_, err = q.record(incoming{&sample{text: "<message/>", props: h}, time.Unix(1800000000, 0)})
			check(t, err)
		}
		if _, err = q.record(incoming{&sample{props: sdt.Map{"FDPS_DataType": "other"}}, time.Now()}); err == nil {
			t.Fatal("wrong feed accepted")
		}
		check(t, q.disk.sync())
		q.disk.close()
		t.Setenv("SFDPS_"+q.stream+"_QUEUE", "")
	}
	qs, drain, err := SFDPS.nationalQueues([]string{"--drain"})
	check(t, err)
	if !drain || len(qs) != 4 {
		t.Fatal("missing offline spool")
	}
	for _, q := range qs {
		q.disk, err = openSpool(q.Spool, nil)
		check(t, err)
		defer q.disk.close()
	}
	storage := &store{t: t, parts: map[string][]byte{}}
	u := uploader{client: storage, bucket: "test", level: 1}
	check(t, u.drain(context.Background(), qs))
	if len(storage.parts) != 4 {
		t.Fatal("expected four products")
	}
	for key, data := range storage.parts {
		index := indexOf(t, data)
		for _, site := range []string{"ZLA", "ZME", "unknown"} {
			span, ok := index[site]
			if !ok {
				t.Fatal(site)
			}
			raw, err := zstd.Decompress(nil, data[span[0]:span[0]+span[1]])
			check(t, err)
			var d delivery
			check(t, json.Unmarshal(raw, &d))
			if d.Facility != site || !strings.HasPrefix(key, "sfdps/v1/"+d.Queue+"/") || d.Headers["FDPS_Authoritative"] != "false" ||
				d.Headers["FDPS_DataType"] != products[d.Queue].dataType || d.Headers["FDPS_MessageType"] != products[d.Queue].messageType ||
				d.Body != "<message/>" || bytes.Contains(raw, []byte("secret")) || bytes.Contains(raw, []byte("private-")) {
				t.Fatal("wrong SFDPS archive row")
			}
		}
	}
	if _, err = SFDPS.archiveKey("1800000000_DE_bad.ready"); err == nil {
		t.Fatal("wrong archive stream")
	}
}
