package device

import (
	"bytes"
	"crypto/hmac"
	"crypto/sha256"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"sync/atomic"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

// Use a real loopback WebSocket and a synthetic executable. Nothing here
// contacts a live device, speech service or agent.
func modePeer(t *testing.T, workspace string, enable bool, capabilities uint16) *voiceSessionIO {
	t.Helper()
	if runtime.GOOS == "windows" {
		t.Skip("POSIX test executable")
	}
	t.Setenv("XIXI_MEETING_WORKSPACE", workspace)
	if enable {
		t.Setenv("XIXI_MEETINGS", "1")
	} else {
		t.Setenv("XIXI_MEETINGS", "")
	}
	adapter := filepath.Join(t.TempDir(), "agent")
	if err := os.WriteFile(adapter, []byte(`#!/bin/sh
set -eu
if [ -n "${XIXI_COMPLETED_MEETING:-}" ]; then
    test -f "$XIXI_COMPLETED_MEETING/COMPLETE"
    printf x >> "$XIXI_COMPLETED_MEETING/accepted"
    exit 0
fi
test "$XIXI_MEETING_ALLOWED" = 0
case "$(head -c 1)" in
 R) printf 'XIC1\002'; exit 52;;
 P) printf 'XIC1\004'; exit 52;;
 T) printf 'XIC1\007'; exit 52;;
 M) ;;
 *) exit 1;;
esac
printf XIM1
exit 49
`), 0700); err != nil {
		t.Fatal(err)
	}
	key := make([]byte, 32)
	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		u := websocket.Upgrader{}
		c, err := u.Upgrade(w, r, nil)
		if err != nil {
			return
		}
		defer c.Close()
		_ = serveSession(r.Context(), c, key, &voiceCommand{path: adapter}, new(atomic.Bool))
	}))
	t.Cleanup(srv.Close)
	c, _, err := websocket.DefaultDialer.Dial("ws"+strings.TrimPrefix(srv.URL, "http"), nil)
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { c.Close() })
	c.SetReadDeadline(time.Now().Add(10 * time.Second))
	peer := &voiceSessionIO{conn: c}
	peer.sendTest(t, sessKindHello, capabilities, nil)
	mac := hmac.New(sha256.New, key)
	mac.Write(peer.expectTest(t, sessKindChallenge).Payload)
	peer.sendTest(t, sessKindAuth, 0, mac.Sum(nil))
	if (peer.expectTest(t, sessKindReady).Flags&buttonMeetingCap != 0) != (enable && capabilities&74 == 74) {
		t.Fatal("missing mode negotiation")
	}
	return peer
}
func (c *voiceSessionIO) sendTest(t *testing.T, k Kind, flags uint16, p []byte) {
	t.Helper()
	if err := c.write(k, flags, p); err != nil {
		t.Fatal(err)
	}
}
func (c *voiceSessionIO) expectTest(t *testing.T, k Kind) Frame {
	t.Helper()
	f, err := c.read()
	if err != nil || f.Kind != k {
		t.Fatalf("kind %d wanted %d err=%v", f.Kind, k, err)
	}
	return f
}
func (c *voiceSessionIO) talkTest(t *testing.T, flags uint16, content byte) {
	t.Helper()
	c.sendTest(t, sessKindPTTDown, flags, nil)
	c.sendTest(t, sessKindPCMIn, 0, bytes.Repeat([]byte{content}, 640))
	c.sendTest(t, sessKindRelease, 0, nil)
}
func TestMeetingLifecycle(t *testing.T) {
	for _, which := range []string{"complete", "disconnect", "abort", "empty"} {
		t.Run(which, func(t *testing.T) {
			root := t.TempDir()
			c := modePeer(t, root, true, 74)
			c.sendTest(t, sessKindMode, 0, []byte{1})
			if !bytes.Equal(c.expectTest(t, sessKindMode).Payload, []byte{1}) {
				t.Fatal("expected REC")
			}
			if which != "empty" {
				for i := 0; i < 64; i++ {
					c.sendTest(t, sessKindMeeting, 0, make([]byte, 3840))
				}
			}
			dirs, err := os.ReadDir(root)
			if err != nil || len(dirs) != 1 {
				t.Fatal("missing meeting")
			}
			dir := filepath.Join(root, dirs[0].Name())
			marker := "INTERRUPTED"
			switch which {
			case "disconnect":
				c.conn.Close()
			case "complete":
				c.sendTest(t, sessKindExit, 0, nil)
				c.expectTest(t, sessKindMode)
				marker = "HANDLED"
			default:
				flags := uint16(0)
				if which == "abort" {
					flags = 1
				}
				c.sendTest(t, sessKindExit, flags, nil)
				c.expectTest(t, sessKindDone)
			}
			for i := 0; i < 200; i++ {
				if _, err := os.Stat(filepath.Join(dir, marker)); err == nil {
					break
				}
				time.Sleep(10 * time.Millisecond)
			}
			if _, err := os.Stat(filepath.Join(dir, marker)); err != nil {
				t.Fatal(err)
			}
			accepted, _ := os.ReadFile(filepath.Join(dir, "accepted"))
			if which == "complete" {
				if string(accepted) != "x" {
					t.Fatal("expected one handoff")
				}
				for idx, size := range map[string]int64{"0001": 960044, "0002": 23084} {
					info, err := os.Stat(filepath.Join(dir, "segment-"+idx+".wav"))
					if err != nil || info.Size() != size {
						t.Fatalf("segment %s %v %v", idx, info, err)
					}
				}
			} else if len(accepted) > 0 {
				t.Fatal("unexpected handoff")
			}
		})
	}
}

func TestRejectMeetingWithoutOptIn(t *testing.T) {
	for _, tc := range []struct {
		enable bool
		caps   uint16
	}{{false, 74}, {true, 10}, {true, 42}} {
		root := t.TempDir()
		c := modePeer(t, root, tc.enable, tc.caps)
		c.sendTest(t, sessKindMode, 0, []byte{1})
		if c.expectTest(t, sessKindDone).Flags != 0x801 {
			t.Fatal("accepted unnegotiated start")
		}
		c.sendTest(t, sessKindMeeting, 0, []byte{1, 2})
		if c.expectTest(t, sessKindDone).Flags != 0x801 {
			t.Fatal("accepted unsolicited recording")
		}
		if entries, err := os.ReadDir(root); err != nil || len(entries) > 0 {
			t.Fatal("unexpected files")
		}
	}
}

func TestMeetingCannotStartFromAdapter(t *testing.T) {
	root := t.TempDir()
	c := modePeer(t, root, true, 74)
	c.talkTest(t, 0, 'M') // Simulate legacy adapter returning XIM1 and exit 49.
	c.expectTest(t, sessKindDone)
	for _, p := range [][]byte{nil, {0}, {1, 0}} {
		c.sendTest(t, sessKindMode, 0, p)
		c.expectTest(t, sessKindDone)
	}
	if entries, err := os.ReadDir(root); err != nil || len(entries) > 0 {
		t.Fatal("unexpected recording")
	}
}

func TestProposalsRequireDeviceConfirmation(t *testing.T) {
	root := t.TempDir()
	c := modePeer(t, root, true, 202)
	c.talkTest(t, 0, 'R')
	if c.expectTest(t, sessKindDone).Flags != 0x801 {
		t.Fatal("voice ignored buttons-only")
	}
	c.talkTest(t, 1, 'R')
	if !bytes.Equal(c.expectTest(t, sessKindMode).Payload, []byte{2}) {
		t.Fatal("expected a proposal")
	}
	c.talkTest(t, 0, 'P')
	if !bytes.Equal(c.expectTest(t, sessKindMode).Payload, []byte{4}) {
		t.Fatal("expected a settings prompt")
	}
	c.talkTest(t, 3, 'T')
	if c.expectTest(t, sessKindDone).Flags != 0x801 {
		t.Fatal("translation is not ready")
	}
	if entries, err := os.ReadDir(root); err != nil || len(entries) > 0 {
		t.Fatal("a proposal must not record")
	}
}
