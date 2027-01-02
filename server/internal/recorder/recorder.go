package recorder

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"log"
	"net/url"
	"os"
	"os/signal"
	"path/filepath"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"syscall"
	"time"

	"github.com/aws/aws-sdk-go-v2/config"
	"github.com/aws/aws-sdk-go-v2/service/s3"
	"github.com/google/uuid"
)

// Process-lifetime totals. The receiver, uploader and SDK callbacks run independently.
type counters struct {
	received, acknowledged, redelivered, archived atomic.Uint64
	payloadBytes, compressedBytes, reconnects     atomic.Uint64
}

func report(queues []*queue) {
	for _, q := range queues {
		c := &q.stats
		log.Printf("queue=%s received=%d acknowledged=%d redelivered=%d archived=%d payload_bytes=%d compressed_bytes=%d reconnects=%d",
			q.label(), c.received.Load(), c.acknowledged.Load(), c.redelivered.Load(), c.archived.Load(), c.payloadBytes.Load(), c.compressedBytes.Load(), c.reconnects.Load())
	}
}

type Feed int

const (
	TAIS Feed = iota
	ITWS
	SMES
	TDES
	SFDPS
)

func (f Feed) prefix() string {
	return [...]string{"TAIS", "ITWS", "SMES", "TDES", "SFDPS"}[f]
}

type queue struct {
	feed        Feed
	stream      string
	stats       counters
	started     bool
	Queue       string `json:"queue"`
	Spool       string `json:"spool"`
	HostEnv     string `json:"jmsUrlEnv"`
	UserEnv     string `json:"usernameEnv"`
	PasswordEnv string `json:"passwordEnv"`
	VPNEnv      string `json:"vpnEnv"`
	writer      string
	sequence    uint64
	disk        *spool
}

func required(name string) (string, error) {
	value := os.Getenv(name)
	if strings.TrimSpace(value) == "" {
		return "", fmt.Errorf("missing %s", name)
	}
	return value, nil
}

func (q *queue) resolve() (broker, error) {
	var b broker
	for _, field := range []struct {
		name, def string
		dest      *string
	}{
		{q.HostEnv, q.feed.prefix() + "_JMS_URL", &b.host}, {q.VPNEnv, q.feed.prefix() + "_VPN", &b.vpn},
		{q.UserEnv, "SCDS_USERNAME", &b.user}, {q.PasswordEnv, "SCDS_PASSWORD", &b.password},
	} {
		name := field.name
		if name == "" {
			name = field.def
		}
		value, err := required(name)
		if err != nil {
			return b, err
		}
		*field.dest = value
	}
	hosts := strings.Split(b.host, ",")
	for i, host := range hosts {
		u, err := url.Parse(strings.TrimSpace(host))
		if err != nil || u.Hostname() == "" || (u.Scheme != "smfs" && u.Scheme != "tcps") ||
			u.User != nil || u.Path != "" || u.RawQuery != "" || u.Fragment != "" || strings.HasSuffix(u.Host, ":") {
			return b, errors.New("expected TLS broker URL (smfs:// or tcps://)")
		}
		if port := u.Port(); port != "" {
			n, err := strconv.Atoi(port)
			if err != nil || n < 1 || n > 65535 {
				return b, errors.New("invalid TLS port")
			}
		}
		hosts[i] = "tcps://" + u.Host
	}
	b.host = strings.Join(hosts, ",")
	return b, nil
}

func readQueues(args []string) ([]*queue, bool, error) {
	var queues []*queue
	drain := false
	switch {
	case len(args) == 0:
		dir, err := required("TAIS_SPOOL")
		if err != nil {
			return nil, false, err
		}
		name, err := required("TAIS_QUEUE")
		if err != nil {
			return nil, false, err
		}
		if err = os.MkdirAll(dir, 0700); err != nil {
			return nil, false, err
		}
		queues = []*queue{{Queue: name, Spool: dir}}
	case len(args) == 2 && (args[0] == "--queues" || args[0] == "--drain"):
		drain = args[0] == "--drain"
		raw, err := os.ReadFile(args[1])
		if err != nil {
			return nil, false, err
		}
		if err = json.Unmarshal(raw, &queues); err != nil {
			return nil, false, err
		}
	default:
		return nil, false, errors.New("usage: tais [--queues|--drain queues.json]")
	}
	if len(queues) == 0 {
		return nil, false, errors.New("empty queue list")
	}
	names, paths := map[string]bool{}, map[string]bool{}
	for _, q := range queues {
		if q == nil || !filepath.IsAbs(q.Spool) {
			return nil, false, errors.New("expected absolute spool directory")
		}
		q.Queue = strings.TrimSpace(q.Queue)
		path, err := filepath.EvalSymlinks(q.Spool)
		if err != nil {
			return nil, false, err
		}
		info, err := os.Stat(path)
		if err != nil || !info.IsDir() || q.Queue == "" || names[q.Queue] || paths[path] {
			return nil, false, errors.New("expected distinct queue names and existing spool directories")
		}
		names[q.Queue] = true
		paths[path] = true
		q.Spool = path
		q.writer = uuid.NewString()
	}
	return queues, drain, nil
}

func (feed Feed) run(parent context.Context, args []string) error {
	var queues []*queue
	var drain bool
	var err error
	switch feed {
	case SMES, TDES, SFDPS:
		queues, drain, err = feed.nationalQueues(args)
	case ITWS:
		queues, drain, err = itwsQueue(args)
	default:
		queues, drain, err = readQueues(args)
	}
	if err != nil {
		return err
	}
	bucket, err := required(feed.prefix() + "_BUCKET")
	if err != nil {
		return err
	}
	groups := map[broker][]*queue{}
	trust := os.Getenv(feed.prefix() + "_TRUST_STORE")
	if trust == "" {
		trust = "/etc/ssl/certs"
	}
	if !drain {
		for _, q := range queues {
			b, err := q.resolve()
			if err != nil {
				return fmt.Errorf("%s: %w", q.label(), err)
			}
			groups[b] = append(groups[b], q)
		}
	}
	cfg, err := config.LoadDefaultConfig(parent)
	if err != nil {
		return err
	}
	if cfg.Region == "" {
		return errors.New("missing AWS region")
	}
	u := uploader{client: s3.NewFromConfig(cfg), bucket: bucket, level: 1, wake: make(chan struct{}, 1)}
	for _, q := range queues {
		q.disk, err = openSpool(q.Spool, u.wake)
		if err != nil {
			return err
		}
		defer q.disk.close()
		if q.stream != "" {
			// AT alone exceeded 200 MiB of raw JSONL in five minutes.
			q.disk.partLimit = 512 << 20
			// Leave room for other services and pending compression on this host.
			q.disk.minFree = 8 << 30
		}
	}
	defer report(queues)
	if drain {
		return u.drain(parent, queues)
	}
	ctx, cancel := context.WithCancelCause(parent)
	defer cancel(nil)
	var wg sync.WaitGroup
	wg.Add(2)
	go func() {
		defer wg.Done()
		tick := time.NewTicker(time.Minute)
		defer tick.Stop()
		for {
			select {
			case <-ctx.Done():
				return
			case <-tick.C:
				report(queues)
			}
		}
	}()
	go func() { defer wg.Done(); u.run(ctx, queues) }()
	for b, group := range groups {
		wg.Add(1)
		go func() {
			defer wg.Done()
			retry(ctx, func() error { return b.serve(ctx, trust, group, cancel) }, "broker")
		}()
	}
	wg.Wait()
	if parent.Err() != nil {
		return nil
	}
	return context.Cause(ctx)
}

func Main(feed Feed) {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()
	if err := feed.run(ctx, os.Args[1:]); err != nil {
		log.Fatal(err)
	}
}
