#!/bin/bash
# apps/moviemaker's media backend (mmio.c, mmexport.c, mmaudio.c) checked by mmtest.c, built with the address and
# undefined-behaviour sanitizers: test files made with ffmpeg's command (each frame's number drawn into it as ten
# black-or-white blocks, a red and a blue patch below; sound with clicks and sines at known places), then read back
# frame by frame (in order, at random, backwards, past the ends; seeks counted), sample by sample (against the
# sines worked out exactly; the clicks where they belong), loudness drawn, every format this FFmpeg can write
# written and read back, and the sound played into a PulseAudio null sink. Then the same test against copies of
# mmio.c/mmexport.c broken on purpose, each of which must fail. One line per problem; nothing (exit 0) when all
# is well.
#   mmtest.sh [REPO]          everything
#   mmtest.sh perf [REPO]     speed figures (an optimised build, no sanitizers), printed
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
MODE=test
[ "$1" = perf ] && { MODE=perf; shift; }
[ -n "$1" ] && R=$1
W=${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}
D=$W/mmtest
LOG=$W/mmtest-logs
mkdir -p $D $LOG
LIBS="libavformat libavcodec libavutil libswscale libswresample libpulse-simple"
PC_C=$(pkg-config --cflags $LIBS)
PC_L=$(pkg-config --libs $LIBS)
status=0

# ---------- the test files (made once: kept while this script and ffmpeg are unchanged) ----------
STAMP="$(md5sum "$0" | cut -c1-32) $(ffmpeg -version | head -1)"
if [ "$(cat $D/.stamp 2>/dev/null)" != "$STAMP" ]; then
	rm -rf $D && mkdir -p $D
	ff() { ffmpeg -hide_banner -loglevel error -nostdin -y "$@" || echo "ffmpeg failed making ${@: -1}"; }
	BITS="255*mod(floor(N/pow(2,floor(X*10/W))),2)"
	PAT="format=gbrp,geq=r='if(lt(Y,H/2),$BITS,if(lt(X,W/2),255,0))':g='if(lt(Y,H/2),$BITS,0)':b='if(lt(Y,H/2),$BITS,if(lt(X,W/2),0,255))'"
	python3 -P - $D <<'E'
import math, struct, sys, wave
d = sys.argv[1]
def wav(name, rate, chans, samples):   # samples: per channel, -1..1
    with wave.open(f"{d}/{name}", "wb") as w:
        w.setnchannels(chans); w.setsampwidth(2); w.setframerate(rate)
        n = len(samples[0])
        w.writeframes(b"".join(struct.pack("<" + "h" * chans, *[max(-32768, min(32767, round(samples[c][i] * 32767))) for c in range(chans)]) for i in range(n)))
# clicks: one sample each, at these times, at 44.1 kHz mono and 48 kHz mono
for rate in (44100, 48000):
    s = [0.0] * (rate * 3)
    for t in (0.5, 1.234567, 2.5):
        s[round(t * rate)] = 0.9
    wav(f"imp{rate // 1000}.wav", rate, 1, [s])
wav("sine44.wav", 44100, 1, [[0.5 * math.sin(2 * math.pi * 441 * i / 44100) for i in range(44100 * 3)]])
wav("st48.wav", 48000, 2, [[0.5 * math.sin(2 * math.pi * 1000 * i / 48000) for i in range(48000 * 3)],
                           [0.3 * math.sin(2 * math.pi * 375 * i / 48000) for i in range(48000 * 3)]])
# a click track as long as the films (5 s, 48 kHz), for their sound
s = [0.0] * (48000 * 5)
for t in (0.5, 1.234567, 2.5, 4.0):
    s[round(t * 48000)] = 0.9
wav("imp48long.wav", 48000, 1, [s])
# stills: frame 5's pattern; one with EXIF saying it's turned (6: a quarter clockwise)
from PIL import Image
im = Image.new("RGB", (320, 240))
px = im.load()
for y in range(240):
    for x in range(320):
        if y < 120:
            v = 255 * ((5 >> (x * 10 // 320)) & 1); px[x, y] = (v, v, v)
        else:
            px[x, y] = (255, 0, 0) if x < 160 else (0, 0, 255)
im.save(f"{d}/still.jpg", quality=95)
im.save(f"{d}/still.bmp")
im.save(f"{d}/still.webp", lossless=True)
ex = Image.Exif(); ex[0x0112] = 6
im.save(f"{d}/exif6.jpg", quality=95, exif=ex)
a = Image.new("RGBA", (64, 48))
ap = a.load()
for y in range(48):
    for x in range(64):
        ap[x, y] = (255, 128, 40, x * 4)
a.save(f"{d}/alpha.png")
E
	ff -i $D/st48.wav $D/st48.flac
	ff -i $D/imp44.wav -c:a aac -b:a 192k $D/imp44.m4a
	ff -i $D/imp44.wav -c:a libmp3lame -b:a 192k $D/imp44.mp3
	# films: B-frames at 25 fps with sound; 30000/1001 in Matroska (milliseconds) and MP4; frames of changing
	# lengths; an MPEG-TS (its times start at 1.4 s); turned and flipped by display matrices
	ff -f lavfi -i color=black:s=320x240:r=25:d=5 -i $D/imp48long.wav -vf "$PAT" -c:v libx264 -preset fast -crf 18 \
	   -bf 3 -g 25 -pix_fmt yuv420p -c:a aac -b:a 192k -shortest $D/b25.mp4
	ff -f lavfi -i color=black:s=320x240:r=30000/1001:d=4 -vf "$PAT" -c:v libx264 -preset fast -crf 18 -bf 2 -g 30 \
	   -pix_fmt yuv420p $D/ntsc.mkv
	ff -i $D/ntsc.mkv -c copy $D/ntsc.mp4
	ff -f lavfi -i color=black:s=320x240:r=25:d=4 -vf "$PAT,settb=1/1000,setpts='(N+floor(N/2))*40'" -fps_mode passthrough \
	   -c:v libx264 -preset fast -crf 18 -bf 2 -g 20 -pix_fmt yuv420p $D/vfr.mkv
	ff -i $D/vfr.mkv -c copy $D/vfr.mp4
	ff -f lavfi -i color=black:s=320x240:r=25:d=5 -i $D/imp48long.wav -vf "$PAT" -c:v libx264 -preset fast -crf 18 \
	   -bf 3 -g 25 -pix_fmt yuv420p -c:a aac -b:a 192k -shortest -f mpegts $D/offset.ts
	ff -f lavfi -i color=black:s=320x240:r=25:d=5 -vf "$PAT" -c:v mpeg2video -q:v 2 -bf 2 -g 25 -f mpegts $D/mpeg2.ts
	ff -f lavfi -i color=black:s=320x240:r=25:d=2 -vf "$PAT,setsar=2/1" -c:v libx264 -preset fast -crf 18 \
	   -pix_fmt yuv420p $D/sar2.mp4
	for r in 90 180 270; do ff -display_rotation $r -i $D/b25.mp4 -c copy $D/rot$r.mp4; done
	ff -display_rotation 90 -display_hflip -i $D/b25.mp4 -c copy $D/rot90f.mp4
	for f in rot90 rot180 rot270 rot90f; do
		ff -i $D/$f.mp4 -frames:v 1 -pix_fmt bgra -f rawvideo $D/$f.raw
	done
	# 1080p30 for the speed figures: the number's blocks over testsrc2's moving detail
	ff -f lavfi -i testsrc2=s=1920x1080:r=30:d=10 -f lavfi -i color=black:s=192x54:r=30:d=10 -filter_complex \
	   "[1]format=gbrp,geq=r='$BITS':g='$BITS':b='$BITS',scale=1920:540:flags=neighbor[p];[0][p]overlay=0:0" \
	   -c:v libx264 -preset fast -crf 20 -bf 3 -g 60 -pix_fmt yuv420p $D/hd.mp4
	echo "$STAMP" > $D/.stamp
fi

# ---------- built and run ----------
build() {   # build OUT SRCDIR CFLAGS...
	local out=$1 src=$2; shift 2
	cc -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter "$@" -pthread -I"$src" -I"$R/common" $PC_C \
	   -o $out "$T/mmtest.c" "$src/mmexport.c" "$src/mmaudio.c" $PC_L -lm
}
SAN="-O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -fno-omit-frame-pointer"
export ASAN_OPTIONS=detect_leaks=1:abort_on_error=0:exitcode=99
export UBSAN_OPTIONS=print_stacktrace=1:halt_on_error=1
export LSAN_OPTIONS=suppressions=$T/lsan.supp:print_suppressions=0
export SVT_LOG=1   # (SVT-AV1's banner: errors only)

if [ $MODE = perf ]; then
	build $W/mmtest-perf $R/apps/moviemaker -O2 -DMM_PERF 2>$LOG/build-perf.log || { echo "mmtest didn't build (see $LOG/build-perf.log)"; exit 1; }
	$W/mmtest-perf $D perf
	exit $?
fi

# (PulseAudio with a null sink, if there's none running and it's here: the sound out tested against it; it's ours,
# and ended with this script)
PA=
trap '[ -n "$PA" ] && kill $PA 2>/dev/null' EXIT
if command -v pulseaudio >/dev/null && ! pactl info >/dev/null 2>&1; then
	pulseaudio --daemonize=no --exit-idle-time=-1 -n --load=module-null-sink --load=module-native-protocol-unix >/dev/null 2>&1 &
	PA=$!
	for i in 1 2 3 4 5 6 7 8 9 10; do pactl info >/dev/null 2>&1 && break; sleep 0.2; done
fi

build $W/mmtest-bin $R/apps/moviemaker $SAN 2>$LOG/build.log || { echo "mmtest didn't build (see $LOG/build.log)"; exit 1; }
[ -s $LOG/build.log ] && { echo "mmtest built with warnings:"; cat $LOG/build.log; status=1; }
$W/mmtest-bin $D all > $LOG/run.log 2> $LOG/run.err
rc=$?
cat $LOG/run.log
if [ $rc -ne 0 ] && [ ! -s $LOG/run.log ]; then echo "mmtest exited $rc (see $LOG/run.err)"; fi
[ $rc -ne 0 ] && status=1
# (the sanitizers' reports, and anything else of ours on stderr; FFmpeg's own chatter is at its quietest)
grep -q "Sanitizer\|runtime error" $LOG/run.err && { echo "sanitizer report (see $LOG/run.err):"; grep -m5 "ERROR\|runtime error\|SUMMARY" $LOG/run.err; status=1; }

# ---------- broken on purpose: each must be caught ----------
mutate() {   # mutate NAME FILE SECTION OLD NEW
	local name=$1 file=$2 section=$3 dir=$W/mmtest-mut/$1
	rm -rf $dir && mkdir -p $dir && cp $R/apps/moviemaker/*.c $R/apps/moviemaker/*.h $dir/
	python3 -P - "$dir/$file" "$4" "$5" <<'E' || { echo "mutation $name doesn't apply to $file"; status=1; return; }
import sys
p, old, new = sys.argv[1:4]
s = open(p).read()
if s.count(old) != 1:
    sys.exit(1)
open(p, "w").write(s.replace(old, new))
E
	build $dir/mmtest $dir -O1 2>$dir/build.log || { echo "mutation $name didn't build (see $dir/build.log)"; status=1; return; }
	if ($dir/mmtest $D $section >$dir/run.log 2>&1; exit $?) 2>/dev/null; then echo "mutation $name wasn't caught ($section)"; status=1; fi
}
mutate frame-late mmio.c frames "		if (c->pts <= t + m->eps)" "		if (c->pts + m->fdur <= t + m->eps)"
mutate frame-eps mmio.c frames "			m->eps = fmin(EPS, m->fdur / 8);" "			m->eps = -fmin(EPS, m->fdur / 8);"
mutate no-reuse mmio.c frames "	Cached *c = m->v_live ? lookup(m, t) : NULL;" "	m->v_live = 0; Cached *c = NULL;"
mutate turn mmio.c frames "	case 6: s0 = last_row, dx = -stride, dy = 1; break;" "	case 6: s0 = sw - 1, dx = stride, dy = -1; break;"
mutate no-premul mmio.c stills "			premultiply(dst + (size_t)y * stride, cw);" "			(void)0;"
mutate audio-gap mmio.c audio "	abuf_drop(m, s + n);" "	abuf_drop(m, s + n + (n > 1000));"
mutate audio-anchor mmio.c audio "				m->apos = av_rescale(i0 + m->a_skip, MM_RATE, f->sample_rate);" "				m->apos = av_rescale(i0 + m->a_skip, MM_RATE, f->sample_rate) + 1;"
mutate audio-grid mmio.c audio "				m->a_skip = (int)((step - i0 % step) % step);" "				m->a_skip = 0;"
mutate start-time mmio.c frames "		m->start = !isnan(as) && as < vs - 0.1 ? as : vs;" "		m->start = 0;"
mutate export-drop mmexport.c export "		done += e->chunk;" "		done += e->chunk + 1;"
mutate export-pts mmexport.c export "	e->vf->pts = e->vcount++;" "	e->vf->pts = e->vcount++ * 2;"
mutate peaks-bucket mmio.c peaks "		int64_t b = at * per_second / rate;" "		int64_t b = (at + rate / per_second) * per_second / rate;"
exit $status
