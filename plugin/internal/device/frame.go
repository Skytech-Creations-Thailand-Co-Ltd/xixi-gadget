package device

import (
	"encoding/binary"
	"errors"
	"fmt"
)

// Frame kinds mirror sdk/components/og_protocol/include/og_protocol.h and
// docs/DEVICE-PROTOCOL.md. The wire layout is the portable OG framing:
//
//	offset 0  : 2 bytes magic "OG"
//	offset 2  : 1 byte  protocol version (1)
//	offset 3  : 1 byte  frame kind
//	offset 4  : 2 bytes flags (network byte order)
//	offset 6  : 4 bytes sequence (network byte order)
//	offset 10 : 2 bytes payload length (network byte order)
//	offset 12 : payload
type Kind uint8

const (
	KindHello             Kind = 1
	KindAuthChallenge     Kind = 2
	KindAuthResponse      Kind = 3
	KindReady             Kind = 4
	KindPTMDown           Kind = 16
	KindAudioInput        Kind = 17
	KindPTTUp             Kind = 18
	KindTranscriptPartial Kind = 19
	KindTranscriptFinal   Kind = 20
	KindTurnBegin         Kind = 21
	KindTextDelta         Kind = 22
	KindAudioOutput       Kind = 23
	KindTurnEnd           Kind = 24
	KindCancel            Kind = 25
	KindStatus            Kind = 32
	KindPing              Kind = 33
	KindPong              Kind = 34
)

const (
	// ProtocolVersion is the only accepted OG protocol version.
	ProtocolVersion = 1
	// HeaderSize is the fixed OG frame header size in bytes.
	HeaderSize = 12
	// MaxPayload is the maximum payload length of a single frame.
	MaxPayload = 4096

	// errorFlag marks a TURN_END that carries a generic error reason.
	errorFlag uint16 = 1
)

var (
	ErrShortFrame   = errors.New("device: frame is shorter than the header")
	ErrBadMagic     = errors.New("device: frame magic is not OG")
	ErrBadVersion   = errors.New("device: unsupported protocol version")
	ErrBadLength    = errors.New("device: frame length does not match the header")
	ErrPayloadLarge = errors.New("device: frame payload exceeds the maximum")
	ErrBadSequence  = errors.New("device: frame sequence is out of order")
)

// Frame is one decoded OG frame.
type Frame struct {
	Kind     Kind
	Flags    uint16
	Sequence uint32
	Payload  []byte
}

// DecodeFrame parses one complete frame buffer. The buffer length must match
// the header exactly, as required by the portable SDK decoder.
func DecodeFrame(buffer []byte) (Frame, error) {
	if len(buffer) < HeaderSize {
		return Frame{}, ErrShortFrame
	}
	if buffer[0] != 'O' || buffer[1] != 'G' {
		return Frame{}, ErrBadMagic
	}
	if buffer[2] != ProtocolVersion {
		return Frame{}, fmt.Errorf("%w: %d", ErrBadVersion, buffer[2])
	}
	length := int(binary.BigEndian.Uint16(buffer[10:12]))
	if length > MaxPayload {
		return Frame{}, ErrPayloadLarge
	}
	if len(buffer) != HeaderSize+length {
		return Frame{}, ErrBadLength
	}
	payload := make([]byte, length)
	copy(payload, buffer[HeaderSize:])
	return Frame{
		Kind:     Kind(buffer[3]),
		Flags:    binary.BigEndian.Uint16(buffer[4:6]),
		Sequence: binary.BigEndian.Uint32(buffer[6:10]),
		Payload:  payload,
	}, nil
}

// EncodeFrame serialises one frame.
func EncodeFrame(frame Frame) ([]byte, error) {
	if len(frame.Payload) > MaxPayload {
		return nil, ErrPayloadLarge
	}
	buffer := make([]byte, HeaderSize+len(frame.Payload))
	buffer[0] = 'O'
	buffer[1] = 'G'
	buffer[2] = ProtocolVersion
	buffer[3] = byte(frame.Kind)
	binary.BigEndian.PutUint16(buffer[4:6], frame.Flags)
	binary.BigEndian.PutUint32(buffer[6:10], frame.Sequence)
	binary.BigEndian.PutUint16(buffer[10:12], uint16(len(frame.Payload)))
	copy(buffer[HeaderSize:], frame.Payload)
	return buffer, nil
}

// SequenceTracker validates the monotonic sequence numbers of one direction.
// The first frame must carry sequence 1 and every later frame must be exactly
// one higher than its predecessor. Sequence regressions are rejected.
type SequenceTracker struct {
	expected uint32
	started  bool
}

// Next returns the sequence number to use for the next outbound frame.
func (t *SequenceTracker) Next() uint32 {
	t.expected++
	t.started = true
	return t.expected
}

// Accept validates the sequence number of an inbound frame.
func (t *SequenceTracker) Accept(sequence uint32) error {
	if !t.started {
		if sequence != 1 {
			return fmt.Errorf("%w: first frame must use sequence 1", ErrBadSequence)
		}
		t.expected = 1
		t.started = true
		return nil
	}
	if sequence != t.expected+1 {
		return fmt.Errorf("%w: expected %d", ErrBadSequence, t.expected+1)
	}
	t.expected = sequence
	return nil
}
