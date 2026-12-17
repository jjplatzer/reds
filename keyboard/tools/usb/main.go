// The desktop starts one helper for the explicitly assigned window. No TCP
// listener, port forwarding process or network-connected devices on the Mac.
package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"encoding/xml"
	"fmt"
	"io"
	"math/bits"
	"net"
	"os"
	"strings"
	"time"
)

const port = 9876

// usbmuxd plist protocol. Each request uses a fresh socket. After Connect
// succeeds this same socket carries raw application bytes.
type node struct {
	XMLName  xml.Name
	Text     string `xml:",chardata"`
	Children []node `xml:",any"`
}

func (n node) get(key string) node {
	for i := 0; i+1 < len(n.Children); i += 2 {
		if n.Children[i].XMLName.Local == "key" && n.Children[i].Text == key {
			return n.Children[i+1]
		}
	}
	return node{}
}
func exchange(c io.ReadWriter, method, extra string) (node, error) {
	body := []byte(`<?xml version="1.0"?><plist version="1.0"><dict><key>ClientVersionString</key><string>REDS</string><key>ProgName</key><string>REDS</string><key>kLibUSBMuxVersion</key><integer>3</integer><key>MessageType</key><string>` + method + "</string>" + extra + "</dict></plist>")
	h := [4]uint32{uint32(len(body) + 16), 1, 8, 1}
	if err := binary.Write(c, binary.LittleEndian, h); err != nil {
		return node{}, err
	}
	if _, err := io.Copy(c, bytes.NewReader(body)); err != nil {
		return node{}, err
	}
	if err := binary.Read(c, binary.LittleEndian, &h); err != nil {
		return node{}, err
	}
	if h[0] <= 16 || h[0] > 1<<20 || h[1] != 1 || h[2] != 8 || h[3] != 1 {
		return node{}, fmt.Errorf("invalid mux reply")
	}
	var doc node
	b := make([]byte, h[0]-16)
	if _, err := io.ReadFull(c, b); err != nil {
		return node{}, err
	}
	if err := xml.Unmarshal(b, &doc); err != nil || len(doc.Children) != 1 {
		return node{}, fmt.Errorf("invalid plist")
	}
	return doc.Children[0], nil
}
func dial() (net.Conn, error) {
	c, e := net.DialTimeout("unix", "/var/run/usbmuxd", time.Second)
	if e == nil {
		c.SetDeadline(time.Now().Add(3 * time.Second))
	}
	return c, e
}
func devices(reply node) []int {
	var ids []int
	for _, d := range reply.get("DeviceList").Children {
		var id int
		if d.get("Properties").get("ConnectionType").Text == "USB" {
			if _, err := fmt.Sscan(d.get("DeviceID").Text, &id); err == nil && id > 0 {
				ids = append(ids, id)
			}
		}
	}
	return ids
}
func session(c net.Conn, title string, out io.Writer) error {
	if _, err := io.WriteString(c, "REDS/1\n"); err != nil {
		return err
	}
	scan := bufio.NewScanner(c)
	scan.Buffer(make([]byte, 128), 128)
	if !scan.Scan() || scan.Text() != "READY/1" {
		return fmt.Errorf("keyboard handshake failed")
	}
	// Identify the service before sending a window name to a USB device.
	if _, err := fmt.Fprintf(c, "pane %.120s\n", title); err != nil {
		return err
	}
	fmt.Fprintln(out, "connected")
	defer fmt.Fprintln(out, "disconnected")
	for {
		c.SetDeadline(time.Now().Add(12 * time.Second))
		if !scan.Scan() {
			return scan.Err()
		}
		line := scan.Text()
		if line == "ping" {
			if _, err := io.WriteString(c, "pong\n"); err != nil {
				return err
			}
		} else if strings.HasPrefix(line, "key ") || line == "wheel 1" || line == "wheel -1" {
			if _, err := fmt.Fprintln(out, line); err != nil {
				return err
			}
		} else {
			return fmt.Errorf("unexpected keyboard event")
		}
	}
}
func connect(title string) {
	c, e := dial()
	if e != nil {
		return
	}
	reply, e := exchange(c, "ListDevices", "")
	c.Close()
	if e != nil {
		return
	}
	for _, id := range devices(reply) {
		c, e := dial()
		if e != nil {
			return
		}
		result, e := exchange(c, "Connect", fmt.Sprintf("<key>DeviceID</key><integer>%d</integer><key>PortNumber</key><integer>%d</integer>", id, bits.ReverseBytes16(port)))
		if e == nil && result.get("Number").Text == "0" {
			session(c, title, os.Stdout)
		}
		c.Close()
	}
}
func main() {
	if len(os.Args) != 2 {
		os.Exit(2)
	}
	// A closed parent pipe also ends the helper if the desktop crashes.
	go func() { io.Copy(io.Discard, os.Stdin); os.Exit(0) }()
	title := strings.Join(strings.Fields(os.Args[1]), " ")
	for {
		connect(title)
		time.Sleep(2 * time.Second)
	}
}
