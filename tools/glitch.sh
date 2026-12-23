#!/bin/bash
# glitch.sh: what the screen shows while Deskpad's programs are used, which the sanitizers, the stress test and the
# interface check (DESKPAD_UI_CHECK) don't look at. Each program is opened on an Xvfb of this run's own, with a
# throwaway home, and measured with xglitch (make xglitch). What's out of the ordinary is listed at the end.
#
#   --only LIST    the passes to make, of: blank,start,keys,fit,slow (all but slow when not given)
#                    blank  resized and paged through: blank frames (blinks), CPU spent doing nothing, pixmaps,
#                           descriptors and memory that grow
#                    start  how long until the window, and until it shows what it goes on showing
#                    keys   how long a key takes to show, and the longest the program goes without answering
#                    fit    windows larger than the screen, or lying across two monitors
#                    slow   as start and keys, with every outside command made to take five seconds first: a
#                           program that waits for one shows it
#   --size WxH     the screen (1024x768)
#   --monitors 2   the screen as two monitors side by side (for fit)
#   --lang LOCALE  the language (C.UTF-8)
#   --out DIR      where the measurements go (glitch-out/<date-time>)
#
# Needs Xvfb, xdotool and xrandr. Built first: make all xglitch. Arch: xorg-server-xvfb xdotool xorg-xrandr libxres.
here=$(cd "$(dirname "$0")/.." && pwd)
only=blank,start,keys,fit size=1024x768 monitors=1 lang=C.UTF-8 out=
die() { echo "glitch: $*" >&2; exit 2; }
while [ $# -gt 0 ]; do
	case $1 in
	--only) only=$2; shift ;;
	--size) size=$2; shift ;;
	--monitors) monitors=$2; shift ;;
	--lang) lang=$2; shift ;;
	--out) out=$2; shift ;;
	--help | -h) sed -n '2,19p' "$0" | sed 's/^# \{0,1\}//'; exit 0 ;;
	*) die "unknown option: $1 (see --help)" ;;
	esac
	shift
done
cd "$here" || die "can't go to $here"
[ -x ./deskpad ] && [ -x ./xglitch ] || die "build first: make all xglitch"
for tool in Xvfb xdotool xrandr; do command -v $tool >/dev/null || die "$tool isn't installed"; done
case $size in *x*) ;; *) die "--size WxH" ;; esac
sw=${size%x*} sh=${size#*x}
out=${out:-glitch-out/$(date +%Y%m%d-%H%M%S)}
mkdir -p "$out" || die "can't make $out"
out=$(cd "$out" && pwd)

# ---- a screen and a home of this run's own ----
n=80
while [ -e /tmp/.X11-unix/X$n ] || [ -e /tmp/.X$n-lock ]; do n=$((n + 1)); done
home=$(mktemp -d) || die "no temporary folder"
mkdir -p "$home/run" "$home/slow" && chmod 700 "$home/run"
export DISPLAY=:$n HOME=$home XDG_RUNTIME_DIR=$home/run XDG_CONFIG_HOME=$home/.config XDG_DATA_HOME=$home/.local/share \
       XDG_CACHE_HOME=$home/.cache LANG=$lang PATH=$here:$PATH DESKPAD_HELPDIR=$here/help DESKPAD_CAMERA_FAKE=1
unset XAUTHORITY WAYLAND_DISPLAY DBUS_SESSION_BUS_ADDRESS
Xvfb :$n -screen 0 "${size}x24" -nolisten tcp > "$out/xvfb.log" 2>&1 &
xvfb=$!
finish() {
	pkill -P $$ 2>/dev/null
	kill "$wm" "$xvfb" 2>/dev/null
	rm -rf "$home"
}
trap finish EXIT
trap 'exit 130' INT TERM
for i in $(seq 1 50); do xdpyinfo >/dev/null 2>&1 && break; sleep 0.1; done
xdpyinfo >/dev/null 2>&1 || die "Xvfb didn't start (see $out/xvfb.log)"
split=
if [ "$monitors" = 2 ]; then
	split=$((sw / 2))
	xrandr --setmonitor left "$split/270x$sh/200+0+0" screen >/dev/null 2>&1
	xrandr --setmonitor right "$((sw - split))/270x$sh/200+$split+0" none >/dev/null 2>&1
fi
./deskpad > "$out/deskpad.log" 2>&1 &
wm=$!
sleep 2.5
kill -0 $wm 2>/dev/null || die "Deskpad didn't start (see $out/deskpad.log)"

# every outside command there is, slowed: a copy of its name that waits five seconds, then runs it
slow_path() {
	local dir c real
	for dir in /usr/bin /usr/sbin /bin; do
		for real in "$dir"/*; do
			c=${real##*/}
			case $c in deskpad* | sh | bash | dash | sleep | env | Xvfb | xdotool | xrandr | xdpyinfo) continue ;; esac
			[ -x "$real" ] && [ ! -e "$home/slow/$c" ] && printf '#!/bin/sh\nsleep 5\nexec %s "$@"\n' "$real" > "$home/slow/$c"
		done
	done
	chmod +x "$home"/slow/* 2>/dev/null
}

pages="graphics admin datetime display folders controllers keyboard mouse power regional sounds system taskbar users"
programs="explorer taskmgr media calc screenshot notepad paint archive disks security defrag firewall cleanup devices
services events sysinfo charmap notes clock magnifier osk volume screenrec cmd fonts help camera write sheet show
programs folio welcome control"
ticks() { awk '{print $14+$15}' /proc/$1/stat 2>/dev/null; }
window_of() {   # the program's window, waited for up to $2 tenths of a second
	local w= i
	for i in $(seq 1 "$2"); do
		w=$(xdotool search --onlyvisible --pid "$1" 2>/dev/null | tail -1)
		[ -n "$w" ] && break
		sleep 0.1
	done
	echo "$w"
}
each() {   # each NAME CMD...: the passes asked for, a line in the pass's file
	local name=$1 pid w; shift
	if [[ ,$only, == *,start,* ]]; then
		echo "$name: $(./xglitch first 3 "$@" 2>/dev/null)" >> "$out/start.txt"; sleep 0.4
	fi
	[[ ,$only, == *,blank,* || ,$only, == *,keys,* || ,$only, == *,fit,* ]] || return
	"$@" >/dev/null 2>&1 & pid=$!
	w=$(window_of $pid 30)
	if [ -z "$w" ]; then kill $pid 2>/dev/null; return; fi   # (hands over to another program, or shows no window)
	sleep 1
	if [[ ,$only, == *,fit,* ]]; then
		eval "$(xdotool getwindowgeometry --shell "$w")"
		local bad=
		{ [ $((X + WIDTH)) -gt "$sw" ] || [ $((Y + HEIGHT)) -gt "$sh" ] || [ "$X" -lt 0 ] || [ "$Y" -lt 0 ]; } &&
			bad=" larger than the screen or off it: ${WIDTH}x$HEIGHT at $X,$Y;"
		[ -n "$split" ] && [ "$X" -lt "$split" ] && [ $((X + WIDTH)) -gt "$split" ] && bad="$bad across both monitors;"
		echo "$name:${bad:- fits}" >> "$out/fit.txt"
	fi
	if [[ ,$only, == *,blank,* ]]; then
		xdotool windowmove "$w" 60 40 2>/dev/null; sleep 0.3
		eval "$(xdotool getwindowgeometry --shell "$w")"
		local a b f0 f1 i
		a=$(ticks $pid); sleep 4; b=$(ticks $pid)
		f0=$(ls /proc/$pid/fd 2>/dev/null | wc -l)
		./xglitch blank "$w" 4 > "$out/.r" &
		for i in $(seq 1 40); do xdotool windowsize "$w" $((WIDTH + i % 8 * 12)) $((HEIGHT + i % 6 * 10)) 2>/dev/null; done
		wait $!
		f1=$(ls /proc/$pid/fd 2>/dev/null | wc -l)
		echo "$name: idle $((b - a)) ticks in 4 s; descriptors $f0 -> $f1; $(cat "$out/.r")" >> "$out/blank.txt"
	fi
	if [[ ,$only, == *,keys,* ]]; then
		xdotool windowactivate "$w" 2>/dev/null; sleep 0.4
		./xglitch ping "$w" 9 > "$out/.p" &
		for i in 1 2 3 4 5 6; do xdotool key --window "$w" ctrl+Tab 2>/dev/null; sleep 0.2; done
		echo "$name: $(./xglitch respond "$w" 8 Down Next Tab a 2>/dev/null); $(wait $!; cat "$out/.p")" >> "$out/keys.txt"
	fi
	kill $pid 2>/dev/null; sleep 0.3; kill -9 $pid 2>/dev/null
}
slowly() {   # slowly NAME CMD...: with the slowed commands first in its PATH
	local name=$1 pid w t0 t1; shift
	t0=$(date +%s%N)
	PATH=$home/slow:$PATH "$@" >/dev/null 2>&1 & pid=$!
	w=$(window_of $pid 150)
	t1=$(date +%s%N)
	if [ -z "$w" ]; then
		echo "$name: no window in 15 s" >> "$out/slow.txt"
	else
		./xglitch ping "$w" 8 > "$out/.p" &
		sleep 1.5
		for i in 1 2 3 4 5 6 7 8; do xdotool key --window "$w" ctrl+Tab 2>/dev/null; sleep 0.5; done
		wait $!
		echo "$name: window after $(((t1 - t0) / 1000000)) ms; $(cat "$out/.p")" >> "$out/slow.txt"
	fi
	kill $pid 2>/dev/null; sleep 0.3; kill -9 $pid 2>/dev/null
	pkill -f "^sleep 5$" 2>/dev/null
}
for a in $pages; do each "control $a" ./deskpad-control "$a"; done
for p in $programs; do [ -x ./deskpad-$p ] && each "$p" ./deskpad-$p; done
if [[ ,$only, == *,slow,* ]]; then
	slow_path
	for a in $pages; do slowly "control $a" ./deskpad-control "$a"; done
	for p in $programs; do [ -x ./deskpad-$p ] && slowly "$p" ./deskpad-$p; done
fi
rm -f "$out/.r" "$out/.p"

# ---- what's out of the ordinary ----
{
	echo "Deskpad glitch run: $size, $monitors monitor(s), $lang; passes: $only"
	echo
	[ -f "$out/blank.txt" ] && awk -F': ' '
		{ n = $1; blank = 0; if (match($0, /blank [0-9]+ times/)) blank = substr($0, RSTART + 6) + 0
		  match($0, /idle [0-9]+/); idle = substr($0, RSTART + 5) + 0
		  match($0, /descriptors [0-9]+ -> [0-9]+/); split(substr($0, RSTART + 12), d, " -> ")
		  match($0, /pixmaps -?[0-9]+ -> -?[0-9]+/); split(substr($0, RSTART + 8), p, " -> ")
		  if (blank) print "blank:  " n ": blank " blank " times while resized"
		  if (idle > 5) print "idle:   " n ": " idle " ticks of CPU in 4 s of doing nothing"
		  if (d[2] + 0 > d[1] + 0) print "leak:   " n ": descriptors " d[1] " -> " d[2] + 0
		  if (p[2] + 0 > p[1] + 0) print "leak:   " n ": pixmaps " p[1] " -> " p[2] + 0 }' "$out/blank.txt"
	[ -f "$out/start.txt" ] && awk -F': ' '
		{ if (match($0, /window after [0-9]+/) && substr($0, RSTART + 13) + 0 > 500) print "start:  " $0
		  else if (match($0, /picture [0-9]+ ms later/) && substr($0, RSTART + 8) + 0 > 300) print "start:  " $0 }' "$out/start.txt"
	[ -f "$out/keys.txt" ] && awk '
		{ slow = 0; if (match($0, /slowest [0-9]+/) && substr($0, RSTART + 8) + 0 > 150) slow = 1
		  if (match($0, /first change within [0-9]+/) && substr($0, RSTART + 20) + 0 > 30 && !/changed nothing\): first change within [2-9][0-9][0-9]/) slow = 1
		  if (slow) print "keys:   " $0 }' "$out/keys.txt"
	[ -f "$out/fit.txt" ] && grep -v ": fits$" "$out/fit.txt" | sed 's/^/fit:    /'
	[ -f "$out/slow.txt" ] && awk '
		{ bad = /no window/; if (match($0, /window after [0-9]+/) && substr($0, RSTART + 13) + 0 > 1500) bad = 1
		  if (match($0, /slowest [0-9]+/) && substr($0, RSTART + 8) + 0 > 500) bad = 1
		  if (bad) print "slow:   " $0 }' "$out/slow.txt"
	echo
	echo "(Camera's test picture and Magnifier draw all the time: their idle CPU is expected. A program whose"
	echo "window shows a clock or a meter changes without a key: its \"first change\" can be that.)"
} > "$out/summary.txt"
cat "$out/summary.txt"
echo "The measurements: $out"
