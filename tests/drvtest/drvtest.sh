#!/bin/bash
# drvtest.sh SOURCE: the OpenGL driver's own options (3D Graphics > Advanced), with a driver and an EGL that are made up: how its
# answer is read, what games.conf gets, and what deskpad-run puts in a program's environment, all with sanitizers. Prints problems only
D=$(dirname "$(readlink -f "$0")")
R=$(readlink -f "${1:-$D/../..}")
T=$(mktemp -d)
trap 'rm -rf "$T"' EXIT
mkdir -p "$T/lib" "$T/config/deskpad"
CC="gcc -std=c11 -D_DEFAULT_SOURCE -O1 -g -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation -I$R/common"
SAN="-fsanitize=address,undefined -fno-omit-frame-pointer"
C="$R/common/games.c $R/common/drvopts.c $R/common/xml.c $R/common/config.c"
$CC $SAN "$D/drvtest.c" $C -o "$T/drvtest" 2>&1 | grep -E 'error|warning'
$CC $SAN "$R/daemons/games/run.c" "$R/daemons/games/driverask.c" $C -o "$T/deskpad-run" -ldl 2>&1 | grep -E 'error|warning'
$CC -shared -fPIC "$D/fakeegl.c" -o "$T/lib/libEGL.so.1" 2>&1 | grep -E 'error|warning'
[ -x "$T/drvtest" ] && [ -x "$T/deskpad-run" ] && [ -e "$T/lib/libEGL.so.1" ] || { echo "something didn't build"; exit 1; }
export HOME=$T XDG_CONFIG_HOME=$T/config FAKE_XML=$D/radeonsi.xml
unset DISPLAY WAYLAND_DISPLAY LD_PRELOAD SteamAppId SteamGameId STEAM_COMPAT_APP_ID
bad=0
"$T/drvtest" "$D/radeonsi.xml" 2>&1 || bad=1

run() { LD_LIBRARY_PATH=$T/lib FAKE_EGL=$how "$T/deskpad-run" "$@" 2> "$T/err"; }
is() {   # is WHAT WANTED GOT
	[ "$2" = "$3" ] || { echo "$1:"; diff <(echo "$2") <(echo "$3"); bad=1; }
}
conf() { printf '%s\n' "$@" > "$T/config/deskpad/games.conf"; }

# ---------- what a program gets ----------
how=
conf '[global]' 'driver.mesa_glthread_driver = false' 'driver.LD_PRELOAD = /tmp/evil.so' 'driver.PATH = /tmp' 'driver.PATH=/x y = 1' \
	'driver.gone_since = true' 'driver.vblank_mode = 0' 'driver.radeonsi_halt_shaders = true' 'driver.force_glsl_version = 5000' \
	'driver.three_ways = first' 'driver.lower_depth_range_rate = 0.25' \
	'[game1]' 'name = One' 'match = one.exe' 'freesync = on' 'driver.force_gl_vendor = A "maker", \\ 100%' 'driver.radeonsi_zerovram = 1' \
	'[game2]' 'name = Two' 'match = two.exe' 'freesync = off'
is "the global settings" '# global settings
mesa_glthread_driver=false
lower_depth_range_rate=0.25' "$(run --print-env)"
for o in LD_PRELOAD PATH gone_since force_glsl_version three_ways; do
	grep -q "^deskpad-run: $o: " "$T/err" || { echo "nothing's said of $o, which isn't used"; bad=1; }
done
is "a game's (its own, not the global ones)" '# One
force_gl_vendor=A "maker", \ 100%
adaptive_sync=true' "$(run --print-env -- one.exe)"
is "one with none" '# Two
adaptive_sync=false' "$(run --print-env -- two.exe)"
is "nothing of the driver's said for it" "" "$(cat "$T/err")"
is "in the program itself" 'A "maker", \ 100% true /bin:/usr/bin' "$(PATH=/bin:/usr/bin run --profile One sh -c 'echo "$force_gl_vendor $adaptive_sync $PATH"')"

# ---------- drivers that don't answer ----------
none='# global settings'
for how in crash nodisplay noinit nvidia; do
	is "with $how" "$none" "$(run --print-env)"
	grep -q "didn't say what options" "$T/err" || { echo "with $how: it isn't said"; bad=1; }
done
how=crash; is "a crash" "" "$(run --driver-options)"
how=nodisplay; is "no display" "deskpad-driver: no-display " "$(run --driver-options)"
how=nvidia; is "somebody else's EGL" "deskpad-driver: not-mesa Some Maker" "$(run --driver-options)"
how=; is "the driver's answer, and nothing else it prints" "deskpad-driver: ok radeonsi
$(cat "$D/radeonsi.xml")" "$(run --driver-options)"
s=$(date +%s%N); how=hang; is "one that hangs" "$none" "$(run --print-env)"; s=$((($(date +%s%N) - s) / 1000000))
[ $s -ge 4500 ] && [ $s -le 6500 ] || { echo "one that hangs: $s ms"; bad=1; }
is "the program starts all the same" started "$(run echo started)"
sleep 1.5; for p in /proc/[0-9]*; do   # (none of them left)
	[ "$(readlink "$p/exe" 2>/dev/null)" = "$T/deskpad-run" ] && { echo "a deskpad-run that asked is still there"; bad=1; }
done
how=; head -c 3000000 /dev/zero | tr '\0' x > "$T/huge"
{ echo '<driinfo><section>'; cat "$T/huge"; echo '</section></driinfo>'; } > "$T/huge.xml"
is "an answer that's too long" "$none" "$(FAKE_XML=$T/huge.xml run --print-env)"
head -c 2000 "$D/radeonsi.xml" > "$T/cut.xml"
is "an answer cut short" "$none" "$(FAKE_XML=$T/cut.xml run --print-env)"
[ $bad = 0 ]
