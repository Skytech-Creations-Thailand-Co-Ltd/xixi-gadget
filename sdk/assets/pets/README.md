# Qi Bao Bao · 奇宝宝

![Seven stages of the weather companion](../../../docs/qibao.png)

The egg is drawn by the firmware. After hatching, the sky-blue cloud crown, sun and belly markings change as you care for your companion. The gadget stores progress locally. Each phone checks the current artwork and stage when it connects. A cached preview can be reused if its size and checksum still match.

## Import with TavinConnects

On a build with growth support, download [QiBaoBao.zip](QiBaoBao.zip), connect the gadget and choose **Upload ZIP** in the pet card. Keep the ZIP intact. Replacing artwork preserves growth. The factory-only extra animations are available when the factory look is active.

The ZIP contains seven transparent PNG sheets named `001.png` through `007.png` in order at the root, stored without compression or extra metadata. Each sheet is 1536 × 2288 pixels with eight columns and eleven rows of 192 × 208 cells. Use 7, 8, 8, 4, 5, 8, 6, 6, 6, 8 and 8 frames per row, leaving unused cells transparent. That gives 518 active frames. Keep the ZIP within 24 MiB, each PNG within 12 MiB and the converted growth pack within 5 MiB.

## Draw the voice states

Use these one-based rows at every age. Start with a readable expression in the first frame and keep the character centered. The remaining cells on each row are transparent.

| Action | Row | Loop |
| --- | --- | --- |
| Hold PTT | 7 | Six frames, closed mouth, attentive head tilt and inward sound ripples by the ear. |
| Release PTT and wait for audio | 9 | Six frames, eyes up, closed mouth and thought bubble with 1, 1, 2, 2, 3, 3 dots. Keep looping through buffering. |
| Play the reply | 4 | Four mouth shapes in order, wide with tongue, nearly closed, rounded O and closed smile. |
| Reconnect | 8 | Six frames, antenna with 1, 2, 3 signal arcs twice. |

Use matching firmware and artwork. Older designs may still wave or run on these rows.

## Rebuild the factory artwork

Run the renderer from this directory with Python 3, Pillow and NumPy. The example uses a new output directory because the renderer overwrites files with matching names.

```sh
out=$(mktemp -d)
renderer="$PWD/qibao.py"
(cd "$out" && python3 "$renderer")
```

* `qibao.xpt2` is the XPG1 phone preview bundle containing seven XPT2 sheets. Its bytes may differ across compression libraries. The shipped copy matches the bundled app preview.
* `pets.bin` adds 52 FXD1 frames per stage, giving 882 active frames on the factory image. Use only the generated factory image for the pets partition of a **blank board**. See [initial setup](../../../AGENT-SETUP.md). Rewriting this partition can erase uploaded looks.
* `preview.png` shows three sample poses across the seven stages. The seven PNGs and ZIP are also regenerated.

## Legacy catalog tools

The following examples target older gallery firmware. Use the renderer above for the current companion.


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
