#!/bin/bash
# FM1 Link test - checks the Brick can send MIDI to the FM-1 over USB
GAMEDIR="$(cd "$(dirname "$0")/fm1link" && pwd)"
cd "$GAMEDIR" || exit 1
chmod +x ./fm1link
./fm1link > "$GAMEDIR/log.txt" 2>&1
