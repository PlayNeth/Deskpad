#!/bin/bash
# Media Player's engine (apps/media/engine.c) under ASan: films whose sound ends early, begins late, is in a kind that
# isn't known, or whose pictures are; a sound a second long; the same with no sound card; quick seeks; subtitles in
# UTF-8, UTF-16 and Windows-1252. Problems only.
#   playtest.sh SOURCE BUILD     (BUILD: a plain build of it, for libdeskpad.so)
D=$(dirname "$(readlink -f "$0")")
R=$(realpath "${1:-$D/../..}") B=$(realpath "${2:-$R}")
T=$(mktemp -d); PA=
trap '[ -n "$PA" ] && kill $PA 2>/dev/null; rm -rf "$T"' EXIT
LIBS="libavformat libavcodec libavfilter libavutil libswscale libswresample libpulse-simple x11-xcb xcb-dri3 x11 xrender xext"
gcc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation \
	-I"$R/common" -I"$R/apps/media" -I"$R/apps/moviemaker" $(pkg-config --cflags freetype2 libpng $LIBS) \
	"$D/playtest.c" "$R/apps/media/engine.c" -o "$T/playtest" -L"$B" -ldeskpad -Wl,-rpath,"$B" $(pkg-config --libs $LIBS) -pthread -lm 2>&1 |
	grep -E 'error|warning|undefined'
[ -x "$T/playtest" ] || exit 1
cd "$T" || exit 1
F="ffmpeg -loglevel error -nostdin -y"
film() { $F -f lavfi -i "testsrc=s=320x240:r=25:d=$2$5" $4 -f lavfi -i "sine=440:d=$3:r=48000" -c:v libx264 -preset ultrafast -g 25 $6 -c:a aac "$1"; }
film whole.mkv 5 5
film short.mkv 5 2
film bit.mkv 3.08 3
film late.mkv 4 2 "-itsoffset 2"
# (enough of it that what's read ahead fills up)
film heavy.mkv 5 5 "" ",scale=640x480,noise=alls=80:allf=t" "-b:v 40M -minrate 40M -maxrate 40M -bufsize 10M"
$F -f lavfi -i "sine=440:d=1:r=48000" ding.wav
sed 's/A_AAC/A_AAX/' heavy.mkv > nosound.mkv
sed 's,V_MPEG4/ISO/AVC,V_MPEG4/ISO/AVX,' heavy.mkv > nopicture.mkv
export HOME=$T XDG_RUNTIME_DIR=$T/run PULSE_RUNTIME_PATH=$T/run/pulse PULSE_SERVER=unix:$T/run/sound ASAN_OPTIONS=detect_leaks=0
mkdir -m 700 run
r=0
play() { timeout 60 ./playtest "$@" 2>&1 | head -20; [ "${PIPESTATUS[0]}" = 0 ] || r=1; }
if command -v pulseaudio >/dev/null; then   # (its own, with a sound card that isn't one; PipeWire's can't be had apart)
	pulseaudio --daemonize=no --exit-idle-time=-1 -n --load=module-null-sink --load="module-native-protocol-unix socket=$T/run/sound auth-anonymous=1" > pulse.log 2>&1 &
	PA=$!
	for i in $(seq 50); do [ -S run/sound ] && break; sleep 0.1; done
	[ -S run/sound ] || { echo "PulseAudio didn't start:"; tail -3 pulse.log; exit 1; }
	play whole.mkv 5; play short.mkv 5; play bit.mkv 3.08; play late.mkv 4; play ding.wav 1
	play nosound.mkv 5; play nopicture.mkv 5
fi
export PULSE_SERVER=unix:$T/nowhere
play whole.mkv 5; play short.mkv 5; play nosound.mkv 5; play ding.wav 1; play whole.mkv seeks
says='Ação: “à” €5…'
for code in UTF-8 UTF-16 WINDOWS-1252; do
	printf '1\n00:00:00,500 --> 00:00:02,000\n%s\n\n' "$says" | iconv -f UTF-8 -t $code > whole.srt
	play whole.mkv says "$says"
done
exit $r
