package device

import "encoding/binary"

// Raw IMA ADPCM. Predictor and step index start at zero for every reply.
var imaSteps = [...]int{7, 8, 9, 10, 11, 12, 13, 14, 16, 17, 19, 21, 23, 25, 28, 31, 34, 37, 41, 45, 50, 55, 60, 66, 73, 80, 88, 97, 107, 118, 130, 143, 157, 173, 190, 209, 230, 253, 279, 307, 337, 371, 408, 449, 494, 544, 598, 658, 724, 796, 876, 963, 1060, 1166, 1282, 1411, 1552, 1707, 1878, 2066, 2272, 2499, 2749, 3024, 3327, 3660, 4026, 4428, 4871, 5358, 5894, 6484, 7132, 7845, 8630, 9493, 10442, 11487, 12635, 13899, 15289, 16818, 18500, 20350, 22385, 24623, 27086, 29794, 32767}
var imaChanges = [...]int{-1, -1, -1, -1, 2, 4, 6, 8}

func encodeIMA(pcm []byte) []byte {
	value, index := 0, 0
	out := make([]byte, (len(pcm)+3)/4)
	for i := 0; i < len(pcm)/2; i++ {
		diff := int(int16(binary.LittleEndian.Uint16(pcm[2*i:]))) - value
		code := 0
		if diff < 0 {
			code = 8
			diff = -diff
		}
		step := imaSteps[index]
		delta := step >> 3
		for bit := 4; bit > 0; bit >>= 1 {
			if diff >= step {
				code |= bit
				diff -= step
				delta += step
			}
			step >>= 1
		}
		if code&8 != 0 {
			delta = -delta
		}
		value = max(-32768, min(32767, value+delta))
		index = max(0, min(88, index+imaChanges[code&7]))
		out[i/2] |= byte(code << ((i % 2) * 4))
	}
	return out
}
