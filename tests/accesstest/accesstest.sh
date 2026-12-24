#!/bin/bash
# accesstest.sh AIDS PLAIN CONF: Shift held for more than eight seconds, and pressed five times: nothing comes of it as Deskpad is
# set at first; with the shortcut turned on, it's asked about, and only a yes turns the aid on. Prints problems only
is() { local g; for _ in $(seq 20); do g=$("$1"); [ "$g" = "$2" ] && return; sleep 0.1; done; echo "$3: $g, not $2"; }
hold() { xdotool keydown Shift_L; sleep 8.6; xdotool keyup Shift_L; sleep 0.3; }
five() { for _ in 1 2 3 4 5; do xdotool key Shift_L; sleep 0.05; done; sleep 0.3; }
asked() { for _ in $(seq 40); do [ -n "$(pgrep -f -- "$PLAIN/deskpad-control access-ask $1")" ] && { sleep 1; return; }; sleep 0.1; done; echo "Shift, for $1: nothing's asked"; }
A=$1 PLAIN=$2 CONF=$3
hold; is "$A" none "Shift held, the shortcut off"
five; is "$A" none "Shift five times, the shortcut off"
cp "$CONF" "$CONF.was"
printf '\n[accessibility]\nshortcuts = true\n' >> "$CONF"
"$PLAIN/deskpadctl" reload; sleep 1
hold; is "$A" none "Shift held, before it's answered"; asked slow
xdotool key Escape; sleep 0.5; is "$A" none "Shift held, answered no"
hold; asked slow; xdotool key Return; is "$A" slow "Shift held, answered yes"
hold; is "$A" none "Shift held again"
five; is "$A" none "Shift five times, before it's answered"; asked sticky
xdotool key Return; is "$A" sticky "Shift five times, answered yes"
mv "$CONF.was" "$CONF"; "$PLAIN/deskpadctl" reload; sleep 1
is "$A" none "the shortcut off again"
