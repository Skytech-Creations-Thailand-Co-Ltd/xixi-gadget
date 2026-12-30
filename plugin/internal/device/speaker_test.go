package device

import (
	"encoding/binary"
	"testing"
)

func TestSpeakerGain(t *testing.T) {
	b := []byte{0xe8, 3}
	boostSpeaker(b)
	if binary.LittleEndian.Uint16(b) != 1600 {
		t.Fatal("incorrect gain")
	}
	last := -32769
	for i := -32768; i <= 32767; i++ {
		var b [2]byte
		binary.LittleEndian.PutUint16(b[:], uint16(i))
		boostSpeaker(b[:])
		v := int(int16(binary.LittleEndian.Uint16(b[:])))
		if v < last || v > 28000 || v < -28000 || (i == 0 && v != 0) {
			t.Fatal(i, v)
		}
		last = v
	}
}
