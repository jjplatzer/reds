package recorder

import (
	"fmt"
	"os"
	"path/filepath"
	"strings"

	"github.com/google/uuid"
	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

// Each nationwide product has its own durable subscription, journal and
// archive prefix. Grouping by broker shares the SMES session across AT and SE.
func (feed Feed) nationalQueues(args []string) ([]*queue, bool, error) {
	drain := len(args) == 1 && args[0] == "--drain"
	if len(args) != 0 && !drain {
		return nil, false, fmt.Errorf("usage: %s [--drain]", strings.ToLower(feed.prefix()))
	}
	base, err := required(feed.prefix() + "_SPOOL")
	if err != nil {
		return nil, false, err
	}
	if !filepath.IsAbs(base) {
		return nil, false, fmt.Errorf("expected absolute %s_SPOOL", feed.prefix())
	}
	streams := []string{"DE"}
	if feed == SFDPS {
		streams = []string{"FIXM", "AIXM"}
		// Drain existing spools even after optional queues are disabled.
		for _, stream := range []string{"ERADP", "ERGMP"} {
			enabled := os.Getenv("SFDPS_"+stream+"_QUEUE") != ""
			if drain {
				_, err := os.Stat(filepath.Join(base, stream))
				if err != nil && !os.IsNotExist(err) {
					return nil, false, err
				}
				enabled = err == nil
			}
			if enabled {
				streams = append(streams, stream)
			}
		}
	} else if feed == SMES {
		streams = []string{"AT", "SE"}
	}
	var queues []*queue
	for _, stream := range streams {
		q := &queue{feed: feed, stream: stream, Spool: filepath.Join(base, stream), writer: uuid.NewString()}
		if !drain {
			q.Queue, err = required(feed.prefix() + "_" + stream + "_QUEUE")
			if err != nil {
				return nil, false, err
			}
			for _, prior := range queues {
				if prior.Queue == q.Queue {
					return nil, false, fmt.Errorf("%s requires distinct queues", feed.prefix())
				}
			}
			if err = os.MkdirAll(q.Spool, 0700); err != nil {
				return nil, false, err
			}
		}
		queues = append(queues, q)
	}
	return queues, drain, nil
}

// Nationwide queue names may contain an account identifier.
func (q *queue) label() string {
	if q.stream != "" {
		return q.stream
	}
	return q.Queue
}

func (q *queue) recordNational(d *delivery, h sdt.Map) error {
	if q.feed == SFDPS {
		return q.recordSFDPS(d, h)
	}
	if typ, ok := h["msgType"].(string); ok && typ != "" && typ != q.stream {
		return fmt.Errorf("unexpected msgType on %s queue; check subscription", q.stream)
	}
	airport, _ := h["airport"].(string)
	airport = strings.ToUpper(strings.TrimSpace(airport))
	if len(airport) != 4 || !validSite(airport) {
		airport = "unknown"
	}
	d.Facility = airport
	d.Headers = recordHeaders(h, true)
	return q.disk.write(d.Received, []string{q.stream}, d)
}
