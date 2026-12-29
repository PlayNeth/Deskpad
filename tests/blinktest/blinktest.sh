#!/bin/bash
# Where a menu was, what's under it comes back at once: the X server filling the place with the windows' gray first,
# until the program under it has drawn, is seen as a blink. blinktest.sh LOOK WIDTH HEIGHT (look.c, built; the screen's size): the window manager and
# the desktop running, with hold.so in them. Prints problems only.
set -u
LOOK=$1 SW=$2 SH=$3
gone() {   # gone NAME X Y W H KEYS: the menu that's open there taken away by the keys, and the place looked at meanwhile
	local most first last p
	"$LOOK" $2 $3 $4 $5 1.2 > "$WORK/blinktest/seen" & p=$!
	sleep 0.3; xdotool key $6; wait $p
	read -r most first last < "$WORK/blinktest/seen" || { echo "$1: the screen couldn't be read"; return; }
	[ -z "${VERBOSE:-}" ] || echo "$1: $most gray at the most, $first before, $last after" >&2
	[ $most -le $(((first > last ? first : last) + 8)) ] || echo "$1: a blink ($most gray pixels; $first before, $last after)"
}
X=$((SW / 2)) Y=$((SH / 3))
menu() { xdotool mousemove $X $Y; sleep 0.2; xdotool click 3; sleep 0.6; xdotool key Down; sleep 0.4; }
# (its first row, lit: none of it's gray but the edges. The lit row goes on into the submenu)
menu; gone "the desktop's menu" $((X + 5)) $((Y + 5)) 12 12 Escape
xdotool key Escape; sleep 0.3; menu; xdotool key Right; sleep 0.8
gone "its submenu" $((X + 5)) $((Y + 9)) 300 4 Left
xdotool key Escape Escape; sleep 0.4
start() { xdotool mousemove 30 $((SH - 12)) click 1; sleep 1; }
start; gone "the Start menu" 8 $((SH - 230)) 8 180 Escape
xdotool key Escape; sleep 0.3
deskpad-notepad > /dev/null 2>&1 & N=$!
for i in $(seq 30); do sleep 0.2; WID=$(xdotool search --onlyvisible --pid $N 2>/dev/null | tail -1); [ -n "$WID" ] && break; done
if [ -n "$WID" ]; then
	sleep 0.5; xdotool windowmove $WID 0 40 windowsize $WID $((SW - 40)) $((SH - 90)); sleep 0.8
	start; gone "the Start menu, over Notepad" 8 $((SH - 230)) 8 150 Escape
	xdotool key Escape; sleep 0.3; xdotool mousemove $X $Y click 3; sleep 0.8
	gone "Notepad's menu" $((X + 1)) $((Y + 6)) 100 60 Escape
else
	echo "Notepad didn't open"
fi
kill $N
# (the lock screen's dialog: nothing comes over it, not even the lock screen itself, which goes over everything else)
deskpad-lock > /dev/null 2>&1 & L=$!
sleep 2; xdotool mousemove 5 5 key space; sleep 1.2
WID=$(xdotool search --onlyvisible --classname deskpad-lock 2>/dev/null | while read -r w; do
	eval "$(xdotool getwindowgeometry --shell "$w")"; [ "$WIDTH" -lt $((SW / 2)) ] && echo "$w"; done | tail -1)
if [ -n "$WID" ]; then
	n=$("$(dirname "$LOOK")/covered" "$WID" 4)
	[ "$n" = 0 ] || echo "the lock screen's dialog: covered $n times in 4 seconds, a blink each"
else
	echo "the lock screen's dialog didn't open"
fi
kill $L
# (the keys typed in the menus: opened.so is preloaded too)
[ ! -s "$WORK/blinktest/opened" ] || sort -u "$WORK/blinktest/opened"
exit 0
