package recorder

import (
	"context"
	"errors"
	"fmt"
	"testing"
	"time"

	"solace.dev/go/messaging/pkg/solace"
	"solace.dev/go/messaging/pkg/solace/message"
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

type sample struct {
	message.InboundMessage
	id               int
	text             string
	data             []byte
	props            sdt.Map
	repeat, disposed bool
}

func (m *sample) GetProperties() sdt.Map { return m.props }

func (m *sample) GetPayloadAsString() (string, bool) { return m.text, m.data == nil }

func (m *sample) GetPayloadAsBytes() ([]byte, bool) { return m.data, m.data != nil }

func (m *sample) GetApplicationMessageID() (string, bool) { return fmt.Sprintf("ID:%d", m.id), true }

func (m *sample) GetSenderTimestamp() (time.Time, bool) {
	return time.UnixMilli(int64(1000 + m.id)), true
}

func (m *sample) IsRedelivered() bool { return m.repeat }

func (m *sample) Dispose() { m.disposed = true }

type flow struct {
	solace.PersistentMessageReceiver
	handler solace.MessageHandler
	produce func(solace.MessageHandler)
	ack     func(*sample) error
}

func (f *flow) SetTerminationNotificationListener(solace.TerminationNotificationListener) {}

func (f *flow) Terminate(time.Duration) error { return nil }

func (f *flow) ReceiveAsync(fn solace.MessageHandler) error { f.handler = fn; return nil }

func (f *flow) Start() error { go f.produce(f.handler); return nil }

func (f *flow) Ack(m message.InboundMessage) error { return f.ack(m.(*sample)) }

func TestCommitFailure(t *testing.T) {
	for _, failSync := range []bool{true, false} {
		a, c := &sample{}, &sample{}
		b := batch{messages: []message.InboundMessage{a, c}}
		synced, acks := false, 0
		err := b.commit(func() error {
			if failSync {
				return errors.New("disk full")
			}
			synced = true
			return nil
		}, func(m message.InboundMessage) error {
			if !synced || m != a || a.disposed {
				t.Fatal("premature or unordered ack")
			}
			acks++
			return errors.New("disconnect")
		})
		if err == nil || !a.disposed || !c.disposed || acks != 0 && failSync || acks != 1 && !failSync {
			t.Fatal("bad failure handling")
		}
	}
}

func TestReceive(t *testing.T) {
	s, err := openSpool(t.TempDir(), nil)
	if err != nil {
		t.Fatal(err)
	}
	defer s.close()
	q := queue{Queue: "test", disk: s}
	ctx, cancel := context.WithTimeout(context.Background(), 5*time.Second)
	defer cancel()
	const count = 2*maxBatch + 1
	acked := 0
	f := flow{produce: func(send solace.MessageHandler) {
		for i := range count {
			send(&sample{id: i, text: "<a><src>N90</src></a>"})
		}
	}, ack: func(m *sample) error {
		for _, part := range s.active {
			if part.dirty {
				t.Fatal("ack before sync")
			}
		}
		if m.id != acked || m.disposed {
			t.Fatal("out of order or disposed")
		}
		acked++
		if acked == count {
			cancel()
		}
		return nil
	}}
	if err := q.consume(ctx, &f); err != context.Canceled || acked != count {
		t.Fatalf("%v: %d", err, acked)
	}
}

func TestWriteFailureStopsBeforeAck(t *testing.T) {
	s, err := openSpool(t.TempDir(), nil)
	check(t, err)
	defer s.close()
	q := queue{Queue: "test", disk: s}
	at := time.Now()
	_, err = q.record(incoming{&sample{text: "<x/>"}, at})
	check(t, err)
	check(t, s.active["unknown"].file.Close())
	ctx, cancel := context.WithTimeout(context.Background(), time.Second)
	defer cancel()
	m := &sample{text: "<x/>"}
	f := flow{produce: func(send solace.MessageHandler) { send(m) }, ack: func(*sample) error {
		t.Fatal("ack after failed append")
		return nil
	}}
	if err := q.consume(ctx, &f); err == nil || ctx.Err() != nil || !m.disposed {
		t.Fatal(err)
	}
	check(t, s.restart())
}

// Simulate an interrupted ACK after sync, then redelivery on a new flow.
// The replacement must keep the original writer sequence and count both lines.
func TestReconnectAfterAckFailure(t *testing.T) {
	s, err := openSpool(t.TempDir(), nil)
	check(t, err)
	defer s.close()
	q := queue{Queue: "test", disk: s}
	const body = "<x><src>N90</src></x>"
	lost := errors.New("connection lost")
	for i := range 2 {
		ctx, cancel := context.WithTimeout(context.Background(), 2*time.Second)
		f := flow{produce: func(send solace.MessageHandler) {
			send(&sample{id: 1, text: body, repeat: i == 1})
		}, ack: func(*sample) error {
			if s.active["N90"] != nil && s.active["N90"].dirty {
				t.Fatal("dirty at ACK")
			}
			if i == 0 {
				return lost
			}
			cancel()
			return nil
		}}
		err = q.consume(ctx, &f)
		cancel()
		if i == 0 && err != lost || i == 1 && err != context.Canceled {
			t.Fatal(err)
		}
		check(t, s.restart())
		if q.stats.acknowledged.Load() != uint64(i) || q.stats.reconnects.Load() != uint64(i) {
			t.Fatal("wrong ACK or reconnect count")
		}
	}
	if q.sequence != 2 || q.stats.received.Load() != 2 || q.stats.redelivered.Load() != 1 || q.stats.payloadBytes.Load() != uint64(2*len(body)) {
		t.Fatal("wrong delivery totals")
	}
}
