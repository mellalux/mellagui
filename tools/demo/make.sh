#!/bin/bash
# The demo video of MellaGUI, made with the real compositor running headless (tools/demo/README.md).
# usage: tools/demo/make.sh        -> $WORK/mellagui-demo-en.mp4 and mellagui-demo-et.mp4 (WORK = $MELLAGUI_DEMO_DIR or build/demo)
set -eu
HERE=$(cd "$(dirname "$0")" && pwd)
ROOT=$(cd "$HERE/../.." && pwd)
export MELLAGUI_DEMO_DIR=${MELLAGUI_DEMO_DIR:-$ROOT/build/demo}
mkdir -p "$MELLAGUI_DEMO_DIR"
for p in mellagui mellagui-greeter mellagui-record mellagui-matrix mellagui-tom mellagui-mouse mellagui-server mellagui-server-helper; do
    [ -x "$ROOT/build/$p" ] || { echo "build/$p is missing: run make first"; exit 1; }
done
for c in ffmpeg ffprobe pactl python3; do command -v $c >/dev/null || { echo "$c is missing"; exit 1; }; done
cd "$HERE"
python3 intro.py intro-en.mp4
python3 intro.py intro-et.mp4 et
python3 phase1.py p1.mp4                      # the login screen
python3 saverclip.py sv.mp4                   # the saver's room with Tom and Filip in view

# the desktop's sound goes to a null sink of its own (never to the speakers); the recording does not start without it
pactl list short sinks | grep -q $'\tmgdemo\t' && { echo "a sink mgdemo is already there"; exit 1; }
MOD=$(pactl load-module module-null-sink sink_name=mgdemo sink_properties=device.description=mgdemo)
trap 'pactl unload-module "$MOD"' EXIT
sleep 0.5
pactl list short sinks | grep -q $'\tmgdemo\t' || { echo "the sink mgdemo did not come"; exit 1; }
python3 phase2.py p2.mp4 p3.mp4               # the desktop (about 5 minutes) and the lock screen
pactl unload-module "$MOD"; trap - EXIT

python3 splice.py p2.mp4 p2s.mp4
python3 assemble.py mellagui-demo-en.mp4 p2s.mp4 p3.mp4 intro-en.mp4
python3 assemble.py mellagui-demo-et.mp4 p2s.mp4 p3.mp4 intro-et.mp4 "$HERE/captions-et.json"
echo "done: $MELLAGUI_DEMO_DIR/mellagui-demo-en.mp4 $MELLAGUI_DEMO_DIR/mellagui-demo-et.mp4"
