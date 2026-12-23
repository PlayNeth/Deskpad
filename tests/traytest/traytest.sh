#!/bin/bash
# The update tray icon kept in step: a fake pacman database (in /var/lib/pacman, which the tray reads: so only on
# a machine that has no pacman, and where that folder can be made) and stand-in checkupdates / yay / pacman. Checks
# the first count, a transaction made elsewhere (db.lck gone), a check the window saved, and the window's "updated"
# notice. Needs the harness's session (its display, the programs on PATH). Prints problems only.
set -u
command -v pacman >/dev/null && { echo "a real pacman here: its database isn't touched"; exit 1; }
[ -e /var/lib/pacman ] && { echo "/var/lib/pacman is there already: it isn't touched"; exit 1; }
D=$(dirname "$(readlink -f "$0")")
T=${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}/traytest; rm -rf $T; mkdir -p $T/bin /var/lib/pacman/local || exit 1
cc -O1 -o $T/notify $D/notify.c $(pkg-config --cflags --libs x11) || { echo "notify.c didn't build"; rm -rf /var/lib/pacman; exit 1; }
for p in foo-1.0-1 bar-2.0-1 baz-3.0-1; do mkdir /var/lib/pacman/local/$p; done
printf '#!/bin/sh\nprintf "foo 1.0-1 -> 1.1-1\\nbar 2.0-1 -> 2.1-1\\n"\n' > $T/bin/checkupdates
printf '#!/bin/sh\nprintf "baz 3.0-1 -> 3.1-1\\n"\n' > $T/bin/yay
printf '#!/bin/sh\nexit 0\n' > $T/bin/pacman
chmod +x $T/bin/*
export XDG_CACHE_HOME=$T/cache XDG_CONFIG_HOME=$T/config LANG=C; mkdir -p $XDG_CONFIG_HOME/deskpad
printf '[programs]\ntray_mode=always\n' > $XDG_CONFIG_HOME/deskpad/programs.conf
DESKPAD_TRAY_NOW=1 PATH=$T/bin:$PATH deskpad-programs --tray > $T/out 2>&1 &
P=$!
name() { xdotool search --classname deskpad-updates getwindowname %@ 2>/dev/null | grep -v '^deskpad-updates$' | head -1; }
expect() { local want=$1 what=$2 got; for i in $(seq 1 20); do got=$(name); [ "$got" = "$want" ] && return; sleep 0.25; done; echo "FAIL $what: '$got', not '$want'"; }
expect "3 updates available" "first check"
# a transaction elsewhere: foo upgraded, then pacman's lock taken away
touch /var/lib/pacman/db.lck; mv /var/lib/pacman/local/foo-1.0-1 /var/lib/pacman/local/foo-1.1-1; touch /var/lib/pacman/local; rm /var/lib/pacman/db.lck
expect "2 updates available" "after a transaction"
# the window's check, saved where it keeps it: one update left
sleep 1.1; printf '%s\nbar 2.0-1 -> 2.1-1\n\n== aur ==\n' "$(date +%s)" > $XDG_CACHE_HOME/deskpad/updates-check.new; mv $XDG_CACHE_HOME/deskpad/updates-check.new $XDG_CACHE_HOME/deskpad/updates-check
expect "1 update available" "after the window's check"
# everything installed: the window's notice (code 1) alone, no lock seen
mv /var/lib/pacman/local/bar-2.0-1 /var/lib/pacman/local/bar-2.1-1
$T/notify 1 || echo "FAIL: no tray to tell"
expect "Your computer is up to date." "after everything was installed"
kill $P 2>/dev/null; wait $P 2>/dev/null
grep -i "error\|sanitizer" $T/out
rm -rf /var/lib/pacman
