package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"io"
	"net"
	"os"
	"reflect"
	"testing"
	"time"
)

type socket struct {
	io.Reader
	io.Writer
}

func TestDevices(t *testing.T) {
	body := `<plist version="1.0"><dict><key>DeviceList</key><array>
 <dict><key>DeviceID</key><integer>17</integer><key>Properties</key><dict><key>ConnectionType</key><string>USB</string></dict></dict>
 <dict><key>DeviceID</key><integer>33</integer><key>Properties</key><dict><key>ConnectionType</key><string>Network</string></dict></dict>
 </array></dict></plist>`
	var response, request bytes.Buffer
	binary.Write(&response, binary.LittleEndian, [4]uint32{uint32(len(body) + 16), 1, 8, 1})
	response.WriteString(body + "untouched")
	doc, e := exchange(socket{&response, &request}, "ListDevices", "")
	if e != nil || !reflect.DeepEqual(devices(doc), []int{17}) || response.String() != "untouched" {
		t.Fatal(e, devices(doc))
	}
	if !bytes.Contains(request.Bytes(), []byte("ListDevices")) || int(binary.LittleEndian.Uint32(request.Bytes())) != request.Len() {
		t.Fatal("request framing")
	}
	for _, size := range []uint32{0, 16, 1 << 21} {
		response.Reset()
		binary.Write(&response, binary.LittleEndian, [4]uint32{size, 1, 8, 1})
		if _, e := exchange(socket{&response, io.Discard}, "Connect", ""); e == nil {
			t.Fatal(size)
		}
	}
}
func TestStream(t *testing.T) {
	host, pad := net.Pipe()
	defer host.Close()
	defer pad.Close()
	pad.SetDeadline(time.Now().Add(time.Second))
	var out bytes.Buffer
	done := make(chan error, 1)
	go func() { done <- session(host, "N90 2K", &out) }()
	reader := bufio.NewReader(pad)
	if hello, _ := reader.ReadString('\n'); hello != "REDS/1\n" {
		t.Fatal(hello)
	}
	for _, part := range []string{"READY/", "1\nkey A\nwheel "} {
		if _, e := io.WriteString(pad, part); e != nil {
			t.Fatal(e)
		}
	}
	if pane, _ := reader.ReadString('\n'); pane != "pane N90 2K\n" {
		t.Fatal(pane)
	}
	io.WriteString(pad, "-1\nping\n")
	if pong, _ := reader.ReadString('\n'); pong != "pong\n" {
		t.Fatal(pong)
	}
	io.WriteString(pad, "wheel 900\n")
	if err := <-done; err == nil || out.String() != "connected\nkey A\nwheel -1\ndisconnected\n" {
		t.Fatal(out.String(), err)
	}
}

func TestHostDaemon(t *testing.T) {
	if os.Getenv("REDS_MUX_TEST") == "" {
		t.Skip("requires local usbmuxd")
	}
	c, e := dial()
	if e != nil {
		t.Fatal(e)
	}
	defer c.Close()
	response, e := exchange(c, "ListDevices", "")
	if e != nil || response.get("DeviceList").XMLName.Local != "array" {
		t.Fatal("ListDevices", e)
	}
	t.Log("USB devices:", len(devices(response)))
}

func TestSwiftListener(t *testing.T) {
	if os.Getenv("REDS_LINK_TEST") == "" {
		t.Skip("requires Swift host test")
	}
	c, e := net.DialTimeout("tcp", "127.0.0.1:9876", 2*time.Second)
	if e != nil {
		t.Fatal(e)
	}
	defer c.Close()
	c.SetDeadline(time.Now().Add(4 * time.Second))
	var out bytes.Buffer
	if e = session(c, "Test pane", &out); e != nil || out.String() != "connected\nkey A\nwheel 1\ndisconnected\n" {
		t.Fatal(e, out.String())
	}
}
