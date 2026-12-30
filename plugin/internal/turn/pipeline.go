package turn

import (
	"context"
	"errors"
	"fmt"

	"github.com/Skytech-Creations-Thailand-Co-Ltd/xixi-gadget/plugin/internal/speech"
)

type Agent interface {
	StreamTurn(context.Context, string, string) (<-chan string, error)
}

type Transport interface {
	AudioFrames(context.Context) (<-chan []byte, error)
	SendTranscript(context.Context, string, bool) error
	SendText(context.Context, string) error
	SendAudio(context.Context, speech.AudioChunk) error
	EndTurn(context.Context, error) error
}

type Pipeline struct {
	ASR   speech.Recognizer
	Agent Agent
	TTS   speech.Synthesizer
}

// RunPTT handles one explicit press-and-release. It has no polling loop and
// does not create a turn until the incoming audio stream closes on PTT release.
func (p Pipeline) RunPTT(ctx context.Context, id string, format speech.PCMFormat, transport Transport) error {
	if p.ASR == nil || p.Agent == nil || p.TTS == nil || transport == nil {
		return errors.New("ASR, Agent, TTS, and transport are required")
	}
	parentCtx := ctx
	ctx, cancel := context.WithCancel(ctx)
	defer cancel()
	if err := p.ASR.Start(ctx, format); err != nil {
		return err
	}
	defer p.ASR.Cancel()

	frames, err := transport.AudioFrames(ctx)
	if err != nil {
		return err
	}
	partials := p.ASR.Partials()
	for {
		select {
		case <-ctx.Done():
			return ctx.Err()
		case partial, ok := <-partials:
			if ok && partial.Text != "" {
				if err := transport.SendTranscript(ctx, partial.Text, false); err != nil {
					return err
				}
			}
			if !ok {
				partials = nil
			}
		case frame, ok := <-frames:
			if !ok {
				goto finalized
			}
			if err := p.ASR.PushPCM(ctx, frame); err != nil {
				return err
			}
		}
	}

finalized:
	transcript, err := p.ASR.Finish(ctx)
	if err != nil {
		return err
	}
	if transcript == "" {
		return fmt.Errorf("ASR returned an empty transcript")
	}
	if err := transport.SendTranscript(ctx, transcript, true); err != nil {
		return err
	}

	textDeltas, err := p.Agent.StreamTurn(ctx, id, transcript)
	if err != nil || textDeltas == nil {
		if err == nil {
			err = errors.New("Agent returned no turn stream")
		}
		return err
	}
	textInput := make(chan string, 4)
	audioChunks, ttsErrors := p.TTS.Stream(ctx, textInput)
	if audioChunks == nil || ttsErrors == nil {
		cancel()
		close(textInput)
		return errors.New("TTS returned incomplete streams")
	}
	playbackErr := make(chan error, 1)
	go func() {
		for chunk := range audioChunks {
			if err := transport.SendAudio(ctx, chunk); err != nil {
				playbackErr <- err
				cancel()
				return
			}
		}
		playbackErr <- nil
	}()

	var agentErr error
	for delta := range textDeltas {
		if delta == "" {
			continue
		}
		if err := transport.SendText(ctx, delta); err != nil {
			agentErr = err
			cancel()
			break
		}
		select {
		case textInput <- delta:
		case <-ctx.Done():
			agentErr = ctx.Err()
		}
		if agentErr != nil {
			cancel()
			break
		}
	}
	close(textInput)
	if agentErr == nil {
		playbackDone := false
		ttsDone := false
		for !playbackDone || !ttsDone {
			select {
			case err := <-playbackErr:
				playbackDone = true
				if err != nil {
					agentErr = err
				}
			case err, ok := <-ttsErrors:
				if !ok {
					ttsDone = true
				} else if err != nil {
					ttsDone = true
					agentErr = err
				}
			case <-ctx.Done():
				agentErr = ctx.Err()
				playbackDone = true
				ttsDone = true
			}
			if agentErr != nil {
				cancel()
				break
			}
		}
	}
	if err := transport.EndTurn(parentCtx, agentErr); agentErr == nil && err != nil {
		return err
	}
	return agentErr
}
