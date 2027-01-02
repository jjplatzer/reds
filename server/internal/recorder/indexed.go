package recorder

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"encoding/json"
	"errors"
	"io"
	"os"
	"slices"

	"github.com/DataDog/zstd"
)

// A zstd skippable frame holds a space-padded JSON facility index. Each
// [offset,length] addresses one standalone frame in the same object. Readers
// can also decompress the entire object using an ordinary zstd decoder.
const indexPage = 4096
const skippableMagic = 0x184D2A50

type extent struct{ start, size int64 }

// Scan offsets first, then compress one facility at a time. This bounds
// native compressor memory independently of the number of active facilities.
func writeIndexed(dst, src *os.File, level int, count *lines) error {
	groups := make(map[string][]extent)
	var facilities []string
	var pos int64
	r := bufio.NewReaderSize(src, 128<<10)
	for {
		line, err := r.ReadBytes('\n')
		if err == io.EOF && len(line) == 0 {
			break
		}
		if err != nil {
			return err
		}
		var entry struct {
			Facility string `json:"facility"`
		}
		if err = json.Unmarshal(line, &entry); err != nil {
			return err
		}
		site := entry.Facility
		if site != "unknown" && ((len(site) != 4 && len(site) != 3) || !validSite(site)) {
			return errors.New("invalid facility in nationwide journal")
		}
		spans := groups[site]
		if len(spans) == 0 {
			facilities = append(facilities, site)
		}
		size := int64(len(line))
		if n := len(spans); n > 0 && spans[n-1].start+spans[n-1].size == pos {
			spans[n-1].size += size
		} else {
			spans = append(spans, extent{pos, size})
		}
		groups[site] = spans
		pos += size
		*count++
	}
	if len(facilities) == 0 {
		return errors.New("empty nationwide journal")
	}
	slices.Sort(facilities)
	// Reserve enough pages for the largest possible entries in a 512 MiB part.
	headerSize := (10 + len(facilities)*36 + indexPage - 1) / indexPage * indexPage
	offset, err := dst.Seek(int64(headerSize), io.SeekStart)
	if err != nil {
		return err
	}
	index := make(map[string][2]int64, len(facilities))
	buf := make([]byte, 64<<10)
	for _, site := range facilities {
		zw := zstd.NewWriterLevel(dst, level)
		for _, span := range groups[site] {
			n, err := io.CopyBuffer(zw, io.NewSectionReader(src, span.start, span.size), buf)
			if err == nil && n != span.size {
				err = io.ErrUnexpectedEOF
			}
			if err != nil {
				return errors.Join(err, zw.Close())
			}
		}
		if err := zw.Close(); err != nil {
			return err
		}
		end, err := dst.Seek(0, io.SeekCurrent)
		if err != nil {
			return err
		}
		index[site] = [2]int64{offset, end - offset}
		offset = end
	}
	raw, err := json.Marshal(index)
	if err != nil {
		return err
	}
	if len(raw) > headerSize-8 {
		return errors.New("facility index overflow")
	}
	header := bytes.Repeat([]byte{' '}, headerSize)
	binary.LittleEndian.PutUint32(header, skippableMagic)
	binary.LittleEndian.PutUint32(header[4:], uint32(headerSize-8))
	copy(header[8:], raw)
	_, err = dst.WriteAt(header, 0)
	return err
}
