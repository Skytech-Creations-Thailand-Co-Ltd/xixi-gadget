package device

import (
	"bytes"
	"crypto/hmac"
	"crypto/sha256"
	"github.com/gorilla/websocket"
	"net/http"
	"net/http/httptest"
	"os/exec"
	"strings"
	"sync/atomic"
	"testing"
	"time"
)

// Exercise both paths with the real capture deadline and an isolated local peer.
func TestBatchAudio(t *testing.T) {
	cat, err := exec.LookPath("cat")
	if err != nil {
		t.Skip("needs local cat for PCM loopback")
	}
	exerciseSession(t, sessKindRelease, &voiceCommand{path: cat})
}

func TestIdleAfterPTT(t *testing.T) {
	if testing.Short() {
		t.Skip("waits for capture window")
	}
	for _, kind := range []Kind{sessKindRelease, sessKindCancel} {
		t.Run(map[Kind]string{sessKindRelease: "release", sessKindCancel: "cancel"}[kind], func(t *testing.T) {
			t.Parallel()
			exerciseSession(t, kind, nil)
		})
	}
}

func exerciseSession(t *testing.T, kind Kind, adapter *voiceCommand) {
	key := make([]byte, 32)
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		u := websocket.Upgrader{}
		c, err := u.Upgrade(w, r, nil)
		if err != nil {
			return
		}
		defer c.Close()
		_ = serveSession(r.Context(), c, key, adapter, new(atomic.Bool))
	}))
	defer srv.Close()
	c, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(srv.URL, "http"), nil)
	if err != nil {
		t.Fatal(err)
	}
	defer c.Close()
	c.SetReadDeadline(time.Now().Add(sessCaptureWindow + 10*time.Second))
	client := voiceSessionIO{conn: c}
	send := func(k Kind, p []byte) {
		t.Helper()
		if err := client.write(k, 0, p); err != nil {
			t.Fatal(err)
		}
	}
	recv := func(k Kind) Frame {
		t.Helper()
		f, err := client.read()
		if err != nil || f.Kind != k {
			t.Fatalf("expected %d got %d err=%v", k, f.Kind, err)
		}
		return f
	}
	if adapter != nil {
		if err := client.write(sessKindHello, 10, nil); err != nil {
			t.Fatal(err)
		}
	} else {
		send(sessKindHello, nil)
	}
	mac := hmac.New(sha256.New, key)
	mac.Write(recv(sessKindChallenge).Payload)
	send(sessKindAuth, mac.Sum(nil))
	ready := recv(sessKindReady)
	send(sessKindPTTDown, nil)
	if adapter != nil {
		if ready.Flags != 8 {
			t.Fatal("missing batch acknowledgement")
		}
		frames := [][]byte{bytes.Repeat([]byte{42}, 3840), bytes.Repeat([]byte{99}, 640)}
		for _, pcm := range frames {
			send(sessKindPCMIn, pcm)
		}
		send(sessKindRelease, nil)
		recv(sessKindPCMLen)
		for _, pcm := range frames {
			if !bytes.Equal(recv(sessKindPCMOut).Payload, pcm) {
				t.Fatal("PCM mismatch")
			}
		}
		if recv(sessKindDone).Flags != 0 {
			t.Fatal("turn failed")
		}
		return
	}
	send(kind, nil)
	recv(sessKindDone)
	time.Sleep(sessCaptureWindow + time.Second)
	send(sessKindPing, nil)
	recv(sessKindPong)
}
