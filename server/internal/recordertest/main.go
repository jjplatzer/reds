// Command recordertest runs only on the disposable systemd CI host.
package main

import (
	"crypto/sha256"
	"crypto/tls"
	"encoding/base64"
	"fmt"
	"io"
	"net"
	"net/http"
	"os"
	"os/exec"
	"strings"
	"sync"
	"time"
)

type storage struct {
	mu   sync.Mutex
	sums map[string]string
}

func (s *storage) ServeHTTP(w http.ResponseWriter, r *http.Request) {
	if !strings.Contains(r.Header.Get("Authorization"), "Credential=fixture/") {
		w.WriteHeader(403)
		return
	}
	s.mu.Lock()
	defer s.mu.Unlock()
	switch r.Method {
	case http.MethodPut:
		if r.Header.Get("If-None-Match") != "*" || s.sums[r.URL.Path] != "" {
			w.WriteHeader(412)
			return
		}
		h := sha256.New()
		if n, err := io.Copy(h, r.Body); err != nil || n == 0 {
			w.WriteHeader(400)
			return
		}
		s.sums[r.URL.Path] = base64.StdEncoding.EncodeToString(h.Sum(nil))
	case http.MethodHead:
		digest := s.sums[r.URL.Path]
		if digest == "" {
			w.WriteHeader(404)
			return
		}
		w.Header().Set("x-amz-checksum-sha256", digest)
	default:
		w.WriteHeader(405)
	}
}

func command(name string, args ...string) error {
	c := exec.Command(name, args...)
	c.Stdout = os.Stdout
	c.Stderr = os.Stderr
	return c.Run()
}

func run() error {
	store := &storage{sums: map[string]string{}}
	socket, err := net.Listen("tcp4", "127.0.0.1:18080")
	if err != nil {
		return err
	}
	srv := http.Server{Handler: store, ReadHeaderTimeout: 5 * time.Second}
	go srv.Serve(socket)
	defer srv.Close()
	if err = command("deploy/drain", "go"); err != nil {
		return err
	}
	store.mu.Lock()
	drained := len(store.sums)
	store.mu.Unlock()
	if drained != 1 {
		return fmt.Errorf("drain uploaded %d objects", drained)
	}
	if err = command("sudo", "-u", "stars-tais", "sh", "-c", "echo '{}' > /var/lib/tais-shared/test/1800000000_N90_second.open"); err != nil {
		return err
	}
	cert, err := tls.LoadX509KeyPair("/etc/stars/trust/test.pem", "/etc/stars/test.key")
	if err != nil {
		return err
	}
	listener, err := net.ListenTCP("tcp4", &net.TCPAddr{IP: net.IPv4(127, 0, 0, 1), Port: 15543})
	if err != nil {
		return err
	}
	defer listener.Close()
	if err = command("systemctl", "start", "tais-shared"); err != nil {
		return err
	}
	// Closing the first authenticated TLS peer forces the SDK to reconnect.
	for range 2 {
		if err = listener.SetDeadline(time.Now().Add(25 * time.Second)); err != nil {
			return err
		}
		conn, err := listener.Accept()
		if err != nil {
			return err
		}
		peer := tls.Server(conn, &tls.Config{Certificates: []tls.Certificate{cert}})
		conn.SetDeadline(time.Now().Add(5 * time.Second))
		var buf [4096]byte
		n, err := peer.Read(buf[:])
		peer.Close()
		if err != nil {
			return err
		}
		if n == 0 {
			return fmt.Errorf("empty broker handshake")
		}
		fmt.Println(tls.VersionName(peer.ConnectionState().Version))
	}
	return nil
}

func main() {
	if err := run(); err != nil {
		fmt.Fprintln(os.Stderr, err)
		os.Exit(1)
	}
}
