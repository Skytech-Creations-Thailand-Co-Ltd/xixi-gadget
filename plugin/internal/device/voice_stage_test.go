package device

import (
	"errors"
	"os/exec"
	"runtime"
	"strconv"
	"testing"
)

// exitErrorWithCode runs a trivial local shell command that exits with the
// requested status and returns the resulting *exec.ExitError. No audio, no
// device and no network is involved: the stub only produces the exit status
// the mapping under test keys on.
func exitErrorWithCode(t *testing.T, code int) *exec.ExitError {
	t.Helper()
	var cmd *exec.Cmd
	if runtime.GOOS == "windows" {
		cmd = exec.Command("cmd.exe", "/d", "/c", "exit", strconv.Itoa(code))
	} else {
		cmd = exec.Command("sh", "-c", "exit "+strconv.Itoa(code))
	}
	err := cmd.Run()
	if err == nil {
		t.Fatalf("stub command unexpectedly succeeded, wanted exit status %d", code)
	}
	var exitErr *exec.ExitError
	if !errors.As(err, &exitErr) {
		t.Fatalf("stub command returned %T (%v), wanted *exec.ExitError", err, err)
	}
	if exitErr.ExitCode() != code {
		t.Fatalf("stub command exited with %d, wanted %d", exitErr.ExitCode(), code)
	}
	return exitErr
}

// TestVoiceFailureFlagsGenericFailure pins the fallback: any failure that is
// neither the voice timeout nor a mapped adapter exit status reports the
// generic error flag.
func TestVoiceFailureFlagsGenericFailure(t *testing.T) {
	cases := []struct {
		name string
		err  error
	}{
		{name: "plain error", err: errors.New("device: unrelated failure")},
		{name: "voice command failed", err: errVoiceFailed},
		{name: "response too large", err: errVoiceTooLarge},
	}
	for _, tc := range cases {
		t.Run(tc.name, func(t *testing.T) {
			if got := voiceFailureFlags(tc.err); got != 1 {
				t.Fatalf("voiceFailureFlags(%v) = %#04x, wanted 0x0001", tc.err, got)
			}
		})
	}
}

// TestVoiceFailureFlagsTimeout pins the dedicated timeout flag.
func TestVoiceFailureFlagsTimeout(t *testing.T) {
	if got := voiceFailureFlags(errVoiceTimeout); got != 0x201 {
		t.Fatalf("voiceFailureFlags(errVoiceTimeout) = %#04x, wanted 0x0201", got)
	}
}

// TestVoiceFailureFlagsExitCodes pins the per-exit-status flags of the
// adapter process.
func TestVoiceFailureFlagsExitCodes(t *testing.T) {
	cases := []struct {
		code int
		want uint16
	}{
		{code: 41, want: 0x101},
		{code: 42, want: 0x201},
		{code: 43, want: 0x301},
		{code: 44, want: 0x401},
		{code: 45, want: 0x501},
		{code: 46, want: 0x601},
		{code: 47, want: 0x701},
	}
	for _, tc := range cases {
		t.Run(strconv.Itoa(tc.code), func(t *testing.T) {
			err := exitErrorWithCode(t, tc.code)
			if got := voiceFailureFlags(err); got != tc.want {
				t.Fatalf("voiceFailureFlags(exit %d) = %#04x, wanted %#04x", tc.code, got, tc.want)
			}
		})
	}
}

// TestVoiceFailureFlagsUnmappedExitCode pins that an adapter exit status
// outside the mapped set falls back to the generic error flag.
func TestVoiceFailureFlagsUnmappedExitCode(t *testing.T) {
	err := exitErrorWithCode(t, 99)
	if got := voiceFailureFlags(err); got != 1 {
		t.Fatalf("voiceFailureFlags(exit 99) = %#04x, wanted 0x0001", got)
	}
}
