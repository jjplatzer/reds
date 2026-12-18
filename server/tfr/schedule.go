package main

import (
	"context"
	"encoding/json"
	"encoding/xml"
	"errors"
	"fmt"
	"io"
	"math"
	"net/http"
	"net/url"
	"slices"
	"sort"
	"strconv"
	"strings"
	"sync"
	"sync/atomic"
	"time"
)

// Intervals are half-open, UTC, and tied to the specific drawable WFS geometry.
// An empty interval list is valid only for explicitly indefinite restrictions.
type activationInterval struct {
	Start time.Time `json:"start"`
	End   time.Time `json:"end"`
}
type activation struct {
	AreaIndices []int                `json:"areaIndices,omitempty"`
	Known       bool                 `json:"known"`
	Intervals   []activationInterval `json:"intervals,omitempty"`
	Indefinite  bool                 `json:"indefinite,omitempty"`
}
type xmlVertex struct {
	Lat string `xml:"geoLat"`
	Lon string `xml:"geoLong"`
}
type xmlSchedule struct {
	Separate   string `xml:"isTimeSeparate"`
	Start      string `xml:"dateEffective"`
	End        string `xml:"dateExpire"`
	ClockStart string `xml:"startTime"`
	ClockEnd   string `xml:"endTime"`
	DayCode    string `xml:"dayCode"`
}

// Keep FAA altitude reference codes, units and inclusion flags verbatim.
type altitudeLimits struct {
	Lower          string `xml:"aseTFRArea>valDistVerLower" json:"lower,omitempty"`
	LowerReference string `xml:"aseTFRArea>codeDistVerLower" json:"lowerReference,omitempty"`
	LowerUnit      string `xml:"aseTFRArea>uomDistVerLower" json:"lowerUnit,omitempty"`
	LowerInclusive string `xml:"aseTFRArea>codeExclVerLower" json:"lowerInclusion,omitempty"`
	Upper          string `xml:"aseTFRArea>valDistVerUpper" json:"upper,omitempty"`
	UpperReference string `xml:"aseTFRArea>codeDistVerUpper" json:"upperReference,omitempty"`
	UpperUnit      string `xml:"aseTFRArea>uomDistVerUpper" json:"upperUnit,omitempty"`
	UpperInclusive string `xml:"aseTFRArea>codeExclVerUpper" json:"upperInclusion,omitempty"`
}
type xmlArea struct {
	altitudeLimits
	ID        string        `xml:"aseTFRArea>AseUid>codeId"`
	Scheduled string        `xml:"aseTFRArea>isScheduledTfrArea"`
	DayCode   string        `xml:"aseTFRArea>dayCode"`
	Schedules []xmlSchedule `xml:"aseTFRArea>ScheduleGroup"`
	Vertices  []xmlVertex   `xml:"abdMergedArea>Avx"`
}
type xmlNotice struct {
	XMLName xml.Name `xml:"XNOTAM-Update"`
	Notices []struct {
		Start string    `xml:"dateEffective"`
		End   string    `xml:"dateExpire"`
		Areas []xmlArea `xml:"TfrNot>TFRAreaGroup"`
	} `xml:"Not"`
}

// FAA XML nesting varies; use the TfrNot subtree rather than assuming the
// notice's wrapper name. Encoding/xml can identify nested elements via path.
type xmlDocument struct {
	XMLName xml.Name         `xml:"XNOTAM-Update"`
	Notices []xmlNoticeEntry `xml:"Group>Add>Not"`
}
type xmlNoticeEntry struct {
	Year      string    `xml:"NotUid>dateIndexYear"`
	Sequence  string    `xml:"NotUid>noSeqNo"`
	Start     string    `xml:"dateEffective"`
	End       string    `xml:"dateExpire"`
	LocalName string    `xml:"NotUid>txtLocalName"`
	City      string    `xml:"AffLocGroup>txtNameCity"`
	Areas     []xmlArea `xml:"TfrNot>TFRAreaGroup"`
}

func xmlUTC(s string) (time.Time, error) {
	if strings.TrimSpace(s) == "" {
		return time.Time{}, nil
	}
	for _, layout := range []string{"2006-01-02T15:04:05", time.RFC3339, "2006-01-02T15:04:05.000"} {
		if t, e := time.Parse(layout, strings.TrimSpace(s)); e == nil {
			return t.UTC(), nil
		}
	}
	return time.Time{}, fmt.Errorf("unsupported FAA timestamp %q", s)
}
func parseDegree(v string) (float64, error) {
	v = strings.TrimSpace(strings.ToUpper(v))
	if len(v) < 2 {
		return 0, errors.New("empty coordinate")
	}
	dir := v[len(v)-1]
	n, e := strconv.ParseFloat(v[:len(v)-1], 64)
	if e != nil {
		return 0, e
	}
	if dir != 'N' && dir != 'S' && dir != 'E' && dir != 'W' {
		return 0, errors.New("unknown hemisphere")
	}
	if dir == 'W' || dir == 'S' {
		n = -n
	}
	return n, nil
}

type outerRing [][2]float64

func openRing(points outerRing) outerRing {
	if len(points) > 1 && points[0] == points[len(points)-1] {
		return points[:len(points)-1]
	}
	return points
}

// At sub-metre distances a local tangent plane suffices. Compare distances
// directly: even millimetres can cross a decimal rounding boundary.
func sameVertex(a, b [2]float64, tolerance float64) bool {
	if a == b {
		return true
	}
	const metresPerDegree = 6371000 * math.Pi / 180
	dy := (a[1] - b[1]) * metresPerDegree
	if tolerance == 0 || math.Abs(dy) > tolerance {
		return false
	}
	dx := math.Remainder(a[0]-b[0], 360) * metresPerDegree * math.Cos((a[1]+b[1])*math.Pi/360)
	return dx*dx+dy*dy <= tolerance*tolerance
}

// A cyclic alignment pairs each vertex exactly once and preserves edges.
// XML schedules are combined only for identical footprints.
func (r outerRing) matches(other outerRing, tolerance float64) bool {
	n := len(r)
	if n != len(other) || n < 3 {
		return false
	}
	for start, point := range other {
		if !sameVertex(r[0], point, tolerance) {
			continue
		}
		for _, step := range []int{1, -1} {
			i := 1
			for i < n && sameVertex(r[i], other[(start+n+i*step)%n], tolerance) {
				i++
			}
			if i == n {
				return true
			}
		}
	}
	return false
}

type scheduledArea struct {
	ring outerRing
	activation
}
type areaSchedules []scheduledArea

func (areas areaSchedules) match(r outerRing) (activation, bool) {
	var result activation
	found := false
	for _, a := range areas {
		if !r.matches(a.ring, 0.5) {
			continue
		}
		if found {
			// Distinct XML areas are both plausible.
			return activation{}, false
		}
		result, found = a.activation, true
	}
	return result, found
}

func areaRing(a xmlArea) (outerRing, error) {
	if len(a.Vertices) < 3 {
		return nil, nil
	}
	pts := make([][2]float64, 0, len(a.Vertices))
	for _, v := range a.Vertices {
		lat, e := parseDegree(v.Lat)
		if e != nil {
			return nil, e
		}
		lon, e := parseDegree(v.Lon)
		if e != nil {
			return nil, e
		}
		pts = append(pts, [2]float64{lon, lat})
	}
	return openRing(pts), nil
}
func wfsOuterRings(raw json.RawMessage) ([]outerRing, error) {
	var g struct {
		Type        string          `json:"type"`
		Coordinates json.RawMessage `json:"coordinates"`
	}
	if e := json.Unmarshal(raw, &g); e != nil {
		return nil, e
	}
	var polys [][][][]float64
	switch g.Type {
	case "Polygon":
		var rings [][][]float64
		if e := json.Unmarshal(g.Coordinates, &rings); e != nil {
			return nil, e
		}
		polys = append(polys, rings)
	case "MultiPolygon":
		if e := json.Unmarshal(g.Coordinates, &polys); e != nil {
			return nil, e
		}
	default:
		return nil, errors.New("unsupported geometry")
	}
	out := make([]outerRing, 0, len(polys))
	for _, rings := range polys {
		if len(rings) == 0 {
			return nil, errors.New("empty rings")
		}
		p := make([][2]float64, 0, len(rings[0]))
		for _, c := range rings[0] {
			if len(c) != 2 {
				return nil, errors.New("bad vertex")
			}
			p = append(p, [2]float64{c[0], c[1]})
		}
		out = append(out, openRing(p))
	}
	return out, nil
}
func clipInterval(x activationInterval, lo, hi time.Time) (activationInterval, bool) {
	if !lo.IsZero() && x.Start.Before(lo) {
		x.Start = lo
	}
	if !hi.IsZero() && x.End.After(hi) {
		x.End = hi
	}
	return x, x.End.After(x.Start)
}

var errUnsupported = errors.New("unsupported recurrence")

func parseSchedule(start, end time.Time, a xmlArea) (activation, error) {
	result := activation{Known: true}
	if strings.EqualFold(a.Scheduled, "TRUE") && len(a.Schedules) == 0 {
		return activation{}, errors.New("scheduled area without ScheduleGroup")
	}
	if !start.IsZero() && !end.IsZero() && !end.After(start) {
		return activation{}, errors.New("invalid notice validity")
	}
	if len(a.Schedules) > 1 {
		for _, group := range a.Schedules {
			single := a
			single.Schedules = []xmlSchedule{group}
			part, err := parseSchedule(start, end, single)
			if errors.Is(err, errUnsupported) {
				result.Known = false
				continue
			}
			if err != nil {
				return activation{}, err
			}
			result.Intervals = append(result.Intervals, part.Intervals...)
			if len(result.Intervals) > 4000 {
				return activation{}, fmt.Errorf("%w: exceeds 4000 intervals", errUnsupported)
			}
		}
		return result, nil
	}
	if len(a.Schedules) == 0 {
		if !start.IsZero() && !end.IsZero() {
			result.Intervals = []activationInterval{{start, end}}
			return result, nil
		}
		if end.IsZero() {
			result.Indefinite = start.IsZero()
			if !start.IsZero() {
				result.Intervals = []activationInterval{{start, time.Date(9999, 1, 1, 0, 0, 0, 0, time.UTC)}}
			}
			return result, nil
		}
		return activation{}, fmt.Errorf("%w: end without start", errUnsupported)
	}
	for _, s := range a.Schedules {
		lo, e := xmlUTC(s.Start)
		if e != nil {
			return activation{}, e
		}
		hi, e := xmlUTC(s.End)
		if e != nil {
			return activation{}, e
		}
		if lo.IsZero() || (!start.IsZero() && lo.Before(start)) {
			lo = start
		}
		if hi.IsZero() || (!end.IsZero() && hi.After(end)) {
			hi = end
		}
		recurring := strings.EqualFold(s.Separate, "TRUE") || strings.EqualFold(a.Scheduled, "TRUE")
		if hi.IsZero() && !lo.IsZero() && !recurring {
			hi = time.Date(9999, 12, 31, 23, 59, 59, 0, time.UTC)
		}
		if lo.IsZero() || hi.IsZero() {
			return activation{}, fmt.Errorf("%w: incomplete validity bounds", errUnsupported)
		}
		if !hi.After(lo) {
			return activation{}, errors.New("invalid schedule validity")
		}
		if recurring {
			day := strings.TrimSpace(s.DayCode)
			if day == "" {
				day = a.DayCode
			}
			if day != "" && !strings.EqualFold(day, "daily") {
				return activation{}, fmt.Errorf("%w: dayCode %q", errUnsupported, day)
			}
			cs, e := xmlUTC(s.ClockStart)
			if e != nil {
				return activation{}, e
			}
			ce, e := xmlUTC(s.ClockEnd)
			if e != nil {
				return activation{}, e
			}
			if cs.IsZero() || ce.IsZero() {
				return activation{}, errors.New("missing recurring clock")
			}
			// Start on previous day as overnight cycles can extend into the first day.
			for d := time.Date(lo.Year(), lo.Month(), lo.Day(), 0, 0, 0, 0, time.UTC).AddDate(0, 0, -1); d.Before(hi); d = d.AddDate(0, 0, 1) {
				x := activationInterval{d.Add(time.Duration(cs.Hour())*time.Hour + time.Duration(cs.Minute())*time.Minute + time.Duration(cs.Second())*time.Second), d.Add(time.Duration(ce.Hour())*time.Hour + time.Duration(ce.Minute())*time.Minute + time.Duration(ce.Second())*time.Second)}
				if !x.End.After(x.Start) {
					x.End = x.End.AddDate(0, 0, 1)
				}
				if clipped, ok := clipInterval(x, lo, hi); ok {
					result.Intervals = append(result.Intervals, clipped)
				}
				if len(result.Intervals) > 4000 {
					return activation{}, fmt.Errorf("%w: exceeds 4000 intervals", errUnsupported)
				}
			}
		} else {
			result.Intervals = append(result.Intervals, activationInterval{lo, hi})
		}
	}
	return result, nil
}
func extractAreaSchedules(raw []byte) (areaSchedules, error) {
	raw = []byte(strings.TrimPrefix(string(raw), "\ufeff"))
	var root xmlDocument
	if e := xml.Unmarshal(raw, &root); e != nil {
		return nil, e
	}
	return joinAreas(root, "", nil)
}

type noticeArea struct {
	Altitudes altitudeLimits `json:"altitudes"`
	ID        string         `json:"id"`
	Schedule  activation     `json:"schedule"`
}

func joinAreas(root xmlDocument, id string, records *[]noticeArea) (areaSchedules, error) {
	if len(root.Notices) == 0 {
		return nil, errors.New("missing NOTAM")
	}
	out := areaSchedules{}
	total := 0
	for _, n := range root.Notices {
		total += len(n.Areas)
	}
	for _, n := range root.Notices {
		if id != "" {
			year, e := strconv.Atoi(n.Year)
			seq, e2 := strconv.Atoi(n.Sequence)
			if e != nil || e2 != nil || fmt.Sprintf("%d/%04d", year%10, seq) != id || len(n.Areas) == 0 {
				return nil, fmt.Errorf("missing areas or wrong XML identity for %s", id)
			}
		}
		start, e := xmlUTC(n.Start)
		if e != nil {
			return nil, e
		}
		end, e := xmlUTC(n.End)
		if e != nil {
			return nil, e
		}
		for _, area := range n.Areas {
			if id != "" && strings.TrimSpace(area.ID) == "" {
				return nil, errors.New("missing FAA area identifier")
			}
			value, e := parseSchedule(start, end, area)
			if e != nil && !errors.Is(e, errUnsupported) {
				return nil, e
			}
			if records != nil {
				*records = append(*records, noticeArea{ID: area.ID, Schedule: value, Altitudes: area.altitudeLimits})
			}
			ring, e := areaRing(area)
			if e != nil {
				return nil, e
			}
			if len(ring) == 0 && total != 1 {
				continue
			}
			index := slices.IndexFunc(out, func(a scheduledArea) bool { return ring.matches(a.ring, 0) })
			if index < 0 {
				index = len(out)
				out = append(out, scheduledArea{ring: ring, activation: activation{Known: true}})
			}
			prior := &out[index].activation
			if records != nil {
				prior.AreaIndices = append(prior.AreaIndices, len(*records)-1)
			}
			prior.Known = prior.Known && value.Known
			prior.Indefinite = prior.Indefinite || value.Indefinite
			prior.Intervals = append(prior.Intervals, value.Intervals...)
		}
	}
	return out, nil
}

// extractTFRLocalName reads the FAA's operator-facing name independently
// of its activation areas. Missing names are permitted (use client fallback).
func extractTFRLocalName(raw []byte) (string, error) {
	name, _, err := extractTFRNames(raw)
	return name, err
}

// The FAA's txtLocalName can be a date code (e.g. 261020-261030), so use
// the actual AffLocGroup city for the operator-facing location instead.
func extractTFRNames(raw []byte) (localName, city string, err error) {
	raw = []byte(strings.TrimPrefix(string(raw), "\ufeff"))
	var doc xmlDocument
	if err := xml.Unmarshal(raw, &doc); err != nil {
		return "", "", err
	}
	if doc.XMLName.Local != "XNOTAM-Update" {
		return "", "", errors.New("not XNOTAM XML")
	}
	for _, notice := range doc.Notices {
		localName = strings.TrimSpace(notice.LocalName)
		city = strings.TrimSpace(notice.City)
		if localName != "" || city != "" {
			return localName, city, nil
		}
	}
	return "", "", nil
}

func decodeDetail(raw string, doc *xmlDocument) error {
	dec := xml.NewDecoder(strings.NewReader(strings.TrimPrefix(raw, "\ufeff")))
	if err := dec.Decode(doc); err != nil {
		return err
	}
	for {
		token, err := dec.Token()
		if err == io.EOF {
			return nil
		}
		if err != nil {
			return err
		}
		switch x := token.(type) {
		case xml.CharData:
			if strings.TrimSpace(string(x)) == "" {
				continue
			}
		case xml.Comment, xml.ProcInst:
			continue
		}
		return errors.New("unexpected data after FAA XML document")
	}
}

const defaultDetailURL = "https://tfr.faa.gov/download/detail_%s.xml"

// Fetch XML for every listed NOTAM, including notices without WFS polygons. An incomplete upstream refresh is not
// published: the last successful snapshot remains available, marked stale.
func (m *mirror) annotateSchedules(ctx context.Context, raw []byte, listed map[string]bool, documents map[string]detailFile) ([]byte, error) {
	var root map[string]json.RawMessage
	if err := json.Unmarshal(raw, &root); err != nil {
		return nil, err
	}
	var features []map[string]json.RawMessage
	if err := json.Unmarshal(root["features"], &features); err != nil {
		return nil, err
	}
	if len(features) == 0 && len(listed) == 0 {
		return raw, nil
	}
	byID := map[string][]int{}
	for i, f := range features {
		var props struct {
			Key string `json:"NOTAM_KEY"`
		}
		if err := json.Unmarshal(f["properties"], &props); err != nil {
			return nil, err
		}
		byID[shortNOTAM(props.Key)] = append(byID[shortNOTAM(props.Key)], i)
	}
	for id := range byID {
		if !listed[id] {
			return nil, fmt.Errorf("WFS notice %s missing from list", id)
		}
	}
	for id := range listed {
		if _, ok := byID[id]; !ok {
			byID[id] = nil
		}
	}
	if len(byID) > 200 {
		return nil, errors.New("too many TFR details in one refresh")
	}
	ids := make([]string, 0, len(byID))
	for id := range byID {
		ids = append(ids, id)
	}
	sort.Strings(ids)
	type result struct {
		doc   detailFile
		id    string
		areas areaSchedules
		name  string
		city  string
		err   error
	}
	results := make(chan result, len(ids))
	workers := m.cfg.Workers
	if workers == 0 {
		workers = 3
	}
	sem := make(chan struct{}, workers)
	previous := m.snapshot().Details
	var total atomic.Int64
	var wg sync.WaitGroup
	for _, id := range ids {
		wg.Add(1)
		go func(id string) {
			defer wg.Done()
			select {
			case sem <- struct{}{}:
			case <-ctx.Done():
				results <- result{id: id, err: ctx.Err()}
				return
			}
			defer func() { <-sem }()
			template := m.cfg.DetailURL
			if template == "" {
				template = defaultDetailURL
			}
			// Only the verified FAA short NOTAM ID is interpolated into the path.
			safe := strings.ReplaceAll(id, "/", "_")
			if !validDetailID(id) {
				results <- result{id: id, err: errors.New("invalid NOTAM ID")}
				return
			}
			endpoint := fmt.Sprintf(template, url.PathEscape(safe))
			req, e := http.NewRequestWithContext(ctx, "GET", endpoint, nil)
			if e != nil {
				results <- result{id: id, err: e}
				return
			}
			req.Header.Set("Accept", "application/xml, text/xml")
			old := previous[id]
			if old.ETag != "" {
				req.Header.Set("If-None-Match", old.ETag)
			} else if old.Modified != "" {
				req.Header.Set("If-Modified-Since", old.Modified)
			}
			resp, e := m.httpClient.Do(req)
			if e != nil {
				results <- result{id: id, err: e}
				return
			}
			defer resp.Body.Close()
			doc := detailFile{}
			if resp.StatusCode == http.StatusNotModified && (old.ETag != "" || old.Modified != "") {
				doc = old
			} else {
				if resp.StatusCode != http.StatusOK {
					results <- result{id: id, err: fmt.Errorf("detail HTTP %s", resp.Status)}
					return
				}
				content, e := io.ReadAll(io.LimitReader(resp.Body, 2<<20+1))
				if e != nil {
					results <- result{id: id, err: e}
					return
				}
				if len(content) > 2<<20 {
					results <- result{id: id, err: errors.New("detail XML too large")}
					return
				}
				doc = detailFile{XML: string(content), ETag: resp.Header.Get("ETag"), Modified: resp.Header.Get("Last-Modified")}
			}
			if total.Add(int64(len(doc.XML))) > 32<<20 {
				results <- result{id: id, err: errors.New("aggregate XML exceeds 32 MiB")}
				return
			}
			var root xmlDocument
			if e := decodeDetail(doc.XML, &root); e != nil {
				results <- result{id: id, err: e}
				return
			}
			doc.Areas = nil
			areas, e := joinAreas(root, id, &doc.Areas)
			if e != nil {
				results <- result{id: id, err: e}
				return
			}
			notice := root.Notices[0]
			results <- result{doc: doc, id: id, areas: areas, name: strings.TrimSpace(notice.LocalName), city: strings.TrimSpace(notice.City)}
		}(id)
	}
	wg.Wait()
	close(results)
	details := map[string]areaSchedules{}
	localNames := map[string]string{}
	cities := map[string]string{}
	for r := range results {
		if r.err != nil {
			return nil, fmt.Errorf("detail %s: %w", r.id, r.err)
		}
		documents[r.id] = r.doc
		details[r.id] = r.areas
		localNames[r.id] = r.name
		cities[r.id] = r.city
	}

	for id, indices := range byID {
		schedules := details[id]
		for _, i := range indices {
			var rawGeo json.RawMessage = features[i]["geometry"]
			rings, e := wfsOuterRings(rawGeo)
			if e != nil {
				return nil, e
			}
			combined := activation{Known: true}
			partSchedules := make([]activation, len(rings))
			for part, ring := range rings {
				a, ok := schedules.match(ring)
				// Only a single feature/single area can omit XML geometry.
				if len(indices) == 1 && len(rings) == 1 && len(schedules) == 1 && len(schedules[0].ring) == 0 {
					a, ok = schedules[0].activation, true
				}
				if !ok {
					combined.Known = false
					continue
				}
				partSchedules[part] = a

				combined.Known = combined.Known && a.Known
				combined.Indefinite = combined.Indefinite || a.Indefinite
				combined.Intervals = append(combined.Intervals, a.Intervals...)
			}
			// An unmatched polygon remains explicitly unknown: never infer schedule
			// from a neighboring polygon, NOTAM's broad validity, or feature order.
			props := map[string]json.RawMessage{}
			if e := json.Unmarshal(features[i]["properties"], &props); e != nil {
				return nil, e
			}
			encoded, e := json.Marshal(combined)
			if e != nil {
				return nil, e
			}
			props["TFR_SCHEDULE"] = encoded
			partsRaw, e := json.Marshal(partSchedules)
			if e != nil {
				return nil, e
			}
			props["TFR_PART_SCHEDULES"] = partsRaw
			if name := localNames[id]; name != "" {
				// Keep the source NOTAM and geometry identifiers unchanged.
				nameJSON, e := json.Marshal(name)
				if e != nil {
					return nil, e
				}
				props["TFR_LOCAL_NAME"] = nameJSON
			}
			if city := cities[id]; city != "" {
				cityJSON, e := json.Marshal(city)
				if e != nil {
					return nil, e
				}
				props["TFR_CITY"] = cityJSON
			}
			encoded, e = json.Marshal(props)
			if e != nil {
				return nil, e
			}
			features[i]["properties"] = encoded
		}
	}

	b, e := json.Marshal(features)
	if e != nil {
		return nil, e
	}
	root["features"] = b
	return json.Marshal(root)
}
func validDetailID(id string) bool {
	parts := strings.Split(id, "/")
	if len(parts) != 2 || len(parts[0]) != 1 || len(parts[1]) != 4 {
		return false
	}
	for _, p := range parts {
		for _, c := range p {
			if c < '0' || c > '9' {
				return false
			}
		}
	}
	return true
}
