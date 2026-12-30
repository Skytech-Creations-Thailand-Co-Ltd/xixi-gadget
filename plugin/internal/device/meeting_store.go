package device

import (
	"bufio"
	"crypto/rand"
	"encoding/binary"
	"encoding/hex"
	"errors"
	"fmt"
	"os"
	"path/filepath"
	"strconv"
	"sync"
	"time"
)

const (
	// meetingSampleRate is the capture rate of the recorded meeting audio.
	meetingSampleRate = 16000
	// meetingChannels is the channel count of the recorded meeting audio.
	meetingChannels = 1
	// meetingBitsPerSample is the sample width of the recorded meeting audio.
	meetingBitsPerSample = 16
	// meetingBytesPerSample is the size of one mono 16-bit sample.
	meetingBytesPerSample = meetingChannels * meetingBitsPerSample / 8
	// meetingSegmentSeconds is the maximum duration of a single WAV segment.
	meetingSegmentSeconds = 30
	// meetingSegmentBytes is the maximum PCM payload of a single WAV segment.
	meetingSegmentBytes = meetingSampleRate * meetingBytesPerSample * meetingSegmentSeconds
	// meetingHeaderBytes is the size of the canonical 44 byte WAV header.
	meetingHeaderBytes = 44
	// meetingDirMode and meetingFileMode keep the recording readable by the
	// owner only.
	meetingDirMode  = 0o700
	meetingFileMode = 0o600
	// meetingMarkerComplete and meetingMarkerInterrupted name the marker file
	// that records how the meeting ended.
	meetingMarkerComplete    = "COMPLETE"
	meetingMarkerInterrupted = "INTERRUPTED"
	// meetingBufferBytes is the write buffer size. It is fixed, so the memory
	// used by a recording never grows with the length of the meeting.
	meetingBufferBytes = 64 * 1024
	// meetingSegmentFormat is the zero padded index of a segment file name.
	meetingSegmentFormat = "segment-%04d.wav"
)

var (
	// errMeetingOddChunk rejects a PCM chunk that splits a 16-bit sample.
	errMeetingOddChunk = errors.New("device: PCM chunk must contain whole 16-bit samples")
	// errMeetingFinished rejects writes after the meeting was closed.
	errMeetingFinished = errors.New("device: meeting store is already finished")
)

// meetingStore records a meeting on disk as a sequence of WAV segments.
//
// The audio is streamed straight to the file system: the store never holds the
// meeting in memory, it only keeps the open segment handle and a fixed size
// write buffer. Every segment is at most 30 seconds long and is only published
// under its final name once it is complete, so a reader never observes a
// half written file.
type meetingStore struct {
	// dir is the absolute path of the private meeting directory that holds
	// the segments and the marker file.
	dir string

	mu sync.Mutex
	// segIndex is the number of the segment that is currently open.
	segIndex int
	// segments counts the segments that were published.
	segments int
	// segFile is the handle of the segment that is currently open.
	segFile *os.File
	// segBuf buffers writes for the segment that is currently open.
	segBuf *bufio.Writer
	// segTmp is the temporary name of the segment that is currently open.
	segTmp string
	// segPath is the published name of the segment that is currently open.
	segPath string
	// segBytes is the PCM payload written to the segment that is open.
	segBytes int
	// total is the PCM payload written to the whole meeting.
	total int64
	// finished marks a closed store.
	finished bool
	// failed keeps the first failure of the store.
	failed error
}

// newMeetingStore prepares a new meeting directory under the user configured
// workspace root. The root must be an existing absolute directory; the meeting
// directory itself is unique, private and never reuses an earlier session.
func newMeetingStore(root string) (*meetingStore, error) {
	if root == "" {
		return nil, errors.New("device: meeting workspace root is empty")
	}
	if !filepath.IsAbs(root) {
		return nil, errors.New("device: meeting workspace root must be absolute")
	}
	info, err := os.Stat(root)
	if err != nil {
		return nil, fmt.Errorf("device: meeting workspace root is not available: %w", err)
	}
	if !info.IsDir() {
		return nil, errors.New("device: meeting workspace root is not a directory")
	}
	dir, err := createMeetingDir(root)
	if err != nil {
		return nil, err
	}
	return &meetingStore{dir: dir}, nil
}

// createMeetingDir creates a unique private meeting directory under root. The
// name carries the start time and a random suffix, and the exclusive create
// guarantees that an earlier session is never overwritten.
func createMeetingDir(root string) (string, error) {
	stamp := time.Now().UTC().Format("20060102T150405Z")
	for attempt := 0; attempt < 8; attempt++ {
		suffix := make([]byte, 4)
		if _, err := rand.Read(suffix); err != nil {
			return "", err
		}
		name := "meeting-" + stamp + "-" + hex.EncodeToString(suffix)
		dir := filepath.Join(root, name)
		if err := os.Mkdir(dir, meetingDirMode); err != nil {
			if errors.Is(err, os.ErrExist) {
				continue
			}
			return "", err
		}
		// Mkdir applies the umask, so the mode is set explicitly.
		if err := os.Chmod(dir, meetingDirMode); err != nil {
			return "", err
		}
		return dir, nil
	}
	return "", errors.New("device: could not create a unique meeting directory")
}

// appendPCM appends raw mono 16 kHz signed PCM16LE samples to the meeting.
// The chunk may have any even length; an odd length is rejected because it
// would split a 16-bit sample.
func (s *meetingStore) appendPCM(data []byte) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.finished {
		return errMeetingFinished
	}
	if s.failed != nil {
		return s.failed
	}
	if len(data)%2 != 0 {
		return errMeetingOddChunk
	}
	for len(data) > 0 {
		if s.segFile == nil {
			if err := s.openSegment(); err != nil {
				s.failed = err
				return err
			}
		}
		room := meetingSegmentBytes - s.segBytes
		n := len(data)
		if n > room {
			n = room
		}
		if _, err := s.segBuf.Write(data[:n]); err != nil {
			s.failed = err
			return err
		}
		s.segBytes += n
		s.total += int64(n)
		data = data[n:]
		if s.segBytes >= meetingSegmentBytes {
			if err := s.closeSegment(); err != nil {
				s.failed = err
				return err
			}
		}
	}
	return nil
}

// openSegment opens the next segment of the meeting. The segment is written
// under a temporary name and is published only when it is closed.
func (s *meetingStore) openSegment() error {
	s.segIndex++
	path := filepath.Join(s.dir, fmt.Sprintf(meetingSegmentFormat, s.segIndex))
	tmp := path + ".tmp"
	file, err := os.OpenFile(tmp, os.O_RDWR|os.O_CREATE|os.O_EXCL, meetingFileMode)
	if err != nil {
		return err
	}
	if err := file.Chmod(meetingFileMode); err != nil {
		file.Close()
		return err
	}
	// The sizes are placeholders until the segment is closed and the header
	// is patched with the real payload length.
	if _, err := file.Write(wavHeader(0xffffffff, 0xffffffff)); err != nil {
		file.Close()
		os.Remove(tmp)
		return err
	}
	s.segFile = file
	s.segBuf = bufio.NewWriterSize(file, meetingBufferBytes)
	s.segTmp = tmp
	s.segPath = path
	s.segBytes = 0
	return nil
}

// closeSegment flushes the open segment, patches its WAV header and publishes
// it under its final name. The rename is atomic, so a reader either sees no
// segment or a complete one.
func (s *meetingStore) closeSegment() error {
	if s.segFile == nil {
		return nil
	}
	if err := s.segBuf.Flush(); err != nil {
		s.segFile.Close()
		s.segFile = nil
		return err
	}
	if err := s.segFile.Sync(); err != nil {
		s.segFile.Close()
		s.segFile = nil
		return err
	}
	size := uint32(s.segBytes)
	if _, err := s.segFile.WriteAt(wavHeader(36+size, size), 0); err != nil {
		s.segFile.Close()
		s.segFile = nil
		return err
	}
	if err := s.segFile.Close(); err != nil {
		s.segFile = nil
		return err
	}
	s.segFile = nil
	s.segBuf = nil
	if _, err := os.Stat(s.segPath); err == nil {
		// A published segment is never overwritten.
		os.Remove(s.segTmp)
		return errors.New("device: meeting segment already exists")
	}
	if err := os.Rename(s.segTmp, s.segPath); err != nil {
		return err
	}
	if err := os.Chmod(s.segPath, meetingFileMode); err != nil {
		return err
	}
	s.segments++
	return nil
}

// finish closes the tail of the meeting and records how it ended. A complete
// meeting gets a COMPLETE marker, an interrupted one an INTERRUPTED marker.
// The marker never replaces an earlier marker of the same meeting.
func (s *meetingStore) finish(complete bool) error {
	s.mu.Lock()
	defer s.mu.Unlock()
	if s.finished {
		return errMeetingFinished
	}
	defer func() {
		if s.failed != nil {
			if s.segFile != nil {
				s.segFile.Close()
				s.segFile = nil
			}
			s.finished = true
			_ = s.writeMarker(meetingMarkerInterrupted)
		}
	}()
	if s.failed != nil {
		return s.failed
	}
	if s.segFile != nil {
		if s.segBytes > 0 {
			if err := s.closeSegment(); err != nil {
				s.failed = err
				return err
			}
		} else {
			// An empty segment carries no audio, so it is dropped.
			s.segBuf.Flush()
			s.segFile.Close()
			os.Remove(s.segTmp)
			s.segFile = nil
			s.segBuf = nil
		}
	}
	marker := meetingMarkerInterrupted
	if complete {
		marker = meetingMarkerComplete
	}
	if err := s.writeMarker(marker); err != nil {
		s.failed = err
		return err
	}
	s.finished = true
	return nil
}

// writeMarker writes the marker file that describes the end of the meeting.
func (s *meetingStore) writeMarker(marker string) error {
	segments := s.segments
	body := "state=" + marker + "\n" +
		"segments=" + strconv.Itoa(segments) + "\n" +
		"pcm_bytes=" + strconv.FormatInt(s.total, 10) + "\n" +
		"sample_rate=" + strconv.Itoa(meetingSampleRate) + "\n" +
		"channels=" + strconv.Itoa(meetingChannels) + "\n" +
		"duration_seconds=" + strconv.FormatFloat(float64(s.total)/float64(meetingSampleRate*meetingBytesPerSample), 'f', 3, 64) + "\n" +
		"finished_at=" + time.Now().UTC().Format(time.RFC3339) + "\n"
	file, err := os.OpenFile(filepath.Join(s.dir, marker+".tmp"), os.O_WRONLY|os.O_CREATE|os.O_EXCL, meetingFileMode)
	if err != nil {
		return err
	}
	if err := file.Chmod(meetingFileMode); err != nil {
		file.Close()
		return err
	}
	if _, err := file.WriteString(body); err != nil {
		file.Close()
		return err
	}
	if err := file.Close(); err != nil {
		return err
	}
	return os.Rename(file.Name(), filepath.Join(s.dir, marker))
}

// wavHeader builds a canonical 44 byte WAV header for mono 16-bit PCM.
func wavHeader(riffSize, dataSize uint32) []byte {
	header := make([]byte, meetingHeaderBytes)
	copy(header[0:4], "RIFF")
	binary.LittleEndian.PutUint32(header[4:8], riffSize)
	copy(header[8:12], "WAVE")
	copy(header[12:16], "fmt ")
	binary.LittleEndian.PutUint32(header[16:20], 16)
	binary.LittleEndian.PutUint16(header[20:22], 1)
	binary.LittleEndian.PutUint16(header[22:24], meetingChannels)
	binary.LittleEndian.PutUint32(header[24:28], meetingSampleRate)
	binary.LittleEndian.PutUint32(header[28:32], meetingSampleRate*meetingBytesPerSample)
	binary.LittleEndian.PutUint16(header[32:34], meetingBytesPerSample)
	binary.LittleEndian.PutUint16(header[34:36], meetingBitsPerSample)
	copy(header[36:40], "data")
	binary.LittleEndian.PutUint32(header[40:44], dataSize)
	return header
}
