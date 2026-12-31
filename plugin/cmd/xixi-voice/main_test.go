package main

import (
	"bytes"
	"context"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
	"time"
)

// A real child process for each stage, with no shell, model or credentials.
func TestMain(m *testing.M) {
	if os.Getenv("XIXI_TEST_CHILD") != "1" {
		os.Exit(m.Run())
	}
	args := os.Args[1:]
	file := func(name string) []byte {
		b, err := os.ReadFile(name)
		if err != nil {
			os.Exit(90)
		}
		return b
	}
	write := func(name string, b []byte) {
		if os.WriteFile(name, b, 0600) != nil {
			os.Exit(91)
		}
	}
	switch {
	case len(args) > 0 && args[0] == "bin.js":
		if len(args) != 7 || strings.Join(args[1:4], " ") != "--profile headless --patch" || !bytes.Equal(file(args[4]), voiceOnly) || args[5] != "--" || !strings.HasSuffix(args[6], "User: hello & 世界") {
			os.Exit(94)
		}
		fmt.Print("reply")
	case len(args) == 0 || args[0] == "chat":
		var text string
		if len(args) > 0 {
			text = string(file("prompt"))
		} else {
			b, _ := io.ReadAll(os.Stdin)
			text = string(b)
		}
		if !strings.Contains(text, "hello & 世界") && !strings.Contains(text, "現在開會") {
			os.Exit(92)
		}
		switch os.Getenv("XIXI_TEST_FAIL") {
		case "agent":
			os.Exit(93)
		case "overflow":
			fmt.Print(strings.Repeat("A", 9000))
		case "slow":
			time.Sleep(5 * time.Second)
		default:
			fmt.Print("reply")
		}
	case args[0] == "-m" || args[len(args)-1] == "recognize":
		if len(decodeWAV(file("input.wav"))) != 3200 {
			os.Exit(94)
		}
		switch os.Getenv("XIXI_TEST_FAIL") {
		case "meeting":
			write("transcript.txt", []byte("現在開會"))
		case "asr":
			os.Exit(95)
		case "silent":
			write("transcript.txt", []byte(" "))
		default:
			write("transcript.txt", []byte("hello & 世界"))
		}
	case args[0] == "-v" || args[len(args)-1] == "speak":
		if os.Getenv("XIXI_TEST_FAIL") == "tts" {
			os.Exit(96)
		}
		var reply []byte
		if args[0] == "-v" {
			reply, _ = io.ReadAll(os.Stdin)
		} else {
			reply = file("reply.txt")
		}
		if strings.TrimSpace(string(reply)) != "reply" {
			os.Exit(97)
		}
		write("output.wav", wav(bytes.Repeat([]byte{2, 3}, 321)))
	case args[0] == "output.wav":
		write("output.pcm", decodeWAV(file("output.wav")))
	default:
		os.Exit(98)
	}
	os.Exit(0)
}

func fake(t *testing.T) config {
	t.Helper()
	p, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	t.Setenv("XIXI_TEST_CHILD", "1")
	return config{agent: p, whisper: p, espeak: p, sox: p, helper: p}
}

func TestTurns(t *testing.T) {
	c := fake(t)
	tmp := t.TempDir()
	for _, k := range []string{"TMPDIR", "TEMP", "TMP"} {
		t.Setenv(k, tmp)
	}
	for _, windows := range []bool{false, true} {
		c.windows = windows
		if windows {
			c.mode = "hermes"
		}
		for _, test := range []struct {
			fail string
			want int
		}{{"", 0}, {"silent", 47}, {"asr", 41}, {"agent", 43}, {"overflow", 43}, {"tts", 44}} {
			t.Setenv("XIXI_TEST_FAIL", test.fail)
			var out bytes.Buffer
			got := turn(context.Background(), c, bytes.NewReader(make([]byte, 3200)), &out)
			if got != test.want {
				t.Fatalf("windows=%v %s: got %d, want %d", windows, test.fail, got, test.want)
			}
			if got == 0 {
				if out.Len() != 1280 || out.Bytes()[641] != 3 || !bytes.Equal(out.Bytes()[642:], make([]byte, 638)) {
					t.Fatal("bad frame padding")
				}
			} else if out.Len() != 0 {
				t.Fatal("partial reply")
			}
		}
	}
	entries, err := os.ReadDir(tmp)
	if err != nil || len(entries) != 0 {
		t.Fatal("temporary files remain")
	}
}

func TestTimeout(t *testing.T) {
	c := fake(t)
	t.Setenv("XIXI_TEST_FAIL", "slow")
	ctx, cancel := context.WithTimeout(context.Background(), 300*time.Millisecond)
	defer cancel()
	if _, code := ask(ctx, c, t.TempDir(), "hello & 世界"); code != agentTimeout {
		t.Fatal(code)
	}
}

func TestInvalidAudio(t *testing.T) {
	for _, n := range []int{0, 3199, 3201, maxInput + 2} {
		if turn(context.Background(), config{}, bytes.NewReader(make([]byte, n)), io.Discard) != 45 {
			t.Fatal(n)
		}
	}
	for _, i := range []int{0, 4, 8, 20, 22, 24, 28, 32, 34, 40} {
		data := wav(make([]byte, 640))
		data[i] ^= 1
		if decodeWAV(data) != nil {
			t.Fatal(i)
		}
	}
}

func TestLinuxSpeech(t *testing.T) {
	if runtime.GOOS != "linux" {
		t.Skip("Linux only")
	}
	e, err := exec.LookPath("espeak-ng")
	if err != nil {
		t.Skip("espeak-ng unavailable")
	}
	s, err := exec.LookPath("sox")
	if err != nil {
		t.Fatal(err)
	}
	t.Setenv("XIXI_VOICE", "en")
	out := synthesize(context.Background(), config{espeak: e, sox: s}, t.TempDir(), "Hello from the gadget.")
	if len(out) < 3200 || bytes.Equal(out, make([]byte, len(out))) {
		t.Fatal("missing synthesized speech")
	}
}

func TestWindowsSpeech(t *testing.T) {
	if runtime.GOOS != "windows" {
		t.Skip("Windows only")
	}
	path := os.Getenv("XIXI_TEST_SPEECH_EXE")
	if path == "" {
		t.Skip("build the System.Speech helper and set XIXI_TEST_SPEECH_EXE")
	}
	if !executable(path) {
		t.Fatal("missing Windows helper")
	}
	c := config{windows: true, helper: path}
	t.Setenv("XIXI_CULTURE", "en-US")
	t.Setenv("XIXI_VOICE", "")
	if speech(c, context.Background(), "", "check") != nil {
		t.Fatal("Windows speech check failed")
	}
	probeCtx, stop := context.WithTimeout(context.Background(), 25*time.Second)
	defer stop()
	if code := probeSpeech(probeCtx, c); code != 0 {
		t.Fatalf("unpadded speech probe failed: %d", code)
	}
	t.Setenv("XIXI_VOICE", "nonexistent-xixi-test-voice")
	if speech(c, probeCtx, "", "check") == nil {
		t.Fatal("unavailable voice passed check")
	}
	t.Setenv("XIXI_VOICE", "")
	out := synthesize(probeCtx, c, t.TempDir(), "Hello from the gadget.")
	if len(out) < 3200 || bytes.Equal(out, make([]byte, len(out))) {
		t.Fatal("missing synthesized speech")
	}
	// Recognize synthetic speech through the actual offline dictation engine.
	dir := t.TempDir()
	audio := append(make([]byte, 6400), out...)
	audio = append(audio, make([]byte, 16000)...)
	if err := os.WriteFile(filepath.Join(dir, "input.wav"), wav(audio), 0600); err != nil {
		t.Fatal(err)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 25*time.Second)
	defer cancel()
	if text, code := recognize(ctx, c, dir); code != 0 || text == "" {
		t.Fatalf("native recognition failed with code %d", code)
	}
}

func TestMeetingPhraseIsOrdinarySpeech(t *testing.T) {
	c := fake(t)
	t.Setenv("XIXI_TEST_FAIL", "meeting")
	t.Setenv("XIXI_MEETING_ALLOWED", "1")
	var output bytes.Buffer
	if code := turn(context.Background(), c, bytes.NewReader(make([]byte, 3200)), &output); code != 0 || output.Len() < 640 {
		t.Fatalf("expected ordinary PTT, code %d", code)
	}
}

func TestDSHHeadless(t *testing.T) {
	c := fake(t)
	c.mode = "dsh"
	c.cli = "bin.js"

	reply, code := ask(context.Background(), c, t.TempDir(), "hello & 世界")
	if code != 0 || reply != "reply" {
		t.Fatalf("headless reply code %d", code)
	}
}
