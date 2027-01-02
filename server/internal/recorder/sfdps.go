package recorder

import (
	"fmt"
	"strings"

	"solace.dev/go/messaging/pkg/solace/message/sdt"
)

// JMSDD 4309-001 Rev G tables 5-1, 5-2 and 5-4. HA and DBRTAI require ERADP.
var sfdpsTypes = map[string]string{
	"FIXM":  "FlightFIXM",
	"AIXM":  "AirspaceAIXM",
	"ERADP": "ERADP",
	"ERGMP": "ERGMP",
}

func (q *queue) recordSFDPS(d *delivery, h sdt.Map) error {
	typ, _ := h["FDPS_DataType"].(string)
	if typ == "" || typ != sfdpsTypes[q.stream] {
		return fmt.Errorf("unexpected FDPS_DataType on %s queue; check subscription", q.stream)
	}
	center, _ := h["FDPS_SourceFacility"].(string)
	center = strings.ToUpper(strings.TrimSpace(center))
	if len(center) != 3 || !validSite(center) {
		center = "unknown"
	}
	d.Facility = center
	// Keep track batches intact. Preserve source, timing, filtering and sequence
	// metadata without storing routing destinations or broker account names.
	d.Headers = sdt.Map{}
	for key, v := range h {
		switch key {
		case "DEX_SOURCE_TYPE", "FDPS_SourceFacility", "FDPS_SourceSystem", "FDPS_DataType", "FDPS_MessageType",
			"FDPS_Sensitive", "FDPS_BlockAtFAA", "FDPS_Restricted", "FDPS_SequenceNo", "FDPS_Authoritative",
			"FDPS_SentTime", "FDPS_SentTimeEpoch", "FDPS_RcvdTime", "FDPS_RcvdTimeEpoch", "FDPS_OneMinFreq",
			"FDPS_Recon", "FDPS_FlightOperator", "FDPS_FlightId", "FDPS_Origin", "FDPS_DestId", "propEnhancedData":
			switch v.(type) {
			case string, bool, int, int8, int16, int32, int64, uint, uint8, uint16, uint32, uint64:
				d.Headers[key] = v
			}
		}
	}
	return q.disk.write(d.Received, []string{q.stream}, d)
}
