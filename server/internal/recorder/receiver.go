package recorder

import (
	"bytes"
	"context"
	"errors"
	"fmt"
	"log"
	"strings"
	"sync"
	"time"
	"unicode/utf8"

	"solace.dev/go/messaging"
	"solace.dev/go/messaging/pkg/solace"
	"solace.dev/go/messaging/pkg/solace/config"
	"solace.dev/go/messaging/pkg/solace/message"
	"solace.dev/go/messaging/pkg/solace/resource"
)

type broker struct{ host, vpn, user, password string }

func (b broker) build(trust string) (solace.MessagingService, error) {
	tls := config.NewTransportSecurityStrategy().
		WithMinimumProtocol(config.TransportSecurityProtocolTLSv1_2).
		WithCertificateValidation(false, true, trust, "")
	// WithMessageCompression sets Solace SESSION_COMPRESSION_LEVEL (transport).
	return messaging.NewMessagingServiceBuilder().
		FromConfigurationProvider(config.ServicePropertyMap{config.TransportLayerPropertyHost: b.host, config.ServicePropertyVPNName: b.vpn}).
		WithAuthenticationStrategy(config.BasicUserNamePasswordAuthentication(b.user, b.password)).
		WithTransportSecurityStrategy(tls).
		WithMessageCompression(1).
		WithConnectionRetryStrategy(config.RetryStrategyNeverRetry()).
		WithReconnectionRetryStrategy(config.RetryStrategyParameterizedRetry(3, 5*time.Second)).Build()
}

type incoming struct {
	msg      message.InboundMessage
	received time.Time
}

func (q *queue) record(in incoming) (int, error) {
	m := in.msg
	q.sequence++
	q.stats.received.Add(1)
	d := delivery{metadata: metadata{Version: 1, Received: in.received.UTC(), Queue: q.label(), Writer: q.writer, Sequence: q.sequence, Redelivered: m.IsRedelivered()}}
	if d.Redelivered {
		q.stats.redelivered.Add(1)
	}
	// Solace JMS maps JMSMessageID to the application ID, not the broker
	// replication ID, and JMSTimestamp to sender time in milliseconds.
	if id, ok := m.GetApplicationMessageID(); ok {
		d.ID = &id
	}
	if t, ok := m.GetSenderTimestamp(); ok {
		d.Timestamp = t.UnixMilli()
	}
	limit := maxPayload
	if q.feed == ITWS {
		limit = itwsLimit
	}
	var size int
	if text, ok := m.GetPayloadAsString(); ok {
		if !utf8.ValidString(text) {
			return 0, errors.New("invalid UTF-8 text")
		}
		size = len(text)
		d.Body = text
		d.Encoding = "text"
		if q.feed == TAIS && size <= limit {
			d.Root, d.Facility = header(strings.NewReader(text))
		}
	} else if data, ok := m.GetPayloadAsBytes(); ok {
		size = len(data)
		if data == nil {
			data = []byte{}
		}
		d.Body = data
		d.Encoding = "base64"
		if q.feed == TAIS && size <= limit {
			d.Root, d.Facility = header(bytes.NewReader(data))
		}
	} else {
		return 0, errors.New("unsupported Solace body")
	}
	q.stats.payloadBytes.Add(uint64(size))
	if size > limit {
		return 0, fmt.Errorf("delivery exceeds %d bytes", limit)
	}
	if q.feed == ITWS {
		return size, q.disk.weather(&d, m.GetProperties())
	}
	if q.stream != "" {
		return size, q.recordNational(&d, m.GetProperties())
	}
	d.Headers = taisHeaders(m.GetProperties())
	return size, q.disk.write(d.Received, []string{d.Facility}, &d)
}

const maxBatch = 64

type batch struct {
	messages []message.InboundMessage
	bytes    int
}

func (b *batch) release() {
	for _, m := range b.messages {
		m.Dispose()
	}
	clear(b.messages)
	b.messages = b.messages[:0]
	b.bytes = 0
}

// A failure after a partial ACK can duplicate a suffix. Every ACK still
// refers to a complete line in an fsynced journal or a verified S3 part.
func (b *batch) commit(syncDisk func() error, ack func(message.InboundMessage) error) error {
	defer b.release()
	if err := syncDisk(); err != nil {
		return err
	}
	for _, m := range b.messages {
		if err := ack(m); err != nil {
			return err
		}
	}
	return nil
}

func (q *queue) consume(ctx context.Context, r solace.PersistentMessageReceiver) error {
	ctx, cancel := context.WithCancel(ctx)
	incomingCh := make(chan incoming)
	r.SetTerminationNotificationListener(func(solace.TerminationEvent) { cancel() })
	defer func() {
		cancel()
		if err := r.Terminate(0); err != nil {
			log.Printf("%s terminate: %v", q.label(), err)
		}
	}()
	if err := r.ReceiveAsync(func(m message.InboundMessage) {
		// The SDK dispatches in flow order. Block instead of dropping deliveries
		// when the journal is busy. Ownership transfers to the commit loop.
		select {
		case incomingCh <- incoming{m, time.Now()}:
		case <-ctx.Done():
			m.Dispose()
		}
	}); err != nil {
		return err
	}
	if err := r.Start(); err != nil {
		return err
	}
	if q.started {
		q.stats.reconnects.Add(1)
	}
	q.started = true
	log.Printf("receiving %s", q.label())
	ack := func(m message.InboundMessage) error {
		if err := r.Ack(m); err != nil {
			return err
		}
		q.stats.acknowledged.Add(1)
		return nil
	}
	b := batch{messages: make([]message.InboundMessage, 0, maxBatch)}
	defer b.release()
	timer := time.NewTimer(time.Hour)
	defer timer.Stop()
	boundary := time.NewTimer(time.Until(time.Now().Truncate(window).Add(window)))
	defer boundary.Stop()
	for {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case <-boundary.C:
			now := time.Now()
			if err := q.disk.rotate(now); err != nil {
				return err
			}
			boundary.Reset(time.Until(now.Truncate(window).Add(window)))
		case in := <-incomingCh:
			if len(b.messages) == 0 {
				timer.Reset(20 * time.Millisecond)
			}
			b.messages = append(b.messages, in.msg)
			size, err := q.record(in)
			if err != nil {
				return err
			}
			b.bytes += size
			if len(b.messages) < maxBatch && b.bytes < 1<<20 {
				continue
			}
			timer.Stop()
		case <-timer.C:
		}
		if len(b.messages) > 0 {
			if err := b.commit(q.disk.sync, ack); err != nil {
				return err
			}
		}
	}
}

func retry(ctx context.Context, run func() error, name string) {
	for ctx.Err() == nil {
		err := run()
		if ctx.Err() != nil {
			return
		}
		log.Printf("%s interrupted: %v; retry in 5s", name, err)
		select {
		case <-ctx.Done():
			return
		case <-time.After(5 * time.Second):
		}
	}
}

func (b broker) serve(parent context.Context, trust string, queues []*queue, fail func(error)) error {
	svc, err := b.build(trust)
	if err != nil {
		return err
	}
	ctx, cancel := context.WithCancel(parent)
	defer cancel()
	// Transparent transport recovery keeps the existing receivers alive.
	svc.AddReconnectionListener(func(solace.ServiceEvent) {
		for _, q := range queues {
			q.stats.reconnects.Add(1)
		}
	})
	svc.AddServiceInterruptionListener(func(solace.ServiceEvent) { cancel() })
	defer svc.Disconnect()
	if err = svc.Connect(); err != nil {
		return err
	}
	var wg sync.WaitGroup
	for _, q := range queues {
		wg.Add(1)
		go func() {
			defer wg.Done()
			retry(ctx, func() error {
				r, err := svc.CreatePersistentMessageReceiverBuilder().WithMessageClientAcknowledgement().
					WithMissingResourcesCreationStrategy(config.PersistentReceiverDoNotCreateMissingResources).
					Build(resource.QueueDurableExclusive(q.Queue))
				if err != nil {
					return err
				}
				err = q.consume(ctx, r)
				// A failed append can leave a torn tail. Recover it before any further writes.
				if recovery := q.disk.restart(); recovery != nil {
					fail(fmt.Errorf("%s recovery: %w", q.label(), recovery))
				}
				return err
			}, q.label())
		}()
	}
	wg.Wait()
	return ctx.Err()
}
