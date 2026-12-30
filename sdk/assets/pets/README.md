# Original xixi pets

Ten original designs and their animation source are included under the
repository license. Use Python 3 and Pillow 10.4 or later. Run these commands
from this directory. The renderer rebuilds the included sheets and preview.
Skip it when packing your own catalog.

```sh
python3 art/render.py
python3 xixi_packer.py originals /path/to/private/pets.bin
```

Flash XPT2 firmware and its pack together. The Waveshare profile places the
pack at 0x500000 with a limit of 0xa00000 bytes for the base pack. The previous raw pack is
incompatible. Each 192 × 208 cell is composited over #050B18 and converted
to little-endian RGB565 before lossless raw DEFLATE compression. Indexing
each cell separately permits random access with two alternating frame buffers.
The 88 slots include padding. Only occupied cells enter the animation tracks.

| Action | Row | Frames | First frames (ms each) | Last frame (ms) |
| --- | --- | --- | --- | --- |
| Idle | 0 | 6 | 1680, 660, 660, 840, 840 | 1920 |
| Run right | 1 | 8 | 120 | 220 |
| Run left | 2 | 8 | 120 | 220 |
| Wave | 3 | 4 | 140 | 280 |
| Jump | 4 | 5 | 140 | 280 |
| Failed | 5 | 8 | 140 | 240 |
| Wait | 6 | 6 | 150 | 260 |
| Run | 7 | 6 | 120 | 220 |
| Review | 8 | 6 | 150 | 280 |

Double-press the lower button, then choose PET → PREV or NEXT. On the idle home screen, tap
the pet to cycle through actions. Each preview runs three times before idle
resumes. Hold a point on the pet to select a gaze pose from rows 9 and 10,
or the neutral pose at row 0 column 6 near the centre. Release to return to
idle. Speech and connection states take priority. The physical PTT button
remains the only speech trigger.

## Design your own catalog

A local `pets.json` replaces the default list. Supply one to ten original
sheets and put the default pet first. You can use an entirely original
catalog without acquiring any bundled art. An example with a single pet follows.

```json
[{"id":"my-pet","name":"My Pet","file":"my-pet.png"}]
```

Use distinct lowercase ASCII slugs of up to 24 characters. The device
reserves `uploaded` for the phone. Names use 1–16 printable ASCII characters
for the screen font. PNG and WebP files must be in the same directory as
the manifest. All rows are zero-based in the table above. Fill cells from
left to right, then leave unused cells fully transparent. The 57 timed
frames, one neutral gaze and 16 directional poses occupy 74 of 88 cells.

## Phone import

On a connected gadget with `pet.slots`, browse slots 1–10 in the Pet card.
Use the copy icon to include your description and the exact frame order in
the agent prompt. The agent delivers pet.zip containing only pet.png at its
root (ZIP Store or Deflate, no encryption or comment). A bare PNG works too.
Save it to Files, tap **Upload**, choose the file, name the pet and inspect
the preview. Use a non-interlaced 8-bit RGBA PNG up to 12 MiB. The phone
packs it locally, up to 2.5 MiB per pet. The phone retains imports for reuse.
Keep private imports and binary packs out of version control.

Upload replaces only the numbered slot. Replacing the active slot changes
the screen immediately. Otherwise press **Use** after browsing. Empty slots
cannot be selected. The app checks the slot and CRC after transfer. Firmware
checks every frame and commits the directory to NVS only after successful
verification. Space for a replacement is required before the old copy can
be reclaimed. Inspect `pet.list.max_upload` for the largest safe transfer.

The default 32 MiB board layout keeps the existing 0xf20000-byte pets partition
and base pack. Ten slots do not guarantee space for ten maximum-size uploads.
For new 32 MiB boards only, a fresh configuration may append sdkconfig.gallery
to SDKCONFIG_DEFAULTS after sdkconfig.defaults. This uses partitions-gallery.csv
and a 27 MiB pets partition. For one factory pet and nine empty slots,
build a manifest with only one entry. Keep the phone preview assets aligned
with the factory catalog. Never switch layouts during a program-only update.
