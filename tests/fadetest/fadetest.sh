#!/bin/bash
# How many frames a menu takes to fade in: about one every 15 ms, whatever else goes on. (Once, every copy the fade made
# woke the window manager to draw the next frame at once: thousands of them, and on some drivers the whole screen stood
# still.) fadetest.sh COUNT_FILE WIDTH HEIGHT: the window manager running, with count.so in it. Prints problems only.
set -u
F=$1 WIDTH=$2 HEIGHT=$3 MENUS=10   # (the screen's size: xdotool's getdisplaygeometry is the monitor's, which can be another)
fades() { od -An -tu4 "$F" 2>/dev/null | tr -d ' '; }
try() {   # try NAME COMMANDS: menus opened by them, and what they took
	local was=$(fades) n i; was=${was:-0}
	for i in $(seq $MENUS); do eval "$2"; sleep 0.45; xdotool key Escape Escape; sleep 0.15; done
	n=$(fades); n=$(((${n:-0} - was) / MENUS))
	[ $n -ge 2 ] || echo "$1: $n frames a menu: it doesn't fade in"
	[ $n -le 24 ] || echo "$1: $n frames a menu (about 13 is right)"
	[ -z "${VERBOSE:-}" ] || echo "$1: $n frames a menu" >&2
}
try "the taskbar's menu" "xdotool mousemove $((WIDTH * 6 / 10)) $((HEIGHT - 12)) click 3"
try "the Start menu" "xdotool mousemove 30 $((HEIGHT - 12)) click 1"
exit 0
