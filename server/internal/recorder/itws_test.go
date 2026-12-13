package recorder

import (
	"bytes"
	"compress/gzip"
	"context"
	"encoding/base64"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"strings"
	"testing"
	"time"

	"github.com/DataDog/zstd"
	"solace.dev/go/messaging/pkg/solace"
	"solace.dev/go/messaging/pkg/solace/message"
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

type weatherMessage struct {
	*sample
	props sdt.Map
}

func (m *weatherMessage) GetProperties() sdt.Map { return m.props }

func weatherXML(site string) string {
	return "<itws_msg xmlns='urn:itws'><product_header><product_header_itws_sites>" + site + "</product_header_itws_sites><product_header_airports>BAD</product_header_airports></product_header><precip/></itws_msg>"
}

func weatherQueue(t *testing.T) *queue {
	t.Helper()
	dir := t.TempDir()
	s, err := openSpool(dir, nil)
	check(t, err)
	t.Cleanup(s.close)
	return &queue{feed: ITWS, Queue: "all", writer: "w", Spool: dir, disk: s}
}

func TestWeatherArchive(t *testing.T) {
	q := weatherQueue(t)
	at := time.Date(2026, 11, 26, 16, 14, 59, 0, time.UTC)
	var compressed bytes.Buffer
	gz := gzip.NewWriter(&compressed)
	_, err := io.WriteString(gz, weatherXML("abc_x"))
	check(t, err)
	check(t, gz.Close())
	text := weatherXML("SDF, n90 SDF")
	for i, m := range []*weatherMessage{
		{&sample{text: text}, sdt.Map{"ITWSsite": "SDF", "productID": 9850}},
		{&sample{text: "<unparsed", repeat: true}, sdt.Map{"ITWSsite": "lax"}},
		{&sample{data: compressed.Bytes()}, nil},
		{&sample{data: []byte{0, 1, 2}}, sdt.Map{"ITWSsite": "../bad"}},
	} {
		_, err := q.record(incoming{m, at.Add(time.Duration(i) * time.Second)})
		check(t, err)
	}
	check(t, q.disk.restart())
	mock := &store{t: t, parts: map[string][]byte{}}
	u := uploader{client: mock, level: 1}
	check(t, u.drain(context.Background(), []*queue{q}))
	parts := map[string]string{}
	for key, data := range mock.parts {
		site := strings.Split(key, "/")[2]
		stamp := "1615"
		if site == "N90" || site == "SDF" {
			stamp = "1610"
		}
		if !strings.HasPrefix(key, "itws/v1/"+site+"/2026/11/26/16/"+stamp+"-") {
			t.Fatal(key)
		}
		r := zstd.NewReader(bytes.NewReader(data))
		raw, err := io.ReadAll(r)
		check(t, err)
		check(t, r.Close())
		parts[site] = string(raw)
	}
	golden, err := os.ReadFile("../../itws/testdata/product.jsonl")
	check(t, err)
	if len(parts) != 5 || parts["N90"] != parts["SDF"] || parts["N90"] != string(golden) {
		t.Fatal(parts)
	}
	for site, want := range map[string]string{"LAX": "<unparsed", "ABC_X": base64.StdEncoding.EncodeToString(compressed.Bytes()), "unknown": "AAEC"} {
		var d struct {
			Body        string
			Redelivered bool
		}
		check(t, json.Unmarshal([]byte(parts[site]), &d))
		if d.Body != want || d.Redelivered != (site == "LAX") {
			t.Fatal(site)
		}
	}
}

func TestWeatherAckBarrier(t *testing.T) {
	for _, fail := range []bool{false, true} {
		q := weatherQueue(t)
		b := batch{}
		for i, sites := range []string{"N90", "SDF", "MIA,N90", "SDF"} {
			m := &weatherMessage{&sample{id: i, text: weatherXML(sites)}, nil}
			_, err := q.record(incoming{m, time.Unix(1800000000, 0)})
			check(t, err)
			b.messages = append(b.messages, m)
		}
		if fail {
			check(t, q.disk.active["MIA"].file.Close())
		}
		n := 0
		err := b.commit(q.disk.sync, func(m message.InboundMessage) error {
			for _, part := range q.disk.active {
				if part.dirty {
					t.Fatal("ACK before all sites synced")
				}
			}
			if m.(*weatherMessage).id != n {
				t.Fatal("ACK order")
			}
			n++
			return nil
		})
		if fail && (n != 0 || err == nil) || !fail && (n != 4 || err != nil) {
			t.Fatalf("fail=%t n=%d err=%v", fail, n, err)
		}
	}
}

func TestWeatherPartialFanout(t *testing.T) {
	q := weatherQueue(t)
	q.disk.free = func(string) (int64, error) { return reserve, nil }
	q.disk.budget = 500
	q.disk.nextCheck = time.Now().Add(time.Hour)
	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	f := flow{produce: func(send solace.MessageHandler) { send(&weatherMessage{&sample{text: weatherXML("A,B")}, nil}) }, ack: func(*sample) error { t.Fatal("unexpected ACK"); return nil }}
	// Ensure the first partition fits while the second must check free space.
	err := q.consume(ctx, &weatherFlow{flow: f, t: t})
	if err == nil || !strings.Contains(err.Error(), "low spool") || q.disk.active["A"] == nil || q.disk.active["B"] != nil {
		t.Fatal(err)
	}
	check(t, q.disk.restart())
}

type weatherFlow struct {
	flow
	t *testing.T
}

func (f *weatherFlow) Ack(message.InboundMessage) error { f.t.Fatal("premature ACK"); return nil }

func TestWeatherLargeAndMalformed(t *testing.T) {
	q := weatherQueue(t)
	at := time.Unix(1800000000, 0)
	m := &weatherMessage{&sample{data: make([]byte, 11<<20)}, sdt.Map{"ITWSsite": "T-1"}}
	_, err := q.record(incoming{m, at})
	check(t, err)
	q.disk.active["T-1"].size = maxPart - 1
	m.data = []byte{31, 139, 1}
	_, err = q.record(incoming{m, at})
	check(t, err)
	if len(q.disk.active) != 0 {
		t.Fatal("missing rollover")
	}
	var raw strings.Builder
	for i := range 65 {
		fmt.Fprintf(&raw, "X%d,", i)
	}
	if codes(raw.String()) != nil || codes("A ../B") != nil || productSites("<bad/>") != nil {
		t.Fatal("unsafe routing")
	}
}

func TestWeatherDrainAndBacklog(t *testing.T) {
	q := weatherQueue(t)
	for i := range 320 {
		check(t, q.disk.append(time.Unix(1800000000, 0), fmt.Sprint(i), []byte("{}\n")))
		if len(q.disk.active) > 128 {
			t.Fatal("descriptor limit")
		}
	}
	check(t, q.disk.restart())
	mock := &store{t: t, parts: map[string][]byte{}, offline: true}
	u := uploader{client: mock, level: 1}
	qs := []*queue{q}
	ctx, cancel := context.WithDeadline(context.Background(), time.Unix(0, 0))
	defer cancel()
	if !errors.Is(u.drain(ctx, qs), context.DeadlineExceeded) {
		t.Fatal("timeout ignored")
	}
	for range 4 {
		if u.drain(context.Background(), qs) == nil {
			t.Fatal("outage ignored")
		}
	}
	mock.offline = false
	check(t, u.drain(context.Background(), qs))
	if len(mock.parts) != 320 || q.stats.archived.Load() != 320 {
		t.Fatal(len(mock.parts))
	}
	t.Setenv("ITWS_SPOOL", t.TempDir())
	t.Setenv("ITWS_BUCKET", "fixture")
	t.Setenv("ITWS_QUEUE", "")
	t.Setenv("ITWS_JMS_URL", "")
	t.Setenv("AWS_REGION", "us-east-1")
	check(t, ITWS.run(context.Background(), []string{"--drain"}))
	if _, _, err := itwsQueue([]string{"--queues", "wrong"}); err == nil {
		t.Fatal("accepted multiple queues")
	}
}
