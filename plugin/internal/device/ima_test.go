package device

import (
	"bytes"
	"testing"
)

func TestIMAReply(t *testing.T) {
	// Zero, large positive, large negative, zero. Low nibble comes first.
	input := []byte{0, 0, 255, 127, 0, 128, 0, 0}
	for i := 0; i < 2; i++ {
		got := encodeIMA(input)
		if len(got) != 2 || got[0] != 0x70 || got[1]&15 != 15 {
			t.Fatalf("invalid encoding %x", got)
		}
	}
	if len(encodeIMA(input[:6])) != 2 {
		t.Fatal("missing tail sample")
	}
	if got := encodeIMA(make([]byte, MaxVoiceResponseBytes)); !bytes.Equal(got, make([]byte, 480000)) {
		t.Fatal("wrong silence encoding or length")
	}
}
