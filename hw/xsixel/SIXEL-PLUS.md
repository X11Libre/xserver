<!--
SPDX-License-Identifier: X11 OR MIT OR AGPL-3.0-or-later

Copyright (C) 2026 by the Dyne.org foundation
Designed, written and maintained by Denis Roio <jaromil@dyne.org>
-->

# SIXEL+ wire protocol, version 1

SIXEL+ is Xsixel's extension to the terminal stream. The X11 server sends
display updates to the terminal and receives keyboard and mouse input on the
same PTY. A client can advertise any subset of the extensions. Xsixel sends
ordinary SIXEL to terminals that advertise only standard SIXEL support.

This reference describes the wire behavior implemented by Xsixel and
`sixel-desktop`. It gives the information needed to implement either peer.
The final section identifies choices specific to the reference software.

## Byte conventions

- `S` is the server and `C` is the terminal client. `S → C` and `C → S`
  indicate direction and are excluded from the byte stream.
- `ESC` is `0x1B`. Use the 7-bit forms `CSI` = `ESC [`, `DCS` = `ESC P`, and
  `ST` = `ESC \`. A client parser can also accept the corresponding single-byte
  C1 forms `0x9B`, `0x90`, and `0x9C`. Use the 7-bit forms for client replies
  to Xsixel, including live frame acknowledgments.
- In the notation below, spaces separate terms visually. On the wire, join
  the terms directly. `=`, `;`, `?`, `$`, the final letter, and any payload
  shown are literal bytes. Encode integer fields in unsigned ASCII decimal.
  Send explicit zeroes for fields whose value is zero.
- Decoding is incremental. A read may end between any two bytes, including
  between `ESC` and the second byte of `ST`. A sender must finish or cancel a
  DCS before writing another command. `CAN` (`0x18`) and `SUB` (`0x1A`) cancel
  the current control sequence or string. A receiver must discard uncommitted
  RGB24 and cursor payloads on cancellation. Consume unsupported DCS strings
  through `ST` or cancellation so their payload cannot appear as terminal text.
- Geometry is measured in drawable pixels, apart from the text grid and
  ordinary cell-addressed terminal commands. The drawable origin is the top
  left, with `x` increasing rightward and `y` downward. Rectangle bounds are
  half-open, `[x, x + width)` and `[y, y + height)`.

## Message summary

| Direction | Wire form | Purpose |
| --- | --- | --- |
| S → C | `CSI = 1 s` | Request SIXEL+ version 1 capabilities |
| C → S | `CSI = 1 ; offer ; dpi s` | Advertise a mask and preferred X11 DPI |
| S → C | `CSI = 1 ; selected s` | Confirm the selected subset |
| S → C | `CSI = 1 w` | Begin or reannounce the scroll stream |
| S → C | `CSI = 1 ; width ; height ; columns ; rows t` | Announce canvas geometry |
| S → C | `DCS = 1 ; x ; y ; width ; height ; compressedBytes r payload ST` | Write one lossless RGB24 rectangle |
| S → C | `CSI = 1 ; reference ; x ; y ; width ; height ; destinationRow ; rows ; sourceRow v` | Copy rows within a rectangle from the previous frame |
| S → C | `CSI = frameId n` | End a numbered frame |
| C → S | `CSI = frameId n` | Acknowledge a decoded frame |
| C → S | `CSI = frameId x` | Reject a frame in the scroll stream |
| S → C | `DCS = 1 ; width ; height ; hotX ; hotY p payload ST` | Change the local pointer shape or visibility |
| S → C | `CSI = 1 u` | Request legacy RGB24 support |
| C → S | `CSI = 1 ; dpi u` | Offer legacy RGB24 and preferred DPI |
| C → S | `CSI = 1 ; 1 w` | Offer legacy scroll copies before replying to the RGB24 query |

The first parameter `1` in the versioned controls identifies version 1.
In `CSI = frameId n` and `CSI = frameId x`, the sole parameter is the frame ID.
The direction distinguishes a frame end from its acknowledgment.

## Startup and capability selection

1. Establish an interactive terminal or PTY with nonzero columns and rows.
   For a pixel-addressed desktop, report pixel dimensions consistent with the
   grid. For example, an 80-by-24 grid with 8-by-16-pixel cells reports 640 by
   384 pixels. With SSH, these values travel in the PTY request.
2. The server sends `CSI = 1 s` before its Primary Device Attributes (DA1)
   request, `CSI c`. An opted-in version 1 client sends
   `CSI = 1 ; offer ; dpi s` **before** its DA1 reply. Reply promptly and keep
   replies in request order. Xsixel uses one shared startup deadline of
   1 second and can stop reading startup replies as soon as the standard
   probes have been satisfied. Ignore the private query if the client declines
   negotiation or does not recognize the version.
3. The DA1 reply must still advertise SIXEL option `4`, for example
   `CSI ? 63 ; 4 c`. Xsixel requires this reply even if the client advertises
   RGB24. A DA1 reply without SIXEL, or a missing DA1 reply, causes startup to
   fail. A valid DA1 reply without a SIXEL+ offer allows standard SIXEL, subject
   to the server's mode switch.
4. The server selects a subset of the offer. It sends `CSI = 1 ; selected s`
   before sending extended data. A compatible client waits for this selection,
   then enables only the selected features. Discard a selection containing
   unoffered bits or an unmet dependency. A selection of `0` is valid and leaves
   frame delivery on standard SIXEL. Negotiate once at startup and keep the
   feature set for the session, including across resizes.

| Value | Feature | Dependency |
| ---: | --- | --- |
| 1 | Lossless RGB24 rectangles and preferred X11 DPI | Drawable fits the RGB24 limit |
| 2 | Vertical scroll copies | Values 1 and 4 |
| 4 | Decoded-frame acknowledgments | Works with either RGB24 or standard SIXEL frames |
| 8 | Client-drawn pointer shapes | Independent of the framebuffer encoding |
| 16 | Live resize through PTY geometry | Independent of the framebuffer encoding |

`offer` and `selected` are bit masks. For example, `31` offers every version 1
feature and `29` omits scroll copies. Xsixel ignores unknown offered bits and
applies server overrides before selecting. Send each of `offer` and `dpi` as
one to five decimal digits. The DPI range is 48 through 768, including when
the offer omits RGB24. Clients without a DPI preference can send `96`.
Xsixel applies the preferred DPI if RGB24 is selected and an explicit `-dpi`
value has not already set the resolution.

### Standard terminal queries

These are ordinary terminal controls used during startup. They are outside the
SIXEL+ feature mask. Xsixel can obtain pixel and cell geometry from the PTY or
from the terminal's replies.

| Request | Reply or effect |
| --- | --- |
| `CSI 14 t` | `CSI 4 ; pixelHeight ; pixelWidth t` if PTY pixel dimensions were unavailable |
| `CSI 16 t` | `CSI 6 ; cellHeight ; cellWidth t` when Xsixel needs exact cell dimensions for SIXEL patches |
| `CSI ? 1016 h`, then `CSI ? 1016 $ p` | Attempt SGR pixel mouse mode, then query it. Reply `CSI ? 1016 ; status $ y`. Xsixel uses pixel coordinates for status `1` or `3` and falls back to SGR cell coordinates otherwise. |
| `CSI c` | Primary Device Attributes, including option `4` for SIXEL |

If the pixel size is unavailable, Xsixel tries to derive it from a cell-size
reply and the PTY grid. Its final fallback is 8 by 16 pixels per cell. For the
standard control definitions, see the [xterm control sequences](https://invisible-island.net/xterm/ctlseqs/ctlseqs.html).

## Geometry, normal frames, and live resize

Xsixel sends `CSI = 1 ; width ; height ; columns ; rows t` before the first
frame at startup and after a geometry change whenever RGB24 or live resize is
selected. Pixel dimensions come first in width-height order, and grid
dimensions follow in column-row order. This differs from the height-width
ordering of `CSI 14 t` and `CSI 16 t` replies. The first frame in that geometry
covers the entire canvas. In a scroll stream, `CSI = 1 w` precedes each of
these geometry announcements.

When live resize is selected, the client requests a new size through the PTY,
using `TIOCSWINSZ` locally or the SSH `window-change` channel request remotely.
The fields are the desired columns, rows, width in pixels, and height in
pixels. Xsixel accepts positive dimensions up to 4096 pixels per axis for a
live resize. The pixel width must be divisible by the column count, and the
pixel height by the row count. Prefer requests with consistent cell metrics.
See [RFC 4254, section 6.7](https://www.rfc-editor.org/rfc/rfc4254.html#section-6.7).

The client should keep the old canvas visible until it receives the matching
geometry announcement and commits the first complete frame of the new size.
It can scale the old canvas and pause pointer reports during this interval.
Rebuild the canvas and invalidate the scroll reference when changing geometry.
Apply the new input mapping when the new canvas is ready. The server finishes
any already-started old-size packet before the announcement. Frame IDs
continue across the resize. A geometry announcement marks the transition even
when dimensions have changed only in rows or columns.

With RGB24 selected and live resize disabled, the initial geometry still
defines the fixed canvas. With RGB24 disabled, Xsixel sends standard SIXEL
frames or positioned SIXEL patches. The server uses terminal cell positioning
for patches and sends a full frame when a patch could scroll the viewport or
the geometry is unsuitable. Other selected features, such as a local pointer
or acknowledgments, still apply to the standard SIXEL frames.

For standard SIXEL, Xsixel sends `CSI ? 80 h` and `CSI H` before a full `DCS q`
image. For a positioned patch it sends `CSI ? 80 l` and
`CSI row ; column H`, with one-based cell coordinates. The fixed-palette path
can send patches. The adaptive and high-color SIXEL paths send full images.

## RGB24 rectangles

```text
DCS = 1 ; x ; y ; width ; height ; compressedBytes r payload ST
```

The body describes one rectangle of packed `R G B` bytes with 8 bits per
channel. Pixels run left to right, rows run top to bottom, and rows have no
padding. The raw size is exactly `width * height * 3` bytes. Both drawable
axes are limited to 4096 pixels. The rectangle must have positive dimensions
and fit entirely inside the current canvas. The first rectangle for a new
canvas is a full frame at `(0, 0)`. Subsequent rectangles replace their
destination pixels. The terminal text cursor does not move when these
rectangles arrive.

Compress the raw bytes as one zlib stream, including its wrapper and Adler-32
checksum. Use the standard Base64 alphabet `A–Z a–z 0–9 + /`, omit `=` padding,
and send the body without spaces or line breaks. `compressedBytes` counts
bytes in the zlib stream before Base64 encoding. The payload has
`ceil(4 * compressedBytes / 3)` ASCII characters. Any unused bits in the last
Base64 digit must be zero. See [RFC 1950](https://www.rfc-editor.org/rfc/rfc1950)
and [RFC 4648, section 4](https://www.rfc-editor.org/rfc/rfc4648#section-4).

Before allocating, validate the rectangle and the positive compressed length
using checked arithmetic. The version 1 wire limit is
`rawBytes + floor(rawBytes / 4) + 128` compressed bytes. Bound decompression
to the declared raw size. Check the Base64 alphabet, length and unused bits,
the zlib checksum and end of stream, exact consumption of the declared
compressed bytes, and exact production of the raw size. Reject extra data or
another zlib stream inside the DCS. Wait for `ST` before accepting the decoded
rectangle. A rectangle with an invalid header, body, or terminator must leave
the committed canvas unchanged. With scroll copies active, stage rectangles
until the frame marker as described below.

## Frame acknowledgments and pacing

When value `4` is selected, the server ends each desktop frame with
`CSI = frameId n`. Frame IDs are decimal values from `1` through `999999`.
Xsixel starts at `1`, increments for every numbered frame, and wraps from
`999999` to `1`. A cursor-only update does not have a frame ID.

After decoding and committing the whole frame, the client sends the same
`CSI = frameId n` back. Rendering or GPU presentation can occur later. For a
non-scroll stream, the decoded SIXEL image or RGB rectangle commits at its
terminator and the following marker identifies it. Skip the acknowledgment
if the update failed to decode. A non-scroll stream has no rejection message.
In a scroll stream, decide whether to acknowledge or reject only when the
marker arrives.

Xsixel treats a response for an outstanding ID as cumulative through that ID
for purposes of pacing. It ignores responses for IDs outside its current
window. Reply promptly and in order. With feedback unavailable, Xsixel can
continue after its timeout. On a working connection, the client should still
process every numbered frame in sequence, even if it chooses not to present
every frame to the user.

## Vertical scroll copies

The selected mask must include RGB24, scroll copies, and acknowledgments.
`CSI = 1 w` activates the scroll stream before its geometry announcement. With
scroll active, a numbered frame has one of two layouts.

1. One RGB24 rectangle followed by the frame marker. It may cover the entire
   canvas or only a changed region.
2. One copy command, then its residual RGB24 rectangles, then the frame marker.

```text
CSI = 1 ; reference ; x ; y ; width ; height ; destinationRow ; rows ; sourceRow v
```

The command describes a box in absolute pixel coordinates on the current
canvas. `destinationRow` and `sourceRow` are zero-based offsets relative to
the top of that box. Copy `rows` rows of `width` pixels each, at the same
horizontal position. The box and both row spans must be in bounds, `width`,
`height`, and `rows` must be positive, and the two row offsets must differ.
`reference` is the ID of the immediately previous committed frame that the
server has received an acknowledgment for. Xsixel uses a copy only when the
latest frame it sent is also its acknowledged reference.

Copy from the pixels in the reference, even if source and destination overlap.
For in-place implementations, move rows top to bottom when the destination
is above the source and bottom to top when it is below the source. Apply the
residual rectangles **after** the copy. Send one rectangle for each nonempty
area outside the destination span, in the order shown below.

| Order | Rectangle `(x, y, width, height)` |
| --- | --- |
| Above the destination | `(x, y, width, destinationRow)` |
| Below the destination | `(x, y + destinationRow + rows, width, height - destinationRow - rows)` |

Omit any zero-height rectangle. The region outside the box keeps the pixels
from the reference frame. Xsixel compares the serialized size with a regular
RGB update and uses a copy only when it saves bytes.

### Commit and recovery

Stage the copy and all residual rectangles without changing the displayed
canvas. At `CSI = frameId n`, validate the complete update before committing.
An ordinary partial RGB rectangle or a copy requires a valid reference and
the next frame ID, allowing wraparound. A copy must name the stored reference
and have the exact residuals in order. A single valid full RGB frame can
establish a new reference with any valid frame ID.

On success, commit the update, save its ID as the reference, and return
`CSI = frameId n`. On failure, discard all staged changes, keep the last good
pixels visible, invalidate the reference, and return `CSI = frameId x`.
Reject subsequent dependent updates until a valid full frame arrives.
On receipt of a rejection for an outstanding ID, Xsixel drops its copy
reference and queues a full RGB refresh. Other frames can already be in
flight. A new canvas also requires a full frame before dependent updates.
After a disconnection, discard any staged update and renegotiate on the next
connection.

## Local cursor

```text
DCS = 1 ; width ; height ; hotX ; hotY p payload ST
```

A normal cursor has dimensions from 1 through 128 pixels per axis. The
hotspot `(hotX, hotY)` is a zero-based pixel coordinate inside the image. The
payload consists of exactly `width * height * 8` lowercase ASCII hex digits.
Each group of eight digits is one straight-alpha ARGB pixel in `AARRGGBB`
order. Pixels run left to right and top to bottom. A pixel with alpha `00` is
transparent. Place the hotspot at the client's pointer position.

| `width;height;hotX;hotY` | Payload | Meaning |
| --- | --- | --- |
| `0;0;0;0` | Empty | Hide the pointer |
| `0;0;1;0` | Empty | Show the client's default arrow |

Apply the shape only after `ST` and successful validation. Malformed or
canceled cursor messages leave the previous shape active. Cursor messages can
precede a frame or arrive alone. They are independent of frame
acknowledgments and carry no pointer position. When local drawing is active,
Xsixel leaves the cursor out of the framebuffer. The client moves its pointer
immediately and continues forwarding hover, button, drag, and wheel events to
the X11 server.

Pointer input still uses standard terminal mouse reports. Xsixel enables
any-motion tracking with `CSI ? 1003 h`. Send SGR events as
`CSI < code ; x ; y M` for movement and presses, or use `m` for button
release. Report one-based drawable pixel coordinates in mode 1016 and
one-based column and row coordinates in mode 1006. The drawable in this
calculation is the current committed desktop, excluding local window chrome
and margins. Key input also uses the terminal's existing byte stream.

## Legacy RGB24 compatibility

An older server can send `CSI = 1 u` before its DA1 query. A legacy-capable
client replies `CSI = 1 ; dpi u` before DA1. If it also supports the legacy
scroll stream, it first sends `CSI = 1 ; 1 w`. The RGB rectangles, cursor
images, geometry, and numbered frames use the same encodings as above.
Legacy peers have no selection mask. The server's legacy flags enable the
extra features and `CSI = 1 w` announces when scroll is active.

Current Xsixel sends the legacy probe in automatic mode when started with
`-rgb24`. It can send both probes in the same startup exchange. A client that
supports both can answer both before DA1. Xsixel prefers a valid version 1
SIXEL+ offer and confirms it with the selection message. With only a valid
legacy RGB24 reply it runs the legacy path. `-sixel` forces standard SIXEL and
suppresses both private probes. `-sixel-plus` requires a version 1 SIXEL+
offer and still honors individual feature overrides.

## Worked transcript

This example uses a three-column, four-row grid with one-pixel cells to keep
the RGB payloads small. A receiver can use it to test the wire format even
though Xsixel's copy search normally operates on larger images. Each line is a
separate write in the indicated direction. Use the byte forms of `CSI`, `DCS`,
and `ST` from the first section and remove notation spaces and line endings.

```text
S → C   CSI = 1 s
C → S   CSI = 1 ; 31 ; 96 s
S → C   CSI ? 1016 h
S → C   CSI ? 1016 $ p
C → S   CSI ? 1016 ; 1 $ y
S → C   CSI c
C → S   CSI ? 63 ; 4 c
S → C   CSI = 1 ; 7 s
S → C   CSI = 1 w
S → C   CSI = 1 ; 3 ; 4 ; 3 ; 4 t
S → C   DCS = 1 ; 0 ; 0 ; 3 ; 4 ; 44 r eJxjYGRiZmFlY+fg5OLm4eXjFxAUEhYRFROXkJSSlpGVk1dQVFIGAB5+Anc ST
S → C   CSI = 1 n
C → S   CSI = 1 n
S → C   CSI = 1 ; 1 ; 0 ; 0 ; 3 ; 4 ; 0 ; 3 ; 1 v
S → C   DCS = 1 ; 0 ; 3 ; 3 ; 1 ; 17 r eJyzsbWzd3B0cnYBAAsNAkE ST
S → C   CSI = 2 n
C → S   CSI = 2 n
```

Frame 1 decodes to 36 bytes with values `0` through `35`. Frame 2 takes rows
1–3 of frame 1 and puts them at rows 0–2. The RGB residual supplies row 3.
The committed frame contains bytes `9` through `35`, followed by `60` through
`68`. If frame 1 is unavailable, frame 2 is rejected with `CSI = 2 x` and the
client waits for a new full frame.

For a separate cursor example, `DCS = 1 ; 2 ; 1 ; 1 ; 0 p 80ff000000000000 ST`
defines a two-pixel cursor with a half-transparent red first pixel and a
transparent second pixel. Its hotspot is on the second pixel.

## Interoperability checks

- Start with a DA1 reply alone. Verify standard SIXEL display and input.
  Then offer only RGB24 and verify that the server emits geometry and RGB24
  without numbered frames or a scroll marker.
- Split the transcript across reads at every byte boundary, including the
  Base64 and hex payloads and both bytes of `ST`. The visible result and
  replies should match an unsplit transcript.
- Exercise overlapping scroll copies in both directions. Check stale
  references, a skipped frame ID, wrong residual order, the `999999` to `1`
  wrap, and recovery with a full frame after a rejection.
- Check a resize with a frame in flight, a cursor packet between frames, and
  malformed or canceled extension payloads. Validate that an incomplete RGB24
  or cursor payload leaves the last committed pixels and cursor shape intact.

## Implementation notes and source references

- Xsixel's pacing policy starts with a 34 ms minimum frame interval. It allows
  two outstanding frames and waits for feedback when that window fills. It
  raises the minimum interval to 67 ms under pressure and reclaims the oldest
  slot after 3000 ms. While recovering, it reduces the interval by 4 ms every
  eight frames back to 34 ms. These are server policy values. Client
  interoperability depends on correct frame IDs and prompt replies.
- Xsixel polls for PTY geometry changes every 40 ms with live resize enabled.
  `sixel-desktop` waits for 250 ms of stable window geometry before requesting
  a resize. It keeps its startup SIXEL canvas within 2048 by 1024 pixels and
  can expand an RGB24 canvas to 4096 by 4096. Other clients can choose their
  own window sizing and presentation policies within the wire limits.
- A replay reader can derive capabilities from the captured server selection,
  then apply full frames, deltas, and resizes in stream order. Provide the
  initial geometry or retain the captured geometry announcement. Replay can
  consume frame markers without sending live acknowledgments or rejections.
- The backend sources are [capability bits](sixel-plus.h), [terminal startup
  and input](sixel.c), [frame and cursor output](present.c), [RGB24
  encoding](rgb24.c), [scroll copy search](scroll-copy.h), and [pacing](pacing.c).
  The [PTY protocol test](../../test/scripts/xsixel_protocol.py) exercises
  negotiation and fallback. The reference [client decoder and state
  machine](https://github.com/dyne/sixel-desktop/blob/19eabdc/src/vt/vt.c) and
  [VT tests](https://github.com/dyne/sixel-desktop/blob/19eabdc/tests/vt_unit.c)
  include scroll validation, recovery, cursor decoding, and legacy examples.
