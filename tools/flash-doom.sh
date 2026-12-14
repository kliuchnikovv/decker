#!/usr/bin/env bash
# flash-doom.sh — flash the deck firmware AND the Doom WAD.
#
# The WAD does not fit in the app partition, so it lives in its own 'wad'
# partition (5 MB, type 0x42 / subtype 0x06). See huge_app.csv for the layout.
#
#   ./tools/flash-doom.sh /dev/cu.usbmodemNNN
#
# The WAD is not distributed with the firmware: point WAD at a local copy of
# the shareware DOOM1.WAD. It is freely available from id Software's own
# distribution channels; the commercial IWADs are not, and are not id
# Software's to redistribute.
set -euo pipefail

PORT="${1:-/dev/cu.usbmodem1401}"
ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd)"
WAD="${WAD:-$ROOT/tools/doom1.wad}"

# The 'wad' partition: offset 0xAF0000, size 0x500000 (see huge_app.csv).
WAD_OFFSET=0xAF0000
WAD_SIZE=$((0x500000))

if [ ! -f "$WAD" ]; then
  echo "flash-doom: WAD not found: $WAD" >&2
  echo "  set WAD=/path/to/doom1.wad" >&2
  echo "  the shareware DOOM1.WAD is freely available from id Software's" >&2
  echo "  own distribution channels; no WAD is shipped with this repo." >&2
  exit 1
fi

SIZE=$(wc -c < "$WAD" | tr -d ' ')
if [ "$SIZE" -gt "$WAD_SIZE" ]; then
  echo "flash-doom: WAD is $SIZE bytes, the partition holds $WAD_SIZE" >&2
  exit 1
fi

# The partition table has to be in place BEFORE the WAD lands at its offset,
# so it goes in first. The app image carries the table, but on a board that
# has never been flashed the table may not exist yet -- and a WAD written to
# 0xAF0000 with no table there is invisible to the firmware.
echo "flash-doom: flashing the partition table and the app"
cd "$ROOT"
pio run -e rlcd-deck -t upload --upload-port "$PORT"

echo "flash-doom: flashing the WAD ($SIZE bytes) to 0x$(printf '%X' "$WAD_OFFSET")"
esptool.py --chip esp32s3 --port "$PORT" --baud 460800 \
  write_flash "$WAD_OFFSET" "$WAD"

echo "flash-doom: done"
echo
echo "Now launch Doom from the launcher. The console log over USB will show:"
echo "  [doom] starting the game task"
echo "  [doom] framebuffer 320x200 indexed, panel 15000 bytes"
echo "  WAD partition mapped: ... bytes (zero-copy lumps)"
