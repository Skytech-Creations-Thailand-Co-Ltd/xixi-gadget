package device

import (
	"encoding/binary"
	"errors"
	"os"
	"path/filepath"
	"runtime"
	"sort"
	"strings"
	"testing"
)

// wavInfo holds the fields of a parsed WAV header plus the payload length.
type wavInfo struct {
	riffSize    uint32
	format      uint16
	channels    uint16
	sampleRate  uint32
	byteRate    uint32
	blockAlign  uint16
	bits        uint16
	dataSize    uint32
	fileSize    int64
	segmentName string
}

// readWAV parses the header of a WAV file and returns its fields.
func readWAV(t *testing.T, path string) wavInfo {
	t.Helper()
	raw, err := os.ReadFile(path)
	if err != nil {
		t.Fatalf("read %s: %v", path, err)
	}
	if len(raw) < meetingHeaderBytes {
		t.Fatalf("%s is shorter than a WAV header", path)
	}
	info := wavInfo{
		riffSize:    binary.LittleEndian.Uint32(raw[4:8]),
		format:      binary.LittleEndian.Uint16(raw[20:22]),
		channels:    binary.LittleEndian.Uint16(raw[22:24]),
		sampleRate:  binary.LittleEndian.Uint32(raw[24:28]),
		byteRate:    binary.LittleEndian.Uint32(raw[28:32]),
		blockAlign:  binary.LittleEndian.Uint16(raw[32:34]),
		bits:        binary.LittleEndian.Uint16(raw[34:36]),
		dataSize:    binary.LittleEndian.Uint32(raw[40:44]),
		fileSize:    int64(len(raw)),
		segmentName: filepath.Base(path),
	}
	if string(raw[0:4]) != "RIFF" || string(raw[8:12]) != "WAVE" {
		t.Fatalf("%s is not a RIFF/WAVE file", path)
	}
	if string(raw[12:16]) != "fmt " || string(raw[36:40]) != "data" {
		t.Fatalf("%s has an unexpected chunk layout", path)
	}
	return info
}

// segmentFiles lists the published segment files of a meeting directory.
func segmentFiles(t *testing.T, dir string) []string {
	t.Helper()
	entries, err := os.ReadDir(dir)
	if err != nil {
		t.Fatalf("read dir %s: %v", dir, err)
	}
	var names []string
	for _, entry := range entries {
		if entry.IsDir() {
			continue
		}
		if strings.HasPrefix(entry.Name(), "segment-") && strings.HasSuffix(entry.Name(), ".wav") {
			names = append(names, entry.Name())
		}
	}
	sort.Strings(names)
	return names
}

// pcmBytes builds a deterministic PCM payload of the given byte length.
func pcmBytes(n int) []byte {
	buf := make([]byte, n)
	for i := range buf {
		buf[i] = byte((i*7 + 3) % 251)
	}
	return buf
}

// TestMeetingStoreSegmentBoundaries checks that a recording longer than 30
// seconds is split into 30 second WAV segments with valid headers.
func TestMeetingStoreSegmentBoundaries(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if !filepath.IsAbs(store.dir) {
		t.Fatalf("meeting directory %q is not absolute", store.dir)
	}
	if filepath.Dir(store.dir) != root {
		t.Fatalf("meeting directory %q is not directly under the root %q", store.dir, root)
	}

	// 35 seconds of audio: one full segment plus a five second tail.
	full := meetingSegmentBytes
	tail := 5 * meetingSampleRate * meetingBytesPerSample
	payload := pcmBytes(full + tail)
	if err := store.appendPCM(payload); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}

	names := segmentFiles(t, store.dir)
	if len(names) != 2 {
		t.Fatalf("expected 2 segments, got %v", names)
	}
	if names[0] != "segment-0001.wav" || names[1] != "segment-0002.wav" {
		t.Fatalf("segments are not numbered sequentially: %v", names)
	}

	first := readWAV(t, filepath.Join(store.dir, names[0]))
	if first.dataSize != uint32(full) {
		t.Fatalf("first segment holds %d bytes, want %d", first.dataSize, full)
	}
	if first.fileSize != int64(meetingHeaderBytes+full) {
		t.Fatalf("first segment is %d bytes on disk, want %d", first.fileSize, meetingHeaderBytes+full)
	}
	second := readWAV(t, filepath.Join(store.dir, names[1]))
	if second.dataSize != uint32(tail) {
		t.Fatalf("tail segment holds %d bytes, want %d", second.dataSize, tail)
	}
	for _, info := range []wavInfo{first, second} {
		if info.format != 1 {
			t.Fatalf("%s is not PCM", info.segmentName)
		}
		if info.channels != 1 {
			t.Fatalf("%s has %d channels, want mono", info.segmentName, info.channels)
		}
		if info.sampleRate != meetingSampleRate {
			t.Fatalf("%s has a sample rate of %d, want %d", info.segmentName, info.sampleRate, meetingSampleRate)
		}
		if info.bits != 16 {
			t.Fatalf("%s has %d bits per sample, want 16", info.segmentName, info.bits)
		}
		if info.blockAlign != meetingBytesPerSample {
			t.Fatalf("%s has a block align of %d, want %d", info.segmentName, info.blockAlign, meetingBytesPerSample)
		}
		if info.byteRate != meetingSampleRate*meetingBytesPerSample {
			t.Fatalf("%s has a byte rate of %d, want %d", info.segmentName, info.byteRate, meetingSampleRate*meetingBytesPerSample)
		}
		if info.riffSize != info.dataSize+36 {
			t.Fatalf("%s has a RIFF size of %d, want %d", info.segmentName, info.riffSize, info.dataSize+36)
		}
	}

	// The stored audio must match the appended audio byte for byte.
	stored := make([]byte, 0, full+tail)
	for _, name := range names {
		raw, err := os.ReadFile(filepath.Join(store.dir, name))
		if err != nil {
			t.Fatalf("read %s: %v", name, err)
		}
		stored = append(stored, raw[meetingHeaderBytes:]...)
	}
	if len(stored) != len(payload) {
		t.Fatalf("stored %d bytes, want %d", len(stored), len(payload))
	}
	for i := range payload {
		if stored[i] != payload[i] {
			t.Fatalf("stored byte %d is %d, want %d", i, stored[i], payload[i])
		}
	}
}

// TestMeetingStoreChunkSpansSegments checks that a chunk crossing a segment
// boundary is split without losing or reordering audio.
func TestMeetingStoreChunkSpansSegments(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	payload := pcmBytes(meetingSegmentBytes + 100)
	if err := store.appendPCM(payload); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
	names := segmentFiles(t, store.dir)
	if len(names) != 2 {
		t.Fatalf("expected 2 segments, got %v", names)
	}
	first := readWAV(t, filepath.Join(store.dir, names[0]))
	second := readWAV(t, filepath.Join(store.dir, names[1]))
	if first.dataSize != uint32(meetingSegmentBytes) {
		t.Fatalf("first segment holds %d bytes, want %d", first.dataSize, meetingSegmentBytes)
	}
	if second.dataSize != 100 {
		t.Fatalf("tail segment holds %d bytes, want 100", second.dataSize)
	}
}

// TestMeetingStoreRejectsOddChunk checks that a chunk splitting a 16-bit
// sample is refused and does not corrupt the recording.
func TestMeetingStoreRejectsOddChunk(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if err := store.appendPCM(pcmBytes(640)); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := store.appendPCM([]byte{1, 2, 3}); err == nil {
		t.Fatal("appendPCM accepted an odd sized chunk")
	} else if !errors.Is(err, errMeetingOddChunk) {
		t.Fatalf("appendPCM returned %v, want %v", err, errMeetingOddChunk)
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
	names := segmentFiles(t, store.dir)
	if len(names) != 1 {
		t.Fatalf("expected 1 segment, got %v", names)
	}
	info := readWAV(t, filepath.Join(store.dir, names[0]))
	if info.dataSize != 640 {
		t.Fatalf("segment holds %d bytes, want the 640 accepted bytes", info.dataSize)
	}
}

// TestMeetingStoreInterruption checks that an interrupted meeting is marked as
// such and carries no COMPLETE marker.
func TestMeetingStoreInterruption(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if err := store.appendPCM(pcmBytes(3200)); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := store.finish(false); err != nil {
		t.Fatalf("finish: %v", err)
	}
	if _, err := os.Stat(filepath.Join(store.dir, meetingMarkerInterrupted)); err != nil {
		t.Fatalf("INTERRUPTED marker is missing: %v", err)
	}
	if _, err := os.Stat(filepath.Join(store.dir, meetingMarkerComplete)); !os.IsNotExist(err) {
		t.Fatal("an interrupted meeting must not carry a COMPLETE marker")
	}
	// The tail segment is closed even though the meeting was interrupted.
	names := segmentFiles(t, store.dir)
	if len(names) != 1 {
		t.Fatalf("expected 1 segment, got %v", names)
	}
	info := readWAV(t, filepath.Join(store.dir, names[0]))
	if info.dataSize != 3200 {
		t.Fatalf("segment holds %d bytes, want 3200", info.dataSize)
	}
	marker, err := os.ReadFile(filepath.Join(store.dir, meetingMarkerInterrupted))
	if err != nil {
		t.Fatalf("read marker: %v", err)
	}
	if !strings.Contains(string(marker), "state="+meetingMarkerInterrupted) {
		t.Fatalf("marker does not name the state: %s", marker)
	}
}

// TestMeetingStoreCompleteMarker checks that a finished meeting is marked as
// complete and carries no INTERRUPTED marker.
func TestMeetingStoreCompleteMarker(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if err := store.appendPCM(pcmBytes(1600)); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
	if _, err := os.Stat(filepath.Join(store.dir, meetingMarkerComplete)); err != nil {
		t.Fatalf("COMPLETE marker is missing: %v", err)
	}
	if _, err := os.Stat(filepath.Join(store.dir, meetingMarkerInterrupted)); !os.IsNotExist(err) {
		t.Fatal("a complete meeting must not carry an INTERRUPTED marker")
	}
}

// TestMeetingStoreEmptyMeeting checks that a meeting without audio still
// produces a marker and no empty segment.
func TestMeetingStoreEmptyMeeting(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
	if _, err := os.Stat(filepath.Join(store.dir, meetingMarkerComplete)); err != nil {
		t.Fatalf("COMPLETE marker is missing: %v", err)
	}
	if names := segmentFiles(t, store.dir); len(names) != 0 {
		t.Fatalf("expected no segments, got %v", names)
	}
}

// TestMeetingStoreKeepsPreviousSessions checks that a new meeting never
// touches the files of an earlier one.
func TestMeetingStoreKeepsPreviousSessions(t *testing.T) {
	root := t.TempDir()
	first, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if err := first.appendPCM(pcmBytes(2400)); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := first.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
	before, err := os.ReadFile(filepath.Join(first.dir, segmentFiles(t, first.dir)[0]))
	if err != nil {
		t.Fatalf("read first segment: %v", err)
	}

	second, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if second.dir == first.dir {
		t.Fatalf("both meetings use the directory %q", second.dir)
	}
	if err := second.appendPCM(pcmBytes(1600)); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := second.finish(false); err != nil {
		t.Fatalf("finish: %v", err)
	}

	after, err := os.ReadFile(filepath.Join(first.dir, segmentFiles(t, first.dir)[0]))
	if err != nil {
		t.Fatalf("read first segment: %v", err)
	}
	if len(before) != len(after) {
		t.Fatalf("the earlier segment changed size from %d to %d", len(before), len(after))
	}
	for i := range before {
		if before[i] != after[i] {
			t.Fatalf("the earlier segment changed at byte %d", i)
		}
	}
	if _, err := os.Stat(filepath.Join(first.dir, meetingMarkerComplete)); err != nil {
		t.Fatalf("the earlier COMPLETE marker is missing: %v", err)
	}
	if _, err := os.Stat(filepath.Join(second.dir, meetingMarkerInterrupted)); err != nil {
		t.Fatalf("the new INTERRUPTED marker is missing: %v", err)
	}
}

// TestMeetingStorePermissions checks that the meeting stays private.
func TestMeetingStorePermissions(t *testing.T) {
	if runtime.GOOS == "windows" {
		t.Skip("Windows permissions use the parent directory ACL")
	}
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if err := store.appendPCM(pcmBytes(800)); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
	dirInfo, err := os.Stat(store.dir)
	if err != nil {
		t.Fatalf("stat meeting dir: %v", err)
	}
	if perm := dirInfo.Mode().Perm(); perm != meetingDirMode {
		t.Fatalf("meeting directory mode is %o, want %o", perm, meetingDirMode)
	}
	entries, err := os.ReadDir(store.dir)
	if err != nil {
		t.Fatalf("read dir: %v", err)
	}
	for _, entry := range entries {
		info, err := entry.Info()
		if err != nil {
			t.Fatalf("stat %s: %v", entry.Name(), err)
		}
		if perm := info.Mode().Perm(); perm != meetingFileMode {
			t.Fatalf("%s mode is %o, want %o", entry.Name(), perm, meetingFileMode)
		}
	}
}

// TestMeetingStoreStreamsToDisk checks that audio reaches the file system
// while the meeting runs instead of being held in memory.
func TestMeetingStoreStreamsToDisk(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	defer func() {
		if store.segFile != nil {
			_ = store.finish(false)
		}
	}()
	chunk := pcmBytes(200000)
	if err := store.appendPCM(chunk); err != nil {
		t.Fatalf("appendPCM: %v", err)
	}
	// Windows directory entries can lag behind an open writer. Query the
	// segment handle directly, without flushing or closing it for the test.
	info, err := store.segFile.Stat()
	if err != nil {
		t.Fatalf("stat open segment: %v", err)
	}
	if info.Size() < int64(44+len(chunk)-meetingBufferBytes) {
		t.Fatalf("too little PCM streamed to the open segment: %d bytes", info.Size())
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
}

// TestMeetingStoreRejectsBadRoot checks the workspace root validation.
func TestMeetingStoreRejectsBadRoot(t *testing.T) {
	if _, err := newMeetingStore(""); err == nil {
		t.Fatal("an empty root was accepted")
	}
	if _, err := newMeetingStore("relative/root"); err == nil {
		t.Fatal("a relative root was accepted")
	}
	if _, err := newMeetingStore(filepath.Join(t.TempDir(), "missing")); err == nil {
		t.Fatal("a missing root was accepted")
	}
	file := filepath.Join(t.TempDir(), "file")
	if err := os.WriteFile(file, []byte("x"), 0o600); err != nil {
		t.Fatalf("write file: %v", err)
	}
	if _, err := newMeetingStore(file); err == nil {
		t.Fatal("a file was accepted as the root")
	}
}

// TestMeetingStoreRejectsWritesAfterFinish checks that a closed store stays
// closed.
func TestMeetingStoreRejectsWritesAfterFinish(t *testing.T) {
	root := t.TempDir()
	store, err := newMeetingStore(root)
	if err != nil {
		t.Fatalf("newMeetingStore: %v", err)
	}
	if err := store.finish(true); err != nil {
		t.Fatalf("finish: %v", err)
	}
	if err := store.appendPCM(pcmBytes(640)); !errors.Is(err, errMeetingFinished) {
		t.Fatalf("appendPCM returned %v, want %v", err, errMeetingFinished)
	}
	if err := store.finish(false); !errors.Is(err, errMeetingFinished) {
		t.Fatalf("finish returned %v, want %v", err, errMeetingFinished)
	}
}

func TestFailedRecordingClosesUnpublishedTail(t *testing.T) {
	s, err := newMeetingStore(t.TempDir())
	if err != nil {
		t.Fatal(err)
	}
	if err := s.appendPCM([]byte{1, 2}); err != nil {
		t.Fatal(err)
	}
	s.failed = errors.New("simulated disk error")
	if s.finish(true) == nil || s.segFile != nil {
		t.Fatal("unfinished tail")
	}
	if _, err := os.Stat(filepath.Join(s.dir, "INTERRUPTED")); err != nil {
		t.Fatal(err)
	}
	if _, err := os.Stat(filepath.Join(s.dir, "COMPLETE")); !os.IsNotExist(err) {
		t.Fatal("false completion")
	}
}
