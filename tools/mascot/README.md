# Mascot tools

The launcher/About mascot is a 48×48 monochrome cat.

- **Base frame:** `lib/deck_core/cat48.h` — single hand-made frame
  (row-major, MSB-first, 1 = ink, 288 bytes).
- **Animation:** `lib/deck_core/cat48_anim.h` — generated frames
  (head nod + tail-tip flick), rendered by `mascot.cpp` with `u8g2 drawBitmap`.
  The "meow" speech bubble is drawn separately in `mascot.cpp` (not a frame).

## Regenerate the animation

After editing `cat48.h` (or the tuning constants / `plan` in the script):

```bash
python3 tools/mascot/gen_anim.py --emit     # writes lib/deck_core/cat48_anim.h
python3 tools/mascot/gen_anim.py            # preview all frames as ASCII
python3 tools/mascot/gen_anim.py --json /tmp/f.json   # frames as JSON (for an HTML preview)
```

Then rebuild/flash as usual:

```bash
pio run -t upload --upload-port /dev/cu.usbmodemNNN
```

## How it works

The animator only *transforms* the base frame, so the motion always matches
whatever `cat48.h` holds. Only the free upper tail tip moves horizontally
(`TIP_MAXY` / `TIP_X`) and the head band shifts vertically (`HEAD_MAXY`) — the
tail's riser and its join to the body stay fixed, so the tail never detaches.
Edit the `plan` list of `(head_off, tail_off)` to change the loop.
