package device

import "encoding/binary"

// Enable only on a dedicated onboard-speaker installation.
func boostSpeaker(pcm []byte) {
	for i := 0; i+1 < len(pcm); i += 2 {
		x := int(int16(binary.LittleEndian.Uint16(pcm[i:])))
		sign := 1
		if x < 0 {
			sign = -1
			x = -x
		}
		// Soft knee with continuous slope and headroom for ADPCM.
		y := x * 8 / 5
		if y > 16000 {
			d := y - 16000
			y = 16000 + 16000*d/(16000+d)
		}
		binary.LittleEndian.PutUint16(pcm[i:], uint16(int16(sign*y)))
	}
}
