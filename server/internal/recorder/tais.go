package recorder

import (
	"encoding/xml"
	"io"
	"strings"

	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

// GetProperties returns a freshly decoded map. Keep only JMSDD Rev E
// scalar properties so unrelated broker metadata never enters the archive.
func taisHeaders(props sdt.Map) sdt.Map { return recordHeaders(props, false) }

func recordHeaders(props sdt.Map, national bool) sdt.Map {
	for key, value := range props {
		switch key {
		case "airport", "clientID":
			if !national {
				delete(props, key)
				continue
			}
			fallthrough
		case "msgType", "version", "timestamp", "tracon", "srcTracon", "srcVersion",
			"sendTo", "blockAtFAA", "msgSeqID", "globalID", "mex", "starsTime",
			"starsSeqNum", "starsSourceID", "starsTimeSync", "safaRcvTimestamp",
			"safaTimeSync", "persistent", "timeline", "ttl", "pubNode":
			switch value.(type) {
			case string, bool, int, int8, int16, int32, int64, uint, uint8, uint16, uint32, uint64:
				continue
			}
		}
		delete(props, key)
	}
	return props
}

// Only inspect direct children. Most messages have src before the first
// record, so parsing stops before the large track and flight-plan sections.
func header(r io.Reader) (*string, string) {
	dec := xml.NewDecoder(r)
	var root *string
	site := "unknown"
	for {
		tok, err := dec.Token()
		if err != nil {
			break
		}
		switch t := tok.(type) {
		case xml.StartElement:
			name := t.Name.Local
			if root == nil {
				root = &name
				continue
			}
			if name != "src" && name != "srcTracon" && name != "tracon" {
				if dec.Skip() != nil {
					return root, site
				}
				continue
			}
			var value string
			if dec.DecodeElement(&value, &t) != nil {
				return root, site
			}
			value = strings.ToUpper(strings.TrimSpace(value))
			if !validSite(value) {
				continue
			}
			if name == "src" {
				return root, value
			}
			if site == "unknown" || name == "srcTracon" {
				site = value
			}
		case xml.EndElement:
			return root, site
		}
	}
	return root, site
}

func validSite(s string) bool {
	if len(s) == 0 || len(s) > 12 {
		return false
	}
	for _, c := range s {
		if !(c >= 'A' && c <= 'Z' || c >= '0' && c <= '9') {
			return false
		}
	}
	return true
}
