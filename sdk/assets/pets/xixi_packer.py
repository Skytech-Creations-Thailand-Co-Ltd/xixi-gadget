#!/usr/bin/env python3
"""Xixi pet-atlas packer (XPT2 container).


Usage:
    python3 xixi_packer.py <source_dir> <output.bin>

Input (source_dir):
    pets.json and its referenced PNG or WebP sheets

Every sheet must be 1536x2288 = 8 cols x 11 rows of 192x208 cells (88 cells
per pet), read in row-major order.

Per-frame encoding:
    1. crop cell, alpha-composite over opaque #050B18
    2. RGB -> RGB565, little endian, 2 bytes/px
       r5 = r>>3, g6 = g>>2, b5 = b>>3
       word = r5<<11 | g6<<5 | b5 ; emitted as word.to_bytes(2, "little")
    3. raw DEFLATE (wbits=-15, no zlib header), level 9, per frame

Container layout with the optional custom sheet:
    header   : struct "<4sIII" -> b"XPT2", pet_count=10, cells=88, total_file_size
    offsets  : 881 x uint32 LE absolute file offsets
               (offsets[0] = first payload, offsets[880] = EOF)
    catalog  : 42 bytes per pet (id[25], name[17])
    payloads : concatenated raw-deflate frames, pet order, row-major cells

Everything is verified before the output is renamed into place: header,
offset table, inflate of all 880 frames (crc32 match) and a full pixel
roundtrip on sampled frames.

Pure stdlib + Pillow. No numpy.
"""

from __future__ import annotations

from pet_catalog import load_catalog, encode_catalog
import argparse
import os
import struct
import sys
import zlib

try:
    from PIL import Image, ImageChops, features
except ImportError:  # pragma: no cover
    sys.stderr.write("error: Pillow is required (pip install pillow)\n")
    raise SystemExit(2)


# --------------------------------------------------------------------------
# format constants
# --------------------------------------------------------------------------

MAGIC = b"XPT2"
GRID_COLS = 8
GRID_ROWS = 11
CELL_W = 192
CELL_H = 208
SHEET_W = GRID_COLS * CELL_W          # 1536
SHEET_H = GRID_ROWS * CELL_H          # 2288
CELLS = GRID_COLS * GRID_ROWS         # 88

HEADER_FMT = "<4sIII"
HEADER_SIZE = struct.calcsize(HEADER_FMT)


def configure(source_dir):
    global ITEMS, CATALOG
    global PET_NAMES, PET_COUNT, FRAME_COUNT, OFFSET_COUNT, OFFSET_SIZE, DATA_START
    ITEMS = load_catalog(source_dir)
    if not ITEMS:
        raise SystemExit("Missing pets.json")
    CATALOG = encode_catalog(ITEMS)
    PET_NAMES = [p[0] for p in ITEMS]
    PET_COUNT = len(PET_NAMES)
    FRAME_COUNT = PET_COUNT * CELLS
    OFFSET_COUNT = FRAME_COUNT + 1
    OFFSET_SIZE = 4 * OFFSET_COUNT
    DATA_START = HEADER_SIZE + OFFSET_SIZE + len(CATALOG)


FRAME_RAW_BYTES = CELL_W * CELL_H * 2        # 79872 bytes per raw frame
BG_RGB = (0x05, 0x0B, 0x18)                  # #050B18
MAX_BYTES = 0xA00000                        # hard rejection ceiling

# --------------------------------------------------------------------------
# lookup tables
# --------------------------------------------------------------------------

LUT5 = [v >> 3 for v in range(256)]   # 8 -> 5 bit (truncated)
LUT6 = [v >> 2 for v in range(256)]   # 8 -> 6 bit (truncated)
EXPAND5 = [((v << 3) | (v >> 2)) & 0xFF for v in range(256)]
EXPAND6 = [((v << 2) | (v >> 4)) & 0xFF for v in range(256)]
SHIFT3 = [(v << 3) & 0xFF for v in range(256)]       # r5 -> high byte bits
G_HI = [v >> 3 for v in range(256)]                  # g6 -> high byte bits
G_LO = [((v & 0x07) << 5) for v in range(256)]        # g6 -> low byte bits

PIXEL_TOLERANCE = 8   # 5-bit quantisation worst case is 7, 6-bit is 3


# --------------------------------------------------------------------------
# small helpers
# --------------------------------------------------------------------------

def human(n: int) -> str:
    step = float(n)
    for unit in ("B", "KiB", "MiB", "GiB"):
        if step < 1024.0 or unit == "GiB":
            return f"{int(step)} B" if unit == "B" else f"{step:.2f} {unit}"
        step /= 1024.0
    return f"{n} B"


def raw_deflate(data: bytes) -> bytes:
    """Raw DEFLATE (no zlib wrapper), level 9."""
    comp = zlib.compressobj(9, zlib.DEFLATED, -15)
    return comp.compress(data) + comp.flush()


def raw_inflate(data: bytes) -> bytes:
    """Inverse of raw_deflate; raises on truncated/corrupt input."""
    return zlib.decompressobj(-15).decompress(data)


# --------------------------------------------------------------------------
# image pipeline
# --------------------------------------------------------------------------

def load_sheet(path: str) -> Image.Image:
    with Image.open(path) as im:
        if im.size != (SHEET_W, SHEET_H):
            raise SystemExit(
                f"error: {path} is {im.size[0]}x{im.size[1]}, "
                f"expected {SHEET_W}x{SHEET_H}"
            )
        return im.convert("RGBA")


def composite_cell(sheet: Image.Image, index: int) -> Image.Image:
    """Crop the row-major cell and alpha-composite it over #050B18."""
    row, col = divmod(index, GRID_COLS)
    left = col * CELL_W
    top = row * CELL_H
    cell = sheet.crop((left, top, left + CELL_W, top + CELL_H))
    base = Image.new("RGBA", (CELL_W, CELL_H), (BG_RGB[0], BG_RGB[1], BG_RGB[2], 255))
    return Image.alpha_composite(base, cell).convert("RGB")


def encode_rgb565(rgb: Image.Image) -> bytes:
    """RGB image -> RGB565 little endian bytes (2 bytes per pixel)."""
    r, g, b = rgb.split()
    r5 = r.point(LUT5)
    g6 = g.point(LUT6)
    b5 = b.point(LUT5)
    # high byte = r5<<3 | g6>>3 ; low byte = (g6&7)<<5 | b5
    hi = ImageChops.add(r5.point(SHIFT3), g6.point(G_HI))
    lo = ImageChops.add(g6.point(G_LO), b5)
    count = rgb.size[0] * rgb.size[1]
    buf = bytearray(2 * count)
    buf[0::2] = lo.tobytes()
    buf[1::2] = hi.tobytes()
    return bytes(buf)


def quantisation_error(rgb: Image.Image) -> int:
    """Largest per-channel error introduced by the RGB565 quantisation."""
    worst = 0
    for channel, lut, expand in (
        (rgb.split()[0], LUT5, EXPAND5),
        (rgb.split()[1], LUT6, EXPAND6),
        (rgb.split()[2], LUT5, EXPAND5),
    ):
        restored = channel.point(lut).point(expand)
        delta = ImageChops.difference(channel, restored).getextrema()[1]
        if delta > worst:
            worst = delta
    return worst


def decode_rgb565(raw: bytes, width: int, height: int) -> bytes:
    """RGB565 little endian bytes -> RGB bytes (slow reference path)."""
    out = bytearray(width * height * 3)
    exp5 = EXPAND5
    exp6 = EXPAND6
    for i in range(width * height):
        j = i * 2
        word = raw[j] | (raw[j + 1] << 8)
        o = i * 3
        out[o] = exp5[(word >> 11) & 0x1F]
        out[o + 1] = exp6[(word >> 5) & 0x3F]
        out[o + 2] = exp5[word & 0x1F]
    return bytes(out)


def max_channel_delta(a: bytes, b: bytes) -> int:
    left = Image.frombytes("RGB", (CELL_W, CELL_H), a)
    right = Image.frombytes("RGB", (CELL_W, CELL_H), b)
    diff = ImageChops.difference(left, right)
    return max(band.getextrema()[1] for band in diff.split())


# --------------------------------------------------------------------------
# packing
# --------------------------------------------------------------------------

def pack(source_dir: str, max_bytes: int):
    payloads = []
    crcs = []
    per_pet = []
    samples = []
    total_raw = 0
    worst_qerr = 0

    for pet_index, name in enumerate(PET_NAMES):
        path = os.path.join(source_dir, ITEMS[pet_index][2])
        if not os.path.isfile(path):
            raise SystemExit(f"error: missing source sheet {path}")
        sheet = load_sheet(path)
        sizes = []
        pet_raw = 0
        pet_packed = 0
        for cell_index in range(CELLS):
            rgb = composite_cell(sheet, cell_index)
            raw = encode_rgb565(rgb)
            assert len(raw) == FRAME_RAW_BYTES
            qerr = quantisation_error(rgb)
            if qerr > worst_qerr:
                worst_qerr = qerr
            payload = raw_deflate(raw)
            if len(payload) > max_bytes:
                raise SystemExit(
                    f"error: frame {name}#{cell_index} packs to {len(payload)} bytes, "
                    f"above the {max_bytes} byte limit"
                )
            payloads.append(payload)
            crcs.append(zlib.crc32(raw) & 0xFFFFFFFF)
            sizes.append(len(payload))
            pet_raw += len(raw)
            pet_packed += len(payload)
            total_raw += len(raw)
            if cell_index in (0, CELLS - 1):
                samples.append((pet_index, cell_index, rgb.copy(), raw))
        per_pet.append((name, sizes, pet_raw, pet_packed))
        sheet.close()
        print(
            f"packed {name:<12} {CELLS:>3} frames  "
            f"raw {human(pet_raw):>11}  packed {human(pet_packed):>11}  "
            f"frame min {min(sizes)} max {max(sizes)} avg {sum(sizes)//len(sizes)}"
        )

    return payloads, crcs, per_pet, samples, total_raw, worst_qerr


def build_container(payloads):
    offsets = []
    cursor = DATA_START
    for payload in payloads:
        offsets.append(cursor)
        cursor += len(payload)
    offsets.append(cursor)          # final end offset
    total_file_size = cursor
    header = struct.pack(HEADER_FMT, MAGIC, PET_COUNT, CELLS, total_file_size)
    return header, offsets, total_file_size


# --------------------------------------------------------------------------
# verification
# --------------------------------------------------------------------------

def verify_file(path: str, crcs, samples):
    with open(path, "rb") as handle:
        data = handle.read()

    problems = []

    if len(data) < HEADER_SIZE + OFFSET_SIZE:
        raise SystemExit("error: written file is too small to hold header + offsets")

    magic, pets, cells, total = struct.unpack(HEADER_FMT, data[:HEADER_SIZE])
    if magic != MAGIC:
        problems.append(f"magic is {magic!r}, expected {MAGIC!r}")
    if pets != PET_COUNT:
        problems.append(f"pet count is {pets}, expected {PET_COUNT}")
    if cells != CELLS:
        problems.append(f"cell count is {cells}, expected {CELLS}")
    if total != len(data):
        problems.append(f"header total_file_size {total} != actual {len(data)}")

    off_base = HEADER_SIZE
    offsets = list(struct.unpack("<%dI" % OFFSET_COUNT, data[off_base:off_base + OFFSET_SIZE]))
    if offsets[0] != DATA_START:
        problems.append(f"first offset is {offsets[0]}, expected {DATA_START}")
    if offsets[-1] != len(data):
        problems.append(f"final offset {offsets[-1]} != file size {len(data)}")
    for i in range(len(offsets) - 1):
        if offsets[i + 1] <= offsets[i]:
            problems.append(f"offsets not strictly increasing at index {i}")
            break

    inflated_ok = 0
    for i, expected_crc in enumerate(crcs):
        chunk = data[offsets[i]:offsets[i + 1]]
        if len(chunk) != offsets[i + 1] - offsets[i]:
            problems.append(f"frame {i}: length mismatch")
            break
        try:
            raw = raw_inflate(chunk)
        except zlib.error as exc:
            problems.append(f"frame {i}: inflate failed ({exc})")
            break
        if len(raw) != FRAME_RAW_BYTES:
            problems.append(f"frame {i}: inflated to {len(raw)} bytes, expected {FRAME_RAW_BYTES}")
            break
        if (zlib.crc32(raw) & 0xFFFFFFFF) != expected_crc:
            problems.append(f"frame {i}: crc32 mismatch")
            break
        inflated_ok += 1

    pixel_ok = 0
    worst_delta = 0
    for pet_index, cell_index, rgb, raw_expected in samples:
        frame_index = pet_index * CELLS + cell_index
        chunk = data[offsets[frame_index]:offsets[frame_index + 1]]
        raw = raw_inflate(chunk)
        if raw != raw_expected:
            problems.append(f"frame {frame_index}: inflated bytes differ from encoder output")
            continue
        decoded = decode_rgb565(raw, CELL_W, CELL_H)
        delta = max_channel_delta(rgb.tobytes(), decoded)
        if delta > worst_delta:
            worst_delta = delta
        if delta > PIXEL_TOLERANCE:
            problems.append(f"frame {frame_index}: pixel roundtrip delta {delta} exceeds {PIXEL_TOLERANCE}")
            continue
        pixel_ok += 1

    return {
        "problems": problems,
        "inflated_ok": inflated_ok,
        "pixel_ok": pixel_ok,
        "pixel_total": len(samples),
        "worst_delta": worst_delta,
        "file_size": len(data),
    }


# --------------------------------------------------------------------------
# main
# --------------------------------------------------------------------------

def main(argv=None) -> int:
    parser = argparse.ArgumentParser(
        description="Pack Xixi pet sheets into an XPT2 binary atlas.",
    )
    parser.add_argument("source_dir", help="directory holding pets.json and sheets")
    parser.add_argument("output", help="path of the .bin file to write")
    parser.add_argument(
        "--max-bytes",
        type=lambda value: int(value, 0),
        default=MAX_BYTES,
        help=f"hard size ceiling for the file and each frame (default 0x{MAX_BYTES:X})",
    )
    args = parser.parse_args(argv)

    source_dir = os.path.abspath(os.path.expanduser(args.source_dir))
    output = os.path.abspath(os.path.expanduser(args.output))
    if not os.path.isdir(source_dir):
        sys.stderr.write(f"error: source directory not found: {source_dir}\n")
        return 2

    configure(source_dir)
    payloads, crcs, per_pet, samples, total_raw, worst_qerr = pack(source_dir, args.max_bytes)
    header, offsets, total_file_size = build_container(payloads)

    if total_file_size > min(args.max_bytes, MAX_BYTES):
        sys.stderr.write(
            f"error: output would be {total_file_size} bytes, "
            f"above the {args.max_bytes} byte limit\n"
        )
        return 1

    out_dir = os.path.dirname(output) or "."
    os.makedirs(out_dir, exist_ok=True)
    tmp_path = output + ".tmp"
    with open(tmp_path, "wb") as handle:
        handle.write(header)
        handle.write(struct.pack("<%dI" % OFFSET_COUNT, *offsets))
        handle.write(CATALOG)
        for payload in payloads:
            handle.write(payload)

    result = verify_file(tmp_path, crcs, samples)
    if result["problems"]:
        try:
            os.unlink(tmp_path)
        except OSError:
            pass
        for problem in result["problems"]:
            sys.stderr.write(f"verification failed: {problem}\n")
        return 1

    os.replace(tmp_path, output)

    packed_total = sum(len(p) for p in payloads)
    print("")
    print(f"header        : magic {MAGIC.decode()}  pets {PET_COUNT}  cells {CELLS}")
    print(f"header bytes  : {HEADER_SIZE}")
    print(f"offset table  : {OFFSET_COUNT} x uint32 LE = {OFFSET_SIZE} bytes")
    print(f"payload start : {DATA_START}")
    print(f"payload bytes : {packed_total} ({human(packed_total)})")
    print(f"raw bytes     : {total_raw} ({human(total_raw)})")
    print(f"ratio         : {total_raw / packed_total:.2f}x")
    print(f"file size     : {result['file_size']} bytes ({human(result['file_size'])}) "
          f"limit {args.max_bytes} (0x{args.max_bytes:X})")
    print(f"max frame     : {max(len(p) for p in payloads)} bytes")
    print("")
    print(f"verification  : {result['inflated_ok']}/{FRAME_COUNT} frames inflated, crc32 match")
    print(f"verification  : {result['pixel_ok']}/{result['pixel_total']} sampled frames "
          f"pixel roundtrip ok (max channel delta {result['worst_delta']})")
    print(f"verification  : max RGB565 quantisation error across all frames = {worst_qerr}")
    print("")
    print(f"written       : {output}")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
