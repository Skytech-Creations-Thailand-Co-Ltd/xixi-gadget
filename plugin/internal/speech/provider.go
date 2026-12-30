package speech

import (
	"context"
	"errors"
)

var ErrUnavailable = errors.New("speech provider is not available on this platform")

type PCMFormat struct {
	SampleRateHz    uint32
	Channels        uint8
	BitsPerSample   uint8
	FrameDurationUS uint32
}

type TranscriptUpdate struct {
	Text  string
	Final bool
}

type AudioChunk struct {
	Format PCMFormat
	Data   []byte
}

// Recognizer receives audio while PTT is held and emits partials without
// creating agent turns. Finish returns the single finalized transcript.
type Recognizer interface {
	Start(context.Context, PCMFormat) error
	PushPCM(context.Context, []byte) error
	Partials() <-chan TranscriptUpdate
	Finish(context.Context) (string, error)
	Cancel()
}

// Synthesizer emits bounded audio chunks as phrase text becomes available.
type Synthesizer interface {
	Stream(context.Context, <-chan string) (<-chan AudioChunk, <-chan error)
}

type Providers struct {
	ASR Recognizer
	TTS Synthesizer
}
