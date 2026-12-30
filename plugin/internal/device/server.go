package device

import (
	"context"
	"encoding/hex"
	"errors"
	"io"
	"log"
	"net"
	"net/http"
	"os"
	"strconv"
	"strings"
	"sync/atomic"
	"time"
	"unicode"

	"github.com/gorilla/websocket"
)

const (
	deviceUpgradePath = "/gadget"
	deviceKeyLength   = 32
	maxHandshakes     = 4
	handshakeTimeout  = 10 * time.Second
	headerTimeout     = 10 * time.Second
	maxHeaderBytes    = 8 << 10
)

// deviceActive is the shared flag behind Connected. It is handed to every
// session so the session and outside observers agree on liveness.
var deviceActive atomic.Bool

// Connected reports whether a gadget session is currently established.
func Connected() bool {
	return deviceActive.Load()
}

// Serve runs the gadget websocket endpoint on a loopback-only listener until
// ctx is cancelled or the server fails. The listener accepts IP literals that
// are loopback addresses only; no name resolution is performed.
func Serve(ctx context.Context, addr, secretFile, voicePath string) error {
	ln, err := listenLoopback(addr)
	if err != nil {
		return err
	}
	defer ln.Close()

	key, err := readSecretKey(secretFile)
	if err != nil {
		return err
	}

	v, err := newVoiceCommand(voicePath)
	if err != nil {
		return err
	}

	up := &websocket.Upgrader{
		ReadBufferSize:   4096,
		WriteBufferSize:  4096,
		HandshakeTimeout: handshakeTimeout,
		CheckOrigin:      func(r *http.Request) bool { return r.Header.Get("Origin") == "" && r.URL.RawQuery == "" },
		// Report only the status code; never echo internal detail.
		Error: func(w http.ResponseWriter, _ *http.Request, status int, _ error) {
			w.WriteHeader(status)
		},
	}

	// Bounds the number of handshakes in flight at any moment.
	sem := make(chan struct{}, maxHandshakes)

	mux := http.NewServeMux()
	mux.HandleFunc(deviceUpgradePath, func(w http.ResponseWriter, r *http.Request) {
		if r.Method != http.MethodGet {
			w.WriteHeader(http.StatusMethodNotAllowed)
			return
		}
		if !strings.EqualFold(r.Header.Get("Upgrade"), "websocket") ||
			!strings.Contains(strings.ToLower(r.Header.Get("Connection")), "upgrade") {
			w.WriteHeader(http.StatusBadRequest)
			return
		}

		select {
		case sem <- struct{}{}:
		case <-ctx.Done():
			w.WriteHeader(http.StatusServiceUnavailable)
			return
		default:
			w.WriteHeader(http.StatusServiceUnavailable)
			return
		}
		conn, err := up.Upgrade(w, r, nil)
		defer func() { <-sem }()
		if err != nil {
			return
		}
		defer conn.Close()

		// Close the socket when the context is cancelled so a blocked read
		// in the session cannot outlive the server.
		stop := make(chan struct{})
		go func() {
			select {
			case <-ctx.Done():
				conn.Close()
			case <-stop:
			}
		}()

		serveSession(ctx, conn, key, v, &deviceActive)
		close(stop)
	})

	srv := &http.Server{
		Handler:           mux,
		ReadHeaderTimeout: headerTimeout,
		ReadTimeout:       handshakeTimeout,
		WriteTimeout:      handshakeTimeout,
		IdleTimeout:       handshakeTimeout,
		MaxHeaderBytes:    maxHeaderBytes,
		ErrorLog:          log.New(io.Discard, "", 0),
	}

	serveErr := make(chan error, 1)
	go func() { serveErr <- srv.Serve(ln) }()

	select {
	case <-ctx.Done():
		srv.Close()
		<-serveErr
		return ctx.Err()
	case err := <-serveErr:
		if errors.Is(err, http.ErrServerClosed) {
			return nil
		}
		return err
	}
}

// listenLoopback binds addr when its host is a loopback IP literal. Host
// names, wildcards and non-loopback addresses are refused.
func listenLoopback(addr string) (*net.TCPListener, error) {
	host, portText, err := net.SplitHostPort(addr)
	if err != nil {
		return nil, errors.New("device: invalid listen address")
	}
	ip := net.ParseIP(host)
	if ip == nil {
		return nil, errors.New("device: listen address must be an IP literal")
	}
	if !ip.IsLoopback() {
		return nil, errors.New("device: listen address must be loopback")
	}
	port, err := strconv.Atoi(portText)
	if err != nil || port < 0 || port > 65535 {
		return nil, errors.New("device: invalid listen port")
	}
	return net.ListenTCP("tcp", &net.TCPAddr{IP: ip, Port: port})
}

// readSecretKey reads a hex encoded key file and returns exactly 32 bytes.
func readSecretKey(path string) ([]byte, error) {
	raw, err := os.ReadFile(path)
	if err != nil {
		return nil, err
	}
	var sb strings.Builder
	for _, r := range string(raw) {
		if !unicode.IsSpace(r) {
			sb.WriteRune(r)
		}
	}
	text := sb.String()
	if text == "" {
		return nil, errors.New("device: secret key file is empty")
	}
	key, err := hex.DecodeString(text)
	if err != nil {
		return nil, errors.New("device: secret key file is not valid hex")
	}
	if len(key) != deviceKeyLength {
		return nil, errors.New("device: secret key must decode to 32 bytes")
	}
	return key, nil
}
