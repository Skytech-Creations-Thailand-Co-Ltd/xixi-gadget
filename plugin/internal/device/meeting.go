package device

import (
	"context"
	"encoding/binary"

	"os"
	"os/exec"
	"path/filepath"
	"time"
)

const (
	sessKindMode    Kind = 27
	sessKindMeeting Kind = 28
	sessKindExit    Kind = 29
)

// Bit 32 belonged to the speech-trigger prototype. Do not negotiate it.
const buttonMeetingCap uint16 = 64

func (s *voiceSessionIO) modeError(stage uint16) error {
	return s.write(sessKindDone, stage<<8|1, nil)
}
func (s *voiceSessionIO) startMeeting() error {
	if !s.enabled || s.meeting != nil {
		return s.modeError(8)
	}
	store, err := newMeetingStore(os.Getenv("XIXI_MEETING_WORKSPACE"))
	if err != nil {
		return s.modeError(9)
	}
	s.meeting = store
	s.lastAudio = time.Now()
	return s.write(sessKindMode, 0, []byte{1})
}

// Use the same adapter. The local workspace is never supplied by the gadget.
func (v *voiceCommand) finishMeeting(dir string) {
	defer v.processing.Store(false)
	ctx, cancel := context.WithTimeout(context.Background(), 2*time.Hour)
	defer cancel()
	cmd := exec.CommandContext(ctx, v.path)
	cmd.Env = append(os.Environ(), "XIXI_COMPLETED_MEETING="+dir)
	name := "HANDLED"
	if cmd.Run() != nil {
		name = "HANDOFF_FAILED"
	}
	_ = os.WriteFile(filepath.Join(dir, name), nil, 0600)
}
func (s *voiceSessionIO) stopMeeting(v *voiceCommand, complete bool) error {
	store := s.meeting
	if store == nil {
		return s.modeError(8)
	}
	s.meeting = nil
	complete = complete && store.total > 0
	if err := store.finish(complete); err != nil || !complete {
		return s.modeError(9)
	}
	v.processing.Store(true)
	go v.finishMeeting(store.dir)
	return s.write(sessKindMode, 0, []byte{0})
}
func (s *voiceSessionIO) meetingFrame(f Frame) error {
	if s.meeting == nil {
		return s.modeError(8)
	}
	if f.Flags != 0 || len(f.Payload) == 0 || len(f.Payload) > 3840 || s.meeting.appendPCM(decodeMeeting(f.Payload)) != nil {
		return s.stopMeeting(nil, false)
	}
	s.lastAudio = time.Now()
	return nil
}

// Each incoming block starts a fresh IMA predictor, independent of other blocks.
func decodeMeeting(data []byte) []byte {
	pcm := make([]byte, len(data)*4)
	val, index := 0, 0
	for i := 0; i < len(data)*2; i++ {
		code := int(data[i/2]>>((i&1)*4)) & 15
		step := imaSteps[index]
		d := step >> 3
		if code&4 != 0 {
			d += step
		}
		if code&2 != 0 {
			d += step >> 1
		}
		if code&1 != 0 {
			d += step >> 2
		}
		if code&8 != 0 {
			d = -d
		}
		val = max(-32768, min(32767, val+d))
		index = max(0, min(88, index+imaChanges[code&7]))
		binary.LittleEndian.PutUint16(pcm[2*i:], uint16(int16(val)))
	}
	return pcm
}
