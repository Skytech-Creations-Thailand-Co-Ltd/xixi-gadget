// One PTT turn. The Hub supplies raw PCM on stdin and reads only PCM on stdout.
package main

import (
	"bytes"
	"context"
	_ "embed"
	"encoding/binary"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"os"
	"os/exec"
	"path/filepath"

	"runtime"
	"strings"
	"time"
	"unicode/utf8"
)

const (
	maxInput       = 960000
	maxOutput      = 1920000
	asrFailure     = 41
	agentFailure   = 43
	ttsFailure     = 44
	captureFailure = 45
	agentTimeout   = 46
	noSpeech       = 47
)

//go:embed voice-only.yml
var voiceOnly []byte

func supportedDSH(cli string) bool {
	var pkg struct{ Name, Version string }
	manifest := filepath.Join(filepath.Dir(cli), "..", "package.json")
	return json.Unmarshal(read(manifest, 1<<20), &pkg) == nil && pkg.Name == "@deepseek-ai/dsh" && pkg.Version == "0.1.1-rc.2"
}

type config struct {
	probe                                                 bool
	notes                                                 bool
	windows                                               bool
	agent, mode, model, whisper, espeak, sox, helper, cli string
}

func executable(path string) bool {
	f, err := os.Stat(path)
	if err != nil || !filepath.IsAbs(path) || !f.Mode().IsRegular() {
		return false
	}
	if runtime.GOOS == "windows" {
		return strings.EqualFold(filepath.Ext(path), ".exe")
	}
	return f.Mode().Perm()&0111 != 0
}

func load() (config, error) {
	c := config{windows: runtime.GOOS == "windows", agent: os.Getenv("XIXI_AGENT"), mode: os.Getenv("XIXI_AGENT_MODE")}
	if !executable(c.agent) {
		return c, errors.New("XIXI_AGENT must name one absolute local executable")
	}
	if c.mode != "" && c.mode != "stdin" && c.mode != "hermes" && c.mode != "dsh" {
		return c, errors.New("choose stdin, hermes or dsh in XIXI_AGENT_MODE")
	}
	if c.windows {
		self, err := os.Executable()
		if err != nil {
			return c, errors.New("cannot locate adapter")
		}
		c.helper = filepath.Join(filepath.Dir(self), "xixi-speech.exe")
		if !executable(c.helper) {
			return c, errors.New("build xixi-speech.exe alongside xixi-voice.exe (see plugin/desktop.md)")
		}
		if c.mode == "dsh" {
			if os.Getenv("XIXI_MEETINGS") == "1" {
				return c, errors.New("DSH mode is PTT only. Disable meetings")
			}
			c.cli = os.Getenv("XIXI_DSH_CLI")

			if !strings.EqualFold(filepath.Base(c.agent), "node.exe") {
				return c, errors.New("DSH mode requires node.exe, not a desktop launcher")
			}
			if f, err := os.Stat(c.cli); err != nil || !f.Mode().IsRegular() || !filepath.IsAbs(c.cli) || !strings.EqualFold(filepath.Base(c.cli), "bin.js") {
				return c, errors.New("set XIXI_DSH_CLI to the absolute dsh/lib/bin.js path")
			}
			if !supportedDSH(c.cli) {
				return c, errors.New("unverified DSH bundle: this voice-only profile supports stock @deepseek-ai/dsh 0.1.1-rc.2")
			}
		}
		if os.Getenv("XIXI_CULTURE") == "" {
			return c, errors.New("set XIXI_CULTURE to an installed recognizer culture")
		}
	} else {
		if c.mode == "dsh" {
			return c, errors.New("DSH mode is currently Windows-only")
		}
		c.model = os.Getenv("XIXI_MODEL")
		if f, err := os.Stat(c.model); err != nil || !filepath.IsAbs(c.model) || !f.Mode().IsRegular() || f.Size() == 0 {
			return c, errors.New("set XIXI_MODEL to an absolute whisper.cpp model path")
		}
		for _, tool := range []struct {
			name string
			dest *string
		}{{"whisper-cli", &c.whisper}, {"espeak-ng", &c.espeak}, {"sox", &c.sox}} {
			p, err := exec.LookPath(tool.name)
			if err != nil || !executable(p) {
				return c, fmt.Errorf("%s missing from PATH", tool.name)
			}
			*tool.dest = p
		}
	}
	return c, nil
}

func wav(pcm []byte) []byte {
	var w bytes.Buffer
	w.WriteString("RIFF")
	binary.Write(&w, binary.LittleEndian, uint32(len(pcm)+36))
	w.WriteString("WAVEfmt ")
	binary.Write(&w, binary.LittleEndian, []uint32{16, 0x10001, 16000, 32000, 0x100002})
	w.WriteString("data")
	binary.Write(&w, binary.LittleEndian, uint32(len(pcm)))
	w.Write(pcm)
	return w.Bytes()
}

func decodeWAV(b []byte) []byte {
	if len(b) < 44 || string(b[:4]) != "RIFF" || string(b[8:12]) != "WAVE" || int(binary.LittleEndian.Uint32(b[4:8])) != len(b)-8 {
		return nil
	}
	good := false
	for b = b[12:]; len(b) >= 8; {
		n := int(binary.LittleEndian.Uint32(b[4:8]))
		if n < 0 || n > len(b)-8 {
			return nil
		}
		switch string(b[:4]) {
		case "fmt ":
			good = n >= 16 && bytes.Equal(b[8:24], wav(nil)[20:36])
		case "data":
			if !good || n%2 != 0 || n > maxOutput {
				return nil
			}
			return b[8 : 8+n]
		}
		n += n % 2
		if n > len(b)-8 {
			return nil
		}
		b = b[8+n:]
	}
	return nil
}

func read(path string, limit int64) []byte {
	f, err := os.Open(path)
	if err != nil {
		return nil
	}
	defer f.Close()
	b, err := io.ReadAll(io.LimitReader(f, limit+1))
	if err != nil || int64(len(b)) > limit {
		return nil
	}
	return b
}

func speech(c config, ctx context.Context, dir, action string) error {
	cmd := exec.CommandContext(ctx, c.helper, action)
	cmd.Dir = dir
	if action == "check" {
		cmd.Stdout = os.Stdout
	}
	return cmd.Run()
}

func recognize(ctx context.Context, c config, dir string) (string, int) {
	var err error
	if c.windows {
		err = speech(c, ctx, dir, "recognize")
	} else {
		lang := os.Getenv("XIXI_LANGUAGE")
		if lang == "" {
			lang = "auto"
		}
		cmd := exec.CommandContext(ctx, c.whisper, "-m", c.model, "-l", lang, "-f", "input.wav", "-otxt", "-of", "transcript", "-nt")
		cmd.Dir = dir
		err = cmd.Run()
	}
	if err != nil {
		var exit *exec.ExitError
		if c.windows && errors.As(err, &exit) && exit.ExitCode() == noSpeech {
			return "", noSpeech
		}
		return "", asrFailure
	}
	raw := read(filepath.Join(dir, "transcript.txt"), 8192)
	if raw == nil || !utf8.Valid(raw) {
		return "", asrFailure
	}
	text := strings.TrimSpace(strings.TrimPrefix(string(raw), "\ufeff"))
	if text == "" || strings.HasPrefix(text, "[") || strings.HasPrefix(text, "(") {
		return "", noSpeech
	}
	if utf8.RuneCountInString(text) > 2000 {
		return "", asrFailure
	}
	return text, 0
}

// Bound stdout even if an agent prints diagnostics or leaves a pipe open.
type replyBuffer struct{ data bytes.Buffer }

func (b *replyBuffer) Write(p []byte) (int, error) {
	if b.data.Len()+len(p) > 8192 {
		return 0, errors.New("reply too large")
	}
	return b.data.Write(p)
}

func ask(ctx context.Context, c config, dir, text string) (string, int) {
	ctx, cancel := context.WithTimeout(ctx, 38*time.Second)
	defer cancel()
	var args []string
	if c.mode == "hermes" || c.mode == "dsh" {
		prompt := text
		if !c.notes {
			guide := "Meeting recording is unavailable on this connection. Never claim to have started it."
			if os.Getenv("XIXI_BUTTON_MEETINGS") == "1" {
				guide = "If the user mentions an upcoming meeting or asks to record, explain briefly in their language: tap the lower button twice, then hold the third press for three seconds until red REC appears. Double-tap to stop. Speech cannot start a recording. Never claim recording has started."
			}
			guide += modeGuide()
			prompt = "Give a brief spoken reply in the speaker's language. Answer only. Do not use tools or take actions. " + guide + "\nUser: " + text
		}
		if c.mode == "dsh" {
			// One positional argument, passed directly to Node. No cmd.exe or PowerShell.
			if c.notes || strings.ContainsRune(prompt, 0) {
				return "", agentFailure
			}
			patch := filepath.Join(dir, "voice-only.yml")
			if os.WriteFile(patch, voiceOnly, 0600) != nil {
				return "", agentFailure
			}
			args = []string{c.cli, "--profile", "headless", "--patch", patch, "--", prompt}
		} else {
			if os.WriteFile(filepath.Join(dir, "prompt"), []byte(prompt), 0600) != nil {
				return "", agentFailure
			}
			args = []string{"chat", "-Q", "--oneshot", "--query-file", "prompt", "--toolsets", "clarify", "--max-turns", "1"}
		}
	}
	cmd := exec.CommandContext(ctx, c.agent, args...)
	cmd.Dir = dir
	if c.mode == "" || c.mode == "stdin" {
		cmd.Stdin = strings.NewReader(text + "\n")
	}
	var diagnostics replyBuffer
	if c.probe {
		cmd.Stderr = &diagnostics
	}
	var output replyBuffer
	cmd.Stdout = &output
	cmd.WaitDelay = time.Second
	wait := cmd.Run()
	if c.probe && wait != nil {
		// Only print fixed diagnostics. Provider errors can contain keys or request details.
		msg := strings.ToLower(diagnostics.data.String())
		switch {
		case strings.Contains(msg, "authentication fails"), strings.Contains(msg, "unauthorized"), strings.Contains(msg, "invalid api key"):
			fmt.Fprintln(os.Stderr, "Agent authentication rejected. Check the provider credentials under the Hub account.")
		case strings.Contains(msg, "task is required"):
			fmt.Fprintln(os.Stderr, "Agent requires a task argument. Check XIXI_AGENT_MODE.")
		}
	}
	buf := output.data.Bytes()
	if errors.Is(ctx.Err(), context.DeadlineExceeded) {
		return "", agentTimeout
	}
	reply := strings.TrimSpace(string(buf))
	if wait != nil || len(buf) > 8192 || !utf8.Valid(buf) || reply == "" || utf8.RuneCount(buf) > 1500 {
		return "", agentFailure
	}
	return reply, 0
}

func synthesize(ctx context.Context, c config, dir, reply string) []byte {
	if c.windows {
		if os.WriteFile(filepath.Join(dir, "reply.txt"), []byte(reply), 0600) != nil || speech(c, ctx, dir, "speak") != nil {
			return nil
		}
		return decodeWAV(read(filepath.Join(dir, "output.wav"), maxOutput+4096))
	}
	voice := os.Getenv("XIXI_VOICE")
	if voice == "" {
		voice = "en"
	}
	cmd := exec.CommandContext(ctx, c.espeak, "-v", voice, "-b", "1", "-w", "output.wav", "--stdin")
	cmd.Dir = dir
	cmd.Stdin = strings.NewReader(reply + "\n")
	if cmd.Run() != nil {
		return nil
	}
	cmd = exec.CommandContext(ctx, c.sox, "output.wav", "-t", "raw", "-r", "16000", "-c", "1", "-b", "16", "-e", "signed-integer", "-L", "output.pcm")
	cmd.Dir = dir
	if cmd.Run() != nil {
		return nil
	}
	return read(filepath.Join(dir, "output.pcm"), maxOutput)
}

func turn(ctx context.Context, c config, r io.Reader, w io.Writer) int {
	pcm, err := io.ReadAll(io.LimitReader(r, maxInput+1))
	if err != nil || len(pcm) < 3200 || len(pcm) > maxInput || len(pcm)%2 != 0 {
		return captureFailure
	}
	dir, err := os.MkdirTemp("", "xixi-turn-")
	if err != nil {
		return captureFailure
	}
	defer os.RemoveAll(dir)
	if os.WriteFile(filepath.Join(dir, "input.wav"), wav(pcm), 0600) != nil {
		return captureFailure
	}
	text, code := recognize(ctx, c, dir)
	if code != 0 {
		return code
	}
	reply, code := ask(ctx, c, dir, text)
	if code != 0 {
		return code
	}
	if code, ok := modeCommands[reply]; ok {
		if os.Getenv("XIXI_MODE_CONTROLS") != "1" {
			return 51
		}
		if _, err := w.Write(append([]byte("XIC1"), code)); err != nil {
			return 45
		}
		return 52
	}
	out := synthesize(ctx, c, dir, reply)
	if len(out) == 0 || len(out)%2 != 0 || len(out) > maxOutput {
		return ttsFailure
	}
	out = append(out, make([]byte, (640-len(out)%640)%640)...)
	if _, err = w.Write(out); err != nil {
		return ttsFailure
	}
	return 0
}

func run() int {
	c, err := load()
	if err != nil {
		fmt.Fprintln(os.Stderr, err)
		return 1
	}
	if folder := os.Getenv("XIXI_COMPLETED_MEETING"); folder != "" {
		root := os.Getenv("XIXI_MEETING_WORKSPACE")
		if os.Getenv("XIXI_MEETINGS") != "1" || !filepath.IsAbs(root) || filepath.Dir(folder) != filepath.Clean(root) {
			return 43
		}
		if _, err := os.Stat(filepath.Join(folder, "HANDLED")); !os.IsNotExist(err) {
			return 43
		}
		ctx, cancel := context.WithTimeout(context.Background(), 115*time.Minute)
		defer cancel()
		os.Unsetenv("XIXI_COMPLETED_MEETING")
		c.notes = true
		if err := meetingNotes(ctx, c, folder); err != nil {
			return 43
		}
		return 0
	}
	ctx, cancel := context.WithTimeout(context.Background(), 55*time.Second)
	defer cancel()
	if len(os.Args) > 1 {
		if len(os.Args) == 2 && os.Args[1] == "-check-agent" {
			dir, err := os.MkdirTemp("", "xixi-probe-")
			if err != nil {
				return captureFailure
			}
			defer os.RemoveAll(dir)
			c.probe = true
			_, code := ask(ctx, c, dir, "Answer with the number two. Do not use any tools.")
			if code != 0 {
				fmt.Fprintln(os.Stderr, "Agent probe failed. Check headless login, provider access and UTF-8 stdout. Exit", code)
				return code
			}
			fmt.Println("Agent returned a nonempty UTF-8 reply.")
			return 0
		}
		if len(os.Args) != 2 || os.Args[1] != "-check" {
			return 2
		}
		if c.windows && speech(c, ctx, "", "check") != nil {
			fmt.Fprintln(os.Stderr, "Check the installed Windows recognizer, matching desktop voice and xixi-speech.exe")
			return 1
		}
		if c.windows {
			code := probeSpeech(ctx, c)
			if code != 0 {
				fmt.Fprintln(os.Stderr, "Local speech loopback failed. Exit", code)
				return code
			}
			fmt.Println("Local speech loopback passed. Agent not contacted.")
		}
		fmt.Println("Adapter paths checked. Test an actual PTT exchange before reporting readiness.")
		return 0
	}
	return turn(ctx, c, os.Stdin, os.Stdout)
}

func main() { os.Exit(run()) }

// Only exact standalone agent replies can propose actions. ASR input is never parsed.
var modeCommands = map[string]byte{
	"XIXI/1 MEETING START": 2, "XIXI/1 MEETING BUTTON": 3, "XIXI/1 MEETING BOTH": 4,
	"XIXI/1 TRANSLATION BUTTON": 5, "XIXI/1 TRANSLATION BOTH": 6, "XIXI/1 TRANSLATION START": 7,
}

func modeGuide() string {
	if os.Getenv("XIXI_MODE_CONTROLS") != "1" {
		return ""
	}
	g := " Translation audio is in development. Only for an explicit request to change an activation setting return exactly XIXI/1 <MEETING or TRANSLATION> <BUTTON or BOTH>. BUTTON means buttons only, BOTH adds voice. Never output a command for quoted, hypothetical, negative or future requests."
	if os.Getenv("XIXI_BUTTON_MEETINGS") == "1" && os.Getenv("XIXI_MEETING_VOICE") == "1" {
		g += " Only for an explicit request to start recording right now, return exactly XIXI/1 MEETING START to request one button confirmation. An upcoming meeting needs instructions only."
	}
	return g
}

// No microphone, external agent or transcript logging. Only the synthetic phrase is used.
func probeSpeech(ctx context.Context, c config) int {
	dir, err := os.MkdirTemp("", "xixi-speech-")
	if err != nil {
		return captureFailure
	}
	defer os.RemoveAll(dir)
	phrase := os.Getenv("XIXI_TEST_PHRASE")
	if phrase == "" {
		phrase = "Hello from the gadget."
		if strings.HasPrefix(strings.ToLower(os.Getenv("XIXI_CULTURE")), "zh") {
			phrase = "一加一等于几？"
		}
	}
	pcm := synthesize(ctx, c, dir, phrase)
	if len(pcm) < 3200 || bytes.Count(pcm, []byte{0}) == len(pcm) {
		return ttsFailure
	}
	if os.WriteFile(filepath.Join(dir, "input.wav"), wav(pcm), 0600) != nil {
		return captureFailure
	}
	_, code := recognize(ctx, c, dir)
	return code
}
