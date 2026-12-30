package device

import (
	"context"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/binary"
	"errors"
	"net"
	"os"
	"sync"
	"sync/atomic"
	"time"

	"github.com/gorilla/websocket"
)

// Wire kinds for the voice session protocol. Every message is binary and
// carries a per-direction sequence number that starts at 1 and strictly
// increases.
const (
	sessKindHello     Kind = 1  // client -> server, profile/raw
	sessKindChallenge Kind = 2  // server -> client, 32 random bytes
	sessKindAuth      Kind = 3  // client -> server, HMAC-SHA256(key, challenge)
	sessKindReady     Kind = 4  // server -> client, empty
	sessKindPTTDown   Kind = 16 // client -> server, push to talk pressed
	sessKindPCMIn     Kind = 17 // client -> server, exactly 640 raw PCM bytes
	sessKindRelease   Kind = 18 // client -> server, push to talk released
	sessKindPCMLen    Kind = 21 // server -> client, total PCM bytes, BE uint32
	sessKindPCMOut    Kind = 23 // server -> client, 640 bytes, padded, paced
	sessKindDone      Kind = 24 // server -> client, flag 1 == generic error
	sessKindCancel    Kind = 25 // client -> server, abort current capture
	sessKindVolume    Kind = 26 // terminal, one byte speaker level or step
	sessKindPing      Kind = 33 // client -> server
	sessKindPong      Kind = 34 // server -> client, echoes the ping payload
)

const (
	sessReadLimitBytes   = 4108
	sessHandshakeTimeout = 15 * time.Second
	sessCaptureWindow    = 31 * time.Second
	sessMaxPCMFrames     = 1500
	sessPCMFrameBytes    = 640
	sessBatchFrames      = 6
	sessFramePacing      = 20 * time.Millisecond
	sessWriteTimeout     = 10 * time.Second
	sessChallengeBytes   = 32
)

var (
	errSessionCanceled = errors.New("device: session canceled")
)

// voiceSessionIO serializes writes and tracks the sequence numbers of both
// directions.
type voiceSessionIO struct {
	enabled, controls            bool
	triggers                     uint16
	meeting                      *meetingStore
	lastAudio                    time.Time
	buffered, volume, batch, ima bool
	conn                         *websocket.Conn
	wmu                          sync.Mutex
	outSeq                       uint32
	inSeq                        uint32
	inSeen                       bool
}

// write emits one binary frame. Writes are serialized and bounded by a write
// deadline so a stalled peer can never block the session forever.
func (s *voiceSessionIO) write(kind Kind, flags uint16, payload []byte) error {
	s.wmu.Lock()
	defer s.wmu.Unlock()

	s.outSeq++
	buf, err := EncodeFrame(Frame{
		Kind:     kind,
		Flags:    flags,
		Sequence: s.outSeq,
		Payload:  payload,
	})
	if err != nil {
		return err
	}
	if err := s.conn.SetWriteDeadline(time.Now().Add(sessWriteTimeout)); err != nil {
		return err
	}
	return s.conn.WriteMessage(websocket.BinaryMessage, buf)
}

// read receives one binary frame and enforces the inbound sequence rules.
func (s *voiceSessionIO) read() (Frame, error) {
	msgType, data, err := s.conn.ReadMessage()
	if err != nil {
		return Frame{}, err
	}
	if msgType != websocket.BinaryMessage {
		return Frame{}, errors.New("device: expected a binary frame")
	}
	f, err := DecodeFrame(data)
	if err != nil {
		return Frame{}, err
	}
	if !s.inSeen {
		if f.Sequence != 1 {
			return Frame{}, errors.New("device: first frame must carry sequence 1")
		}
		s.inSeen = true
	} else if f.Sequence <= s.inSeq {
		return Frame{}, errors.New("device: frame sequence must strictly increase")
	}
	s.inSeq = f.Sequence
	return f, nil
}

// capture collects raw PCM frames until the device releases the push to talk
// button, the frame budget is exhausted, or the capture window closes.
func (s *voiceSessionIO) capture(ctx context.Context) ([]byte, error) {
	deadline := time.Now().Add(sessCaptureWindow)
	pcm := make([]byte, 0, sessMaxPCMFrames*sessPCMFrameBytes)
	for frames := 0; frames < sessMaxPCMFrames; {
		if ctx.Err() != nil {
			return nil, errSessionCanceled
		}
		if err := s.conn.SetReadDeadline(deadline); err != nil {
			return nil, err
		}
		f, err := s.read()
		if err != nil {
			if ctx.Err() != nil {
				return nil, errSessionCanceled
			}
			if sessIsTimeout(err) {
				// Capture window elapsed; use whatever arrived.
				return pcm, nil
			}
			return nil, err
		}
		switch f.Kind {
		case sessKindPCMIn:
			n := len(f.Payload) / sessPCMFrameBytes
			if n == 0 || n > sessBatchFrames || n*sessPCMFrameBytes != len(f.Payload) || (!s.batch && n != 1) || frames+n > sessMaxPCMFrames {
				return nil, errors.New("device: invalid PCM frame count")
			}
			pcm = append(pcm, f.Payload...)
			frames += n
		case sessKindRelease:
			return pcm, nil
		case sessKindCancel:
			return nil, errSessionCanceled
		case sessKindPing:
			if err := s.write(sessKindPong, 0, f.Payload); err != nil {
				return nil, err
			}
		default:
			return nil, errors.New("device: unexpected frame during capture")
		}
	}
	return pcm, nil
}

// runVoice executes the voice command and streams the result back: the total
// PCM byte count, the padded 640 byte frames at 20 ms intervals, and a final
// empty done frame.
func (s *voiceSessionIO) runVoice(ctx context.Context, v *voiceCommand, pcm []byte) error {
	if v == nil {
		_ = s.write(sessKindDone, 1, nil)
		return errVoiceFailed
	}
	if v.processing.Load() {
		return s.modeError(13)
	}
	out, err := v.run(ctx, pcm, s.volume, s.enabled, s.controls, s.triggers)
	if errors.Is(err, errModeProposal) {
		if !s.controls || len(out) != 1 {
			return s.modeError(8)
		}
		switch out[0] {
		case 2:
			if !s.enabled || s.triggers&1 == 0 {
				return s.modeError(8)
			}
		case 3, 4, 5, 6: // preference changes also require a physical confirmation
		default:
			return s.modeError(8) // translation audio is not implemented
		}
		return s.write(sessKindMode, 0, out)
	}
	if s.volume && errors.Is(err, errVolume) {
		return s.write(sessKindVolume, 0, out)
	}
	if err != nil {
		_ = s.write(sessKindDone, voiceFailureFlags(err), nil)
		return errVoiceFailed
	}

	if os.Getenv("XIXI_SPEAKER_BOOST") == "1" {
		boostSpeaker(out)
	}
	total := make([]byte, 4)
	binary.BigEndian.PutUint32(total, uint32(len(out)))
	var flags uint16
	if s.ima && len(out) > 0 && len(out)%2 == 0 {
		flags = 16
		out = encodeIMA(out)
	}
	if err := s.write(sessKindPCMLen, flags, total); err != nil {
		return err
	}

	stride := sessPCMFrameBytes
	if s.batch {
		stride *= sessBatchFrames
	}
	for off := 0; off < len(out); off += stride {
		end := off + stride
		if end > len(out) {
			end = len(out)
		}
		chunk := make([]byte, ((end-off+sessPCMFrameBytes-1)/sessPCMFrameBytes)*sessPCMFrameBytes)
		copy(chunk, out[off:end])
		if flags == 16 {
			chunk = chunk[:end-off]
		}
		if err := s.write(sessKindPCMOut, 0, chunk); err != nil {
			return err
		}
		if !s.buffered && end < len(out) {
			select {
			case <-ctx.Done():
				return ctx.Err()
			case <-time.After(sessFramePacing):
			}
		}
	}
	return s.write(sessKindDone, 0, nil)
}

// serveSession authenticates a device and serves its voice turns.
//
// Handshake: HELLO(1) from the device, CHALLENGE(2) from the server,
// AUTH(3) from the device (HMAC-SHA256 over the challenge), READY(4) from
// the server. Only one session may be active at a time.
//
// Capture: PTT_DOWN(16), then up to 1500 PCM frames(17) of exactly 640 raw
// bytes within 31 seconds, ended by RELEASE(18). CANCEL(25) aborts the
// capture, PING(33) is answered with PONG(34).
//
// Result: success sends PCMLEN(21), the padded PCM frames(23) and DONE(24);
// failure sends a single DONE(24) with flag 1.
func serveSession(ctx context.Context, c *websocket.Conn, key []byte, v *voiceCommand, active *atomic.Bool) error {
	c.SetReadLimit(sessReadLimitBytes)
	s := &voiceSessionIO{conn: c}

	stop := make(chan struct{})
	defer close(stop)
	go func() {
		select {
		case <-ctx.Done():
			// Unblock any pending read or write immediately.
			_ = c.Close()
		case <-stop:
		}
	}()

	// HELLO.
	if err := c.SetReadDeadline(time.Now().Add(sessHandshakeTimeout)); err != nil {
		return err
	}
	f, err := s.read()
	if err != nil {
		if ctx.Err() != nil {
			return ctx.Err()
		}
		return err
	}
	if f.Kind != sessKindHello {
		return errors.New("device: expected HELLO")
	}

	// HELLO opt-ins. Legacy boards retain their paced, audio-only path.
	s.buffered = f.Flags&2 != 0
	s.volume = f.Flags&4 != 0
	s.batch = s.buffered && f.Flags&8 != 0
	s.ima = s.batch && f.Flags&16 != 0

	s.controls = s.batch && f.Flags&128 != 0
	s.enabled = s.batch && f.Flags&buttonMeetingCap != 0 && v != nil && os.Getenv("XIXI_MEETINGS") == "1"
	defer func() {
		if s.meeting != nil {
			_ = s.meeting.finish(false)
		}
	}()
	// CHALLENGE.
	challenge := make([]byte, sessChallengeBytes)
	if _, err := rand.Read(challenge); err != nil {
		return err
	}
	if err := s.write(sessKindChallenge, 0, challenge); err != nil {
		return err
	}

	// AUTH.
	if err := c.SetReadDeadline(time.Now().Add(sessHandshakeTimeout)); err != nil {
		return err
	}
	f, err = s.read()
	if err != nil {
		if ctx.Err() != nil {
			return ctx.Err()
		}
		return err
	}
	if f.Kind != sessKindAuth {
		return errors.New("device: expected authentication")
	}
	mac := hmac.New(sha256.New, key)
	mac.Write(challenge)
	if !hmac.Equal(mac.Sum(nil), f.Payload) {
		return errors.New("device: authentication failed")
	}

	// Single active session, released on return.
	if !active.CompareAndSwap(false, true) {
		return errors.New("device: another session is already active")
	}
	defer active.Store(false)

	// READY.
	var negotiated uint16
	if s.batch {
		negotiated = 8
	}
	if s.controls {
		negotiated |= 128
	}
	if s.enabled {
		negotiated |= buttonMeetingCap
	}
	if err := s.write(sessKindReady, negotiated, nil); err != nil {
		return err
	}

	// No read deadline while idle; the context governs the session lifetime.
	if err := c.SetReadDeadline(time.Time{}); err != nil {
		return err
	}

	for {
		var deadline time.Time
		if s.meeting != nil {
			deadline = s.lastAudio.Add(20 * time.Second)
		}
		if err := c.SetReadDeadline(deadline); err != nil {
			return err
		}
		f, err := s.read()
		if err != nil {
			if ctx.Err() != nil {
				return ctx.Err()
			}
			return err
		}
		if s.meeting != nil && f.Kind != sessKindMeeting && f.Kind != sessKindExit && f.Kind != sessKindPing {
			return errors.New("unexpected frame while recording")
		}
		switch f.Kind {
		case sessKindMode:
			// Only the authenticated physical gesture can initiate capture.
			if !s.enabled || f.Flags != 0 || len(f.Payload) != 1 || f.Payload[0] != 1 {
				if err := s.modeError(8); err != nil {
					return err
				}
				continue
			}
			if v.processing.Load() {
				if err := s.modeError(13); err != nil {
					return err
				}
				continue
			}
			if err := s.startMeeting(); err != nil {
				return err
			}
		case sessKindMeeting:
			if err := s.meetingFrame(f); err != nil {
				return err
			}
		case sessKindExit:
			if err := s.stopMeeting(v, f.Flags == 0 && len(f.Payload) == 0); err != nil {
				return err
			}
		case 30:
			// Earlier test firmware sends a language hint after negotiation.
			if !s.enabled || len(f.Payload) > 16 {
				return errors.New("invalid capability hint")
			}
		case sessKindPTTDown:
			s.triggers = 0
			if s.controls {
				s.triggers = f.Flags & 3
			}
			pcm, err := s.capture(ctx)
			// The capture deadline belongs only to the microphone stream.
			// Clear it on release and cancel before waiting for another PTT.
			if resetErr := c.SetReadDeadline(time.Time{}); resetErr != nil {
				return resetErr
			}
			if err != nil {
				_ = s.write(sessKindDone, 0x501, nil)
				if errors.Is(err, errSessionCanceled) {
					continue
				}
				return err
			}
			if err := s.runVoice(ctx, v, pcm); err != nil {
				if errors.Is(err, errVoiceFailed) {
					continue
				}
				return err
			}
		case sessKindCancel:
			_ = s.write(sessKindDone, 1, nil)
		case sessKindPing:
			if err := s.write(sessKindPong, 0, f.Payload); err != nil {
				return err
			}
		case sessKindPCMIn, sessKindRelease:
			// Late capture traffic after the capture window closed.
		default:
			return errors.New("device: unexpected frame kind")
		}
	}
}

// sessIsTimeout reports whether err is a deadline expiry.
func sessIsTimeout(err error) bool {
	if err == nil {
		return false
	}
	var ne net.Error
	if errors.As(err, &ne) {
		return ne.Timeout()
	}
	return errors.Is(err, os.ErrDeadlineExceeded)
}
