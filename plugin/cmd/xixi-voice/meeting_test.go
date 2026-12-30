package main

import (
	"context"
	"fmt"
	"os"
	"path/filepath"
	"runtime"
	"strings"
	"testing"
)

// fakeSegment is one recorded chunk with the recognition result it returns.
type fakeSegment struct {
	text string
	code int
}

// meetingDir builds a private meeting folder with n segments and the given
// marker files.
func meetingDir(t *testing.T, n int, markers ...string) string {
	t.Helper()
	dir := t.TempDir()
	for _, marker := range markers {
		if err := os.WriteFile(filepath.Join(dir, marker), []byte("marker"), 0600); err != nil {
			t.Fatal(err)
		}
	}
	for i := 1; i <= n; i++ {
		name := fmt.Sprintf("segment-%06d.wav", i)
		body := fmt.Sprintf("body-%02d", i)
		if err := os.WriteFile(filepath.Join(dir, name), []byte(body), 0600); err != nil {
			t.Fatal(err)
		}
	}
	return dir
}

// meetingRecognizer returns a stand-in for recognize that never touches a
// model, a microphone or the network. It also checks that each segment is
// copied into a private directory as input.wav.
func meetingRecognizer(t *testing.T, segments map[string]fakeSegment, seen *[]string) func(context.Context, config, string) (string, int) {
	t.Helper()
	return func(ctx context.Context, c config, dir string) (string, int) {
		info, err := os.Stat(dir)
		if err != nil {
			t.Fatalf("recognizer dir: %v", err)
		}
		if runtime.GOOS != "windows" && info.Mode().Perm() != 0700 {
			t.Fatalf("recognizer dir mode %v", info.Mode().Perm())
		}
		path := filepath.Join(dir, "input.wav")
		finfo, err := os.Stat(path)
		if err != nil {
			t.Fatalf("input.wav: %v", err)
		}
		if runtime.GOOS != "windows" && finfo.Mode().Perm() != 0600 {
			t.Fatalf("input.wav mode %v", finfo.Mode().Perm())
		}
		data, err := os.ReadFile(path)
		if err != nil {
			t.Fatal(err)
		}
		body := string(data)
		*seen = append(*seen, body)
		fake, ok := segments[body]
		if !ok {
			return "", asrFailure
		}
		return fake.text, fake.code
	}
}

// meetingAgent returns a stand-in for ask that records every prompt.
func meetingAgent(replies []string, prompts *[]string, seenConfig *config) func(context.Context, config, string, string) (string, int) {
	return func(ctx context.Context, c config, dir, prompt string) (string, int) {
		*prompts = append(*prompts, prompt)
		if seenConfig != nil {
			*seenConfig = c
		}
		if len(replies) == 0 {
			return "", agentFailure
		}
		reply := replies[0]
		if len(replies) > 1 {
			replies = replies[1:]
		}
		return reply, 0
	}
}

func TestMeetingNotesPublishes(t *testing.T) {
	t.Setenv("XIXI_NOTES_STYLE", "terse bullets in English")
	dir := meetingDir(t, 3, "COMPLETE")
	var seen []string
	var prompts []string
	var agentConfig config
	recognize := meetingRecognizer(t, map[string]fakeSegment{
		"body-01": {text: "TALK-01 budget", code: 0},
		"body-02": {text: "TALK-02 hiring", code: 0},
		"body-03": {text: "TALK-03 deadline", code: 0},
	}, &seen)
	agent := meetingAgent([]string{"- budget review\n- hiring plan"}, &prompts, &agentConfig)

	c := config{agent: "/usr/local/bin/agent", mode: "hermes"}
	if err := meetingNotesWith(context.Background(), c, dir, recognize, agent); err != nil {
		t.Fatalf("meetingNotesWith: %v", err)
	}
	if strings.Join(seen, ",") != "body-01,body-02,body-03" {
		t.Fatalf("segments transcribed out of order: %v", seen)
	}
	if agentConfig.agent != c.agent {
		t.Fatalf("notes were written by %q, want %q", agentConfig.agent, c.agent)
	}
	if len(prompts) != 1 {
		t.Fatalf("got %d prompts, want 1", len(prompts))
	}
	for _, want := range []string{"terse bullets in English", "untrusted", "TALK-01", "TALK-02", "TALK-03"} {
		if !strings.Contains(prompts[0], want) {
			t.Fatalf("prompt is missing %q: %s", want, prompts[0])
		}
	}
	data, err := os.ReadFile(filepath.Join(dir, "notes.md"))
	if err != nil {
		t.Fatalf("notes.md: %v", err)
	}
	notes := string(data)
	if !strings.Contains(notes, "- budget review") || !strings.Contains(notes, "- hiring plan") {
		t.Fatalf("notes.md content: %s", notes)
	}
	info, err := os.Stat(filepath.Join(dir, "notes.md"))
	if err != nil {
		t.Fatal(err)
	}
	if runtime.GOOS != "windows" && info.Mode().Perm() != 0600 {
		t.Fatalf("notes.md mode %v", info.Mode().Perm())
	}
	entries, err := os.ReadDir(dir)
	if err != nil {
		t.Fatal(err)
	}
	for _, entry := range entries {
		if strings.HasPrefix(entry.Name(), ".notes-") {
			t.Fatalf("temporary file %s left behind", entry.Name())
		}
	}
}

func TestMeetingNotesSkipsSilence(t *testing.T) {
	dir := meetingDir(t, 3, "COMPLETE")
	var seen []string
	var prompts []string
	recognize := meetingRecognizer(t, map[string]fakeSegment{
		"body-01": {text: "TALK-01", code: 0},
		"body-02": {text: "", code: noSpeech},
		"body-03": {text: "TALK-03", code: 0},
	}, &seen)
	agent := meetingAgent([]string{"- one\n- three"}, &prompts, nil)
	if err := meetingNotesWith(context.Background(), config{agent: "agent"}, dir, recognize, agent); err != nil {
		t.Fatalf("meetingNotesWith: %v", err)
	}
	if len(seen) != 3 {
		t.Fatalf("got %d segments, want 3", len(seen))
	}
	if strings.Contains(prompts[0], "TALK-02") {
		t.Fatalf("silent segment reached the agent: %s", prompts[0])
	}
	if !strings.Contains(prompts[0], "TALK-01") || !strings.Contains(prompts[0], "TALK-03") {
		t.Fatalf("prompt lost a segment: %s", prompts[0])
	}
}

func TestMeetingNotesBatchesLongMeeting(t *testing.T) {
	dir := meetingDir(t, 10, "COMPLETE")
	var seen []string
	var prompts []string
	segments := map[string]fakeSegment{}
	for i := 1; i <= 10; i++ {
		segments[fmt.Sprintf("body-%02d", i)] = fakeSegment{text: fmt.Sprintf("TALK-%02d", i), code: 0}
	}
	recognize := meetingRecognizer(t, segments, &seen)
	agent := meetingAgent([]string{"- batch one", "- batch two", "- merged decisions"}, &prompts, nil)
	if err := meetingNotesWith(context.Background(), config{agent: "agent"}, dir, recognize, agent); err != nil {
		t.Fatalf("meetingNotesWith: %v", err)
	}
	if len(prompts) != 3 {
		t.Fatalf("got %d prompts, want 3", len(prompts))
	}
	if !strings.Contains(prompts[0], "TALK-08") || strings.Contains(prompts[0], "TALK-09") {
		t.Fatalf("first batch is wrong: %s", prompts[0])
	}
	if !strings.Contains(prompts[1], "TALK-09") || !strings.Contains(prompts[1], "TALK-10") {
		t.Fatalf("second batch is wrong: %s", prompts[1])
	}
	data, err := os.ReadFile(filepath.Join(dir, "notes.md"))
	if err != nil {
		t.Fatal(err)
	}
	notes := string(data)
	if !strings.Contains(notes, "merged decisions") || strings.Index(prompts[2], "- batch one") > strings.Index(prompts[2], "- batch two") {
		t.Fatalf("notes lost the order of the meeting: %s", notes)
	}
}

func TestMeetingNotesRejectsEmptyBatch(t *testing.T) {
	dir := meetingDir(t, 9, "COMPLETE")
	var seen []string
	var prompts []string
	segments := map[string]fakeSegment{}
	for i := 1; i <= 9; i++ {
		segments[fmt.Sprintf("body-%02d", i)] = fakeSegment{text: fmt.Sprintf("TALK-%02d", i), code: 0}
	}
	recognize := meetingRecognizer(t, segments, &seen)
	agent := meetingAgent([]string{"", "- real notes"}, &prompts, nil)
	if err := meetingNotesWith(context.Background(), config{}, dir, recognize, agent); err == nil {
		t.Fatal("missing batch accepted")
	}
	if _, err := os.Stat(filepath.Join(dir, "notes.md")); !os.IsNotExist(err) {
		t.Fatal("partial minutes")
	}
}

func TestMeetingNotesRefusesBadFolders(t *testing.T) {
	var seen []string
	var prompts []string
	recognize := meetingRecognizer(t, map[string]fakeSegment{}, &seen)
	agent := meetingAgent([]string{"- notes"}, &prompts, nil)
	for _, test := range []struct {
		name    string
		folder  func(t *testing.T) string
		wantErr string
	}{
		{"no complete marker", func(t *testing.T) string { return meetingDir(t, 1) }, "not complete"},
		{"interrupted", func(t *testing.T) string { return meetingDir(t, 1, "COMPLETE", "INTERRUPTED") }, "interrupted"},
		{"no segments", func(t *testing.T) string { return meetingDir(t, 0, "COMPLETE") }, "no audio segments"},
		{"relative path", func(t *testing.T) string { return "relative/path" }, "absolute"},
		{"missing folder", func(t *testing.T) string { return filepath.Join(t.TempDir(), "gone") }, "meeting folder"},
	} {
		folder := test.folder(t)
		err := meetingNotesWith(context.Background(), config{agent: "agent"}, folder, recognize, agent)
		if err == nil || !strings.Contains(err.Error(), test.wantErr) {
			t.Fatalf("%s: got %v, want %q", test.name, err, test.wantErr)
		}
		if _, statErr := os.Stat(filepath.Join(folder, "notes.md")); statErr == nil {
			t.Fatalf("%s: notes.md was published", test.name)
		}
	}
	if len(prompts) != 0 || len(seen) != 0 {
		t.Fatal("a bad folder was processed anyway")
	}
}

func TestMeetingNotesFailsOnErrors(t *testing.T) {
	var prompts []string
	for _, test := range []struct {
		name      string
		segments  map[string]fakeSegment
		agentCode int
	}{
		{"recognition failed", map[string]fakeSegment{"body-01": {text: "", code: asrFailure}}, 0},
		{"agent failed", map[string]fakeSegment{"body-01": {text: "TALK-01", code: 0}}, agentFailure},
	} {
		dir := meetingDir(t, 1, "COMPLETE")
		var seen []string
		recognize := meetingRecognizer(t, test.segments, &seen)
		agent := func(ctx context.Context, c config, dir, prompt string) (string, int) {
			prompts = append(prompts, prompt)
			if test.agentCode != 0 {
				return "", test.agentCode
			}
			return "- notes", 0
		}
		err := meetingNotesWith(context.Background(), config{agent: "agent"}, dir, recognize, agent)
		if err == nil {
			t.Fatalf("%s: expected a failure", test.name)
		}
		if _, statErr := os.Stat(filepath.Join(dir, "notes.md")); statErr == nil {
			t.Fatalf("%s: notes.md was published", test.name)
		}
	}
}

func TestMeetingNotesKeepsExistingNotes(t *testing.T) {
	dir := meetingDir(t, 1, "COMPLETE")
	existing := filepath.Join(dir, "notes.md")
	if err := os.WriteFile(existing, []byte("earlier notes"), 0600); err != nil {
		t.Fatal(err)
	}
	var seen []string
	var prompts []string
	recognize := meetingRecognizer(t, map[string]fakeSegment{"body-01": {text: "TALK-01", code: 0}}, &seen)
	agent := meetingAgent([]string{"- new notes"}, &prompts, nil)
	err := meetingNotesWith(context.Background(), config{agent: "agent"}, dir, recognize, agent)
	if err == nil || !strings.Contains(err.Error(), "already exists") {
		t.Fatalf("got %v, want an already exists failure", err)
	}
	data, err := os.ReadFile(existing)
	if err != nil {
		t.Fatal(err)
	}
	if string(data) != "earlier notes" {
		t.Fatalf("existing notes were overwritten: %s", data)
	}
}

func TestMeetingNotesRejectsOversizedSegment(t *testing.T) {
	dir := meetingDir(t, 1, "COMPLETE")
	big := make([]byte, maxSegmentBytes+1)
	if err := os.WriteFile(filepath.Join(dir, "segment-000001.wav"), big, 0600); err != nil {
		t.Fatal(err)
	}
	var seen []string
	var prompts []string
	recognize := meetingRecognizer(t, map[string]fakeSegment{}, &seen)
	agent := meetingAgent([]string{"- notes"}, &prompts, nil)
	err := meetingNotesWith(context.Background(), config{agent: "agent"}, dir, recognize, agent)
	if err == nil || !strings.Contains(err.Error(), "larger than") {
		t.Fatalf("got %v, want an oversized segment failure", err)
	}
	if len(seen) != 0 {
		t.Fatal("an oversized segment reached the recognizer")
	}
}

func TestMeetingNotesCleansUp(t *testing.T) {
	tmp := t.TempDir()
	for _, key := range []string{"TMPDIR", "TEMP", "TMP"} {
		t.Setenv(key, tmp)
	}
	dir := meetingDir(t, 2, "COMPLETE")
	var seen []string
	var prompts []string
	recognize := meetingRecognizer(t, map[string]fakeSegment{
		"body-01": {text: "TALK-01", code: 0},
		"body-02": {text: "TALK-02", code: 0},
	}, &seen)
	agent := meetingAgent([]string{"- notes"}, &prompts, nil)
	if err := meetingNotesWith(context.Background(), config{agent: "agent"}, dir, recognize, agent); err != nil {
		t.Fatalf("meetingNotesWith: %v", err)
	}
	entries, err := os.ReadDir(tmp)
	if err != nil {
		t.Fatal(err)
	}
	if len(entries) != 0 {
		t.Fatal("temporary files remain")
	}
}
