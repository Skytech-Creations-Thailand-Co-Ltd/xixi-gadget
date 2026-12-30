package device

import (
	"bytes"
	"context"
	"errors"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"sync/atomic"
	"time"
)

const (
	// VoiceTimeout bounds the whole voice command invocation.
	VoiceTimeout = 120 * time.Second
	// VoiceResponseTimeout bounds how long the voice command may take to
	// produce its complete PCM response on stdout.
	VoiceResponseTimeout = 60 * time.Second
	// MaxVoiceResponseBytes bounds the voice command response to 60 seconds
	// of 16 kHz mono 16-bit PCM.
	MaxVoiceResponseBytes = 60 * 16000 * 2

	voiceExitGrace = 5 * time.Second
	voiceReadGrace = 2 * time.Second
)

var (
	errVolume        = errors.New("device: speaker volume command")
	errVoiceTimeout  = errors.New("device: voice command timed out")
	errVoiceTooLarge = errors.New("device: voice command response is too large")
	errModeProposal  = errors.New("device: physical confirmation required")
	errVoiceFailed   = errors.New("device: voice command failed")
)

// voiceCommand runs the single trusted local executable that acts as the
// combined Sky ASR, agent and TTS adapter. The executable is started without
// any argument, receives the raw captured PCM on stdin and returns the raw
// PCM response on stdout. No shell is involved and nothing is logged.
type voiceCommand struct {
	processing atomic.Bool
	path       string
}

// newVoiceCommand validates the configured adapter path.
func newVoiceCommand(path string) (*voiceCommand, error) {
	if path == "" {
		return nil, errors.New("device: voice command path is empty")
	}
	absolute, err := filepath.Abs(path)
	if err != nil {
		return nil, err
	}
	info, err := os.Stat(absolute)
	if err != nil {
		return nil, errors.New("device: voice command is not available")
	}
	if !info.Mode().IsRegular() {
		return nil, errors.New("device: voice command must be a regular file")
	}
	if runtime.GOOS == "windows" {
		if !strings.EqualFold(filepath.Ext(absolute), ".exe") {
			return nil, errors.New("device: Windows voice command must be an .exe")
		}
	} else if info.Mode().Perm()&0o111 == 0 {
		return nil, errors.New("device: voice command is not executable")
	}
	return &voiceCommand{path: absolute}, nil
}

// run pipes the captured PCM through the adapter and returns the raw PCM
// response. The command is started without arguments and without a shell.
func (v *voiceCommand) run(ctx context.Context, pcm []byte, volume, buttonMeetings, controls bool, triggers uint16) ([]byte, error) {
	runCtx, cancel := context.WithTimeout(ctx, VoiceTimeout)
	defer cancel()

	command := exec.CommandContext(runCtx, v.path)
	command.Env = append(os.Environ(), "XIXI_MEETING_ALLOWED=0", "XIXI_COMPLETED_MEETING=", "XIXI_BUTTON_MEETINGS=0")
	if buttonMeetings {
		command.Env = append(command.Env, "XIXI_BUTTON_MEETINGS=1")
	}
	for i, key := range []string{"XIXI_MEETING_VOICE", "XIXI_TRANSLATION_VOICE", "XIXI_MODE_CONTROLS"} {
		value := "0"
		if controls && (i == 2 || triggers&(1<<i) != 0) {
			value = "1"
		}
		command.Env = append(command.Env, key+"="+value)
	}
	if volume {
		command.Env = append(command.Env, "XIXI_GADGET_VOLUME=1")
	}
	stdin, err := command.StdinPipe()
	if err != nil {
		return nil, err
	}
	stdout, err := command.StdoutPipe()
	if err != nil {
		return nil, err
	}
	// The adapter stderr is discarded: adapter output is never logged.
	command.Stderr = nil
	if err := command.Start(); err != nil {
		return nil, err
	}

	// Feed the raw PCM on stdin. A closed pipe is expected when the adapter
	// stops reading early, so write errors are not fatal.
	go func() {
		_, _ = stdin.Write(pcm)
		_ = stdin.Close()
	}()

	type readResult struct {
		data []byte
		err  error
	}
	readDone := make(chan readResult, 1)
	go func() {
		var response bytes.Buffer
		copied, err := io.Copy(&response, io.LimitReader(stdout, MaxVoiceResponseBytes+1))
		if err == nil && copied > MaxVoiceResponseBytes {
			err = errVoiceTooLarge
		}
		readDone <- readResult{data: response.Bytes(), err: err}
	}()

	select {
	case result := <-readDone:
		if result.err != nil {
			cancel()
			v.reap(command)
			return nil, result.err
		}
		if err := v.wait(command, voiceExitGrace); err != nil {
			var exit *exec.ExitError
			if controls && errors.As(err, &exit) && exit.ExitCode() == 52 && len(result.data) == 5 && string(result.data[:4]) == "XIC1" {
				return result.data[4:], errModeProposal
			}
			if volume && errors.As(err, &exit) && exit.ExitCode() == 48 &&
				len(result.data) == 5 && string(result.data[:4]) == "XIV1" && result.data[4] <= 102 {
				return result.data[4:], errVolume
			}
			cancel()
			return nil, err
		}
		return result.data, nil
	case <-time.After(VoiceResponseTimeout):
		cancel()
		v.reap(command)
		return nil, errVoiceTimeout
	case <-ctx.Done():
		cancel()
		v.reap(command)
		return nil, ctx.Err()
	}
}

// wait waits for the command to exit within the given grace period.
func (v *voiceCommand) wait(command *exec.Cmd, grace time.Duration) error {
	done := make(chan error, 1)
	go func() { done <- command.Wait() }()
	select {
	case err := <-done:
		if err != nil {
			return err
		}
		return nil
	case <-time.After(grace):
		_ = command.Process.Kill()
		return errors.New("device: voice command did not exit")
	}
}

// reap terminates and reaps the command after a failure.
func (v *voiceCommand) reap(command *exec.Cmd) {
	done := make(chan struct{})
	go func() {
		_ = command.Wait()
		close(done)
	}()
	select {
	case <-done:
	case <-time.After(voiceReadGrace):
	}
}

// voiceFailureFlags keeps the legacy error bit. Send only known stage codes,
// never stderr, transcript, process arguments or arbitrary exit statuses.
func voiceFailureFlags(err error) uint16 {
	if errors.Is(err, errVoiceTimeout) {
		return 0x201
	}
	var exit *exec.ExitError
	if errors.As(err, &exit) {
		if exit.ExitCode() == 50 {
			return 0x901
		}
		if exit.ExitCode() == 51 {
			return 0x801
		}
		if code := exit.ExitCode(); code >= 41 && code <= 47 {
			return uint16(code-40)<<8 | 1
		}
	}
	return 1
}
