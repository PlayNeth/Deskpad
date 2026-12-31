#!/bin/bash
# run.sh [all | STEP...]: Deskpad's tests (README.md beside this says what each checks and what it needs).
# The source is copied to a work folder and built there, several ways; the programs are then run in a throwaway
# session (an X server, a home folder and D-Bus addresses of its own). One line per step is printed and kept in
# the work folder's summary.txt: "name: exit (N problems)", or "name: skipped: needs X". Exit 1 when any step
# had problems, 0 otherwise (skipped steps aren't problems).
#   run.sh                  everything (the work folder is emptied first)
#   run.sh STEP...          those steps alone (the builds already in the work folder are brought up to date)
#   run.sh -l               the steps' names
# In the environment:
#   DESKPAD_TESTS_WORK      the work folder (${TMPDIR:-/tmp}/deskpad-tests-$USER)
#   COMPILERS               the compilers of the "compilers" step ("gcc clang gcc-14")
#   JOBS                    make's -j (nproc)
#   XSERVER                 the X server (Xvfb)
#   SOAK_ARGS               soaktest's own options, its findings shown as they come (make soak: "--minutes 60")
#   BUS=1                   the sweeps with the private D-Bus buses and the fake services on them (harness/bus)
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$T")
STEPS="compilers asan plain sweep100 sweep150 wallcheck wallpreview pocheck helpcheck iconcheck installcheck filetest sheettest writetest roundtrip syntest proof comptest oratest psdtest fxtest mmfxtest overtest mtptest traytest fadetest blinktest shadowtest opentest idletest soaktest mousetest awaketest slidetest desktest montest fulltest flashtest voltest systest nettest fonttest arctest qttest polkittest greettest exptest calctest imtest pastetest emojitest cleantest ntfstest disktest pkgtest accesstest cliptest texttest warptest pivottest mmkeys paintkeys projtest mmtest playtest fwtest firewalltest drvtest gametest padstest badfiles libtest barcheck"
case ${1:-all} in
-l) echo $STEPS | tr ' ' '\n'; exit 0;;
-*) sed -n '2,/^T=/p' "$0" | grep '^#' | sed 's/^# \{0,1\}//'; exit 0;;
all) WANT=$STEPS; FRESH=1;;
*) WANT=$*; FRESH=0;;
esac
for s in $WANT; do
	case " $STEPS " in *" $s "*) ;; *) echo "run.sh: no step called $s (run.sh -l lists them)"; exit 2;; esac
done
case $R$TMPDIR$DESKPAD_TESTS_WORK in *[[:space:]]*) echo "run.sh: a space in the source's or the work folder's path isn't provided for"; exit 2;; esac
git -C "$R" rev-parse --git-dir >/dev/null 2>&1 || { echo "run.sh: $R isn't a git checkout (the builds copy what git lists)"; exit 2; }

# ---------- the work folder ----------
export WORK=$(realpath -m "${DESKPAD_TESTS_WORK:-${TMPDIR:-/tmp}/deskpad-tests-${USER:-$(id -un)}}")
# (it's emptied: only ever one this script made, and never one inside the source)
case $WORK/ in "$R"/*) echo "run.sh: the work folder $WORK is inside the source"; exit 2;; esac
if [ -e "$WORK" ] && [ ! -e "$WORK/.deskpad-tests" ] && [ -n "$(ls -A "$WORK" 2>/dev/null)" ]; then
	echo "run.sh: $WORK isn't one of mine (no .deskpad-tests in it)"; exit 2
fi
[ $FRESH = 1 ] && [ -e "$WORK/.deskpad-tests" ] && rm -rf "$WORK"
mkdir -p "$WORK/log" "$WORK/run" && touch "$WORK/.deskpad-tests" || exit 2
LOG=$WORK/log
SUM=$WORK/summary.txt; : > "$SUM"
J=${JOBS:-$(nproc)}
XSERVER=${XSERVER:-Xvfb}
MARK=$$-$RANDOM   # (in the environment of everything the sessions start: what's left of them is found by it)
FAILED=0 SKIPPED=0
START=$(date +%s)
# (Python's own packages in the user's home are still found from the throwaway one; the real display is left alone)
export PYTHONUSERBASE=${PYTHONUSERBASE:-$(python3 -m site --user-base 2>/dev/null)}
unset DISPLAY WAYLAND_DISPLAY

line() { echo "$*" | tee -a "$SUM"; }
bad() { FAILED=$((FAILED + 1)); }
skip() { line "$1: skipped: needs $2"; SKIPPED=$((SKIPPED + 1)); }
missing() {   # missing PROGRAM...: the first that isn't installed, printed (false when all are)
	local c
	for c; do command -v "$c" >/dev/null 2>&1 || { echo "$c"; return 0; }; done
	return 1
}
pymissing() {   # pymissing MODULE...: the same for Python's modules
	local m
	for m; do python3 -P -c "import $m" >/dev/null 2>&1 || { echo "python's $m"; return 0; }; done
	return 1
}
pcmissing() {   # pcmissing PACKAGE...: and for libraries, by pkg-config
	local p
	for p; do pkg-config --exists "$p" 2>/dev/null || { echo "$p (pkg-config doesn't find it)"; return 0; }; done
	return 1
}
has_locale() { locale -a 2>/dev/null | grep -qix 'pt_BR\.utf-\?8'; }
simple() {   # simple NAME UNIT COMMAND...: run, its output kept in the log folder; any line of it is a problem
	local name=$1 unit=$2 f rc n
	f=$LOG/$(echo "$1" | tr ' ' '-').txt; shift 2
	"$@" > "$f" 2>&1; rc=$?
	n=$(wc -l < "$f")
	line "$name: $rc ($n $unit)"
	[ $rc = 0 ] && [ "$n" = 0 ] || bad
}

# ---------- the builds: copies of the source (what git lists, and what's new and not ignored), built in the work folder ----------
copy_tree() {   # copy_tree DIR
	local f
	mkdir -p "$1" || return 1
	(cd "$R" && git ls-files -co --exclude-standard | grep -v '\.whl$' | grep -v '^tests/' | tar -cf - -T -) | tar -xf - -C "$1" || return 1
	# (a source that's gone from the tree, or been moved, since the folder was last used: make would build it too)
	(cd "$1" && find . -name '*.[ch]' -type f) | while IFS= read -r f; do
		[ -e "$R/$f" ] || rm -f -- "$1/$f"
	done
}
build() {   # build DIR MAKE'S ARGUMENTS...: its log is DIR/build.log, ending in "exit N"
	local d=$1 rc; shift
	copy_tree "$d" || return 2
	(cd "$d" && make -j$J "$@" > build.log 2>&1; rc=$?; echo "exit $rc" >> build.log; exit $rc)
}
ASAN_RC= PLAIN_RC= FIX_RC=
need_asan() {   # the sanitized build, $WORK/asan (once a run)
	if [ -z "$ASAN_RC" ]; then
		build "$WORK/asan" CFLAGS="-O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer" LDFLAGS="-fsanitize=address,undefined"; ASAN_RC=$?
		line "asan build: $ASAN_RC"; [ $ASAN_RC = 0 ] || bad
	fi
	return $ASAN_RC
}
need_plain() {   # a plain "make", $WORK/plain: the programs the tests run that needn't be sanitized, and "make install"
	if [ -z "$PLAIN_RC" ]; then
		build "$WORK/plain"; PLAIN_RC=$?
		line "plain build: $PLAIN_RC"; [ $PLAIN_RC = 0 ] || bad
	fi
	return $PLAIN_RC
}
compilers() {
	# (as makepkg has them on Arch, LTO and all: some warnings come only when it's linked)
	local F="-O2 -Wp,-D_FORTIFY_SOURCE=3 -Wformat -Werror=format-security"
	local G="$F -march=x86-64 -mtune=generic -fno-plt -fexceptions -fstack-clash-protection -fcf-protection -fno-omit-frame-pointer -g -flto=auto"
	local cc n C L w e rc
	for cc in ${COMPILERS:-gcc clang gcc-14}; do
		n=$(basename "$cc")
		command -v "$cc" >/dev/null 2>&1 || { skip "$n" "$n (not installed)"; continue; }
		C=$G; L="-Wl,-O1 -Wl,--as-needed -Wl,-z,relro -Wl,-z,now -flto=auto"
		case $n in *clang*) C=$F; L=;; esac
		build "$WORK/cc/$n" CC="$cc" CFLAGS="$C" LDFLAGS="$L"; rc=$?
		w=$(grep -c 'warning:' "$WORK/cc/$n/build.log"); e=$(grep -c ' error' "$WORK/cc/$n/build.log")
		line "$n: $w warnings, $e errors, exit $rc"
		[ $rc = 0 ] && [ "$w" = 0 ] && [ "$e" = 0 ] || bad
	done
}

# ---------- what the sessions need: made in the work folder, not kept in git ----------
mkhome() {   # mkhome TEMPLATE DIR: a home folder from one of harness/'s (@HOME@ and @SRC@ in its files filled in)
	rm -rf "$2"; mkdir -p "$2" && cp -a "$1/." "$2/" || return 1
	(cd "$2" && mkdir -p Desktop Documents Downloads Music Pictures Public Templates Videos .config .cache run && chmod 700 run)
	grep -rlI '@HOME@\|@SRC@' "$2" | while read -r f; do sed -i "s|@HOME@|$2|g; s|@SRC@|$R|g" "$f"; done
}
HOME_RC=
need_home() {
	if [ -z "$HOME_RC" ]; then mkhome "$T/harness/home" "$WORK/home"; HOME_RC=$?; fi
	return $HOME_RC
}
need_fix() {   # the translations as installed, an installed tree (its share/ is the sessions' XDG data), a sysfs with a
	           # graphics card for Display's page, the window manager's stand-in helpers, and the bar check's documents
	[ -n "$FIX_RC" ] && return $FIX_RC
	FIX_RC=1
	need_plain && need_home || return 1
	local l p=$WORK/xs/sys/devices/pci0000:00/0000:03:00.0
	for l in $(sed -n 's/^LANGS = //p' "$WORK/plain/Makefile"); do
		mkdir -p "$WORK/loc/$l/LC_MESSAGES" && cp "$WORK/plain/po/$l.mo" "$WORK/loc/$l/LC_MESSAGES/deskpad.mo" || return 1
	done
	rm -rf "$WORK/inst"
	(cd "$WORK/plain" && make -s install DESTDIR="$WORK/inst" PREFIX=/usr SYSCONFDIR=/etc) > "$LOG/install.log" 2>&1 || return 1
	rm -rf "$WORK/xs"; mkdir -p "$WORK/xs/xorg.conf.d" "$WORK/xs/sys/bus/pci/drivers/amdgpu" "$WORK/xs/sys/class/drm" "$p/drm/card1"
	ln -s ../../devices/pci0000:00/0000:03:00.0/drm/card1 "$WORK/xs/sys/class/drm/card1"
	ln -s ../../../bus/pci/drivers/amdgpu "$p/driver"; ln -s ../.. "$p/drm/card1/device"
	# (stand-ins for the programs the window manager starts by itself: see sess_start)
	rm -rf "$WORK/alone"; mkdir -p "$WORK/alone"
	for l in "$WORK"/plain/deskpad-*; do
		[ -x "$l" ] && printf '#!/bin/sh\nexit 0\n' > "$WORK/alone/$(basename "$l")" && chmod +x "$WORK/alone/$(basename "$l")"
	done
	if [ ! -f "$WORK/barfiles/n.png" ]; then
		python3 "$T/barcheck/mkfiles.py" "$WORK/barfiles" && cp "$T/barcheck/long.pdf" "$T/barcheck/s.pptx" "$T/barcheck/pic.pptx" "$WORK/barfiles/" || return 1
	fi
	FIX_RC=0
}

# ---------- the throwaway session ----------
XPID= WMPID=
sess() {   # sess COMMAND...: run in the session (harness/env.sh)
	( . "$T/harness/env.sh"; export DESKPAD_TESTS_MARK=$MARK; "$@" )
}
sess_start() {   # sess_start WxH BUILD LOG HELPERS [VAR=VALUE...]: an X server of our own (its number is whichever is
	             # free) and BUILD's window manager on it. HELPERS goes first in its PATH: BUILD itself, for the
	             # programs it starts by itself (the desktop's icons, the tray's) to be that build's; or $WORK/alone,
	             # where each is a stand-in that does nothing (never the ones installed on the machine)
	local size=$1 b=$2 log=$3 helpers=$4 i; shift 4
	rm -f "$WORK/run/display"
	$XSERVER -displayfd 3 -screen 0 ${size}x24 -nolisten tcp -noreset 3> "$WORK/run/display" > "$LOG/xserver.log" 2>&1 &
	XPID=$!
	for i in $(seq 100); do [ -s "$WORK/run/display" ] && break; sleep 0.1; done
	[ -s "$WORK/run/display" ] || { echo "run.sh: $XSERVER didn't start (see $LOG/xserver.log)"; sess_stop; return 1; }
	export DISPLAY=:$(cat "$WORK/run/display")
	# (the machine's own autostart programs stay out of it: Deskpad runs them once for an X server, and is told it has)
	command -v xprop >/dev/null 2>&1 && xprop -root -f _DESKPAD_AUTOSTARTED 32c -set _DESKPAD_AUTOSTARTED 1
	( . "$T/harness/env.sh"; export DESKPAD_TESTS_MARK=$MARK PATH="$helpers:$PATH" "$@"; cd "$b" && exec ./deskpad ) > "$log" 2>&1 &
	WMPID=$!
	sleep 3
	kill -0 $WMPID 2>/dev/null || { echo "run.sh: $b/deskpad didn't stay up (see $log)"; sess_stop; return 1; }
}
sess_stop() {   # the window manager and the X server ended (ours: by their process numbers), and whatever they left
	local p
	[ -n "$WMPID" ] && kill $WMPID 2>/dev/null
	[ -n "$XPID" ] && kill $XPID 2>/dev/null
	[ -n "$XPID" ] && wait $XPID 2>/dev/null
	WMPID= XPID=
	sleep 0.5
	for p in $(grep -lsa "DESKPAD_TESTS_MARK=$MARK" /proc/[0-9]*/environ 2>/dev/null | cut -d/ -f3); do
		[ "$p" = $$ ] || [ "$p" = "$BASHPID" ] || kill $p 2>/dev/null
	done
	unset DISPLAY
}
. "$T/harness/bus/bus.sh"
trap 'sess_stop; bus_stop' EXIT
trap 'exit 130' INT TERM

# ---------- the steps ----------
sweep() {   # sweep PERCENT: every window opened in the sanitized build, at that text size
	local pct=$1 name="sweep $1" m rc n seen total conf=$WORK/home/.config/deskpad/deskpad.conf
	m=$(missing $XSERVER xdotool) && { skip "$name" "$m"; return; }
	has_locale || { skip "$name" "the pt_BR.UTF-8 locale"; return; }
	need_asan || { skip "$name" "the asan build"; return; }
	need_fix || { skip "$name" "the plain build and what's made from it (see $LOG/install.log)"; return; }
	if [ "${BUS:-0}" = 1 ]; then
		m=$(missing dbus-daemon) && { skip "$name" "$m (BUS=1)"; return; }
		bus_start > "$LOG/bus.log" 2>&1 || { bus_stop; skip "$name" "the private buses (BUS=1; see $LOG/bus.log)"; return; }
	fi
	sed -i "s/^text_size = .*/text_size = $pct/" "$conf"
	if sess_start 1024x768 "$WORK/asan" "$LOG/wm-asan$pct.log" "$WORK/alone" ASAN_OPTIONS=detect_leaks=0; then
		sess sh "$T/checks/sweep.sh" pt_BR.UTF-8 "$LOG/sweep$pct.txt" "$WORK/asan"; rc=$?
		sess_stop
		n=$(cat "$LOG/sweep$pct.txt" "$LOG/wm-asan$pct.log" | grep -c 'ERROR: AddressSanitizer\|runtime error')
		total=$(wc -l < "$LOG/sweep$pct.txt.windows"); seen=$(grep -vc 'no window$' "$LOG/sweep$pct.txt.windows")
		line "$name: $rc ($n sanitizer errors, $seen of $total windows)"
		[ $rc = 0 ] && [ "$n" = 0 ] && [ "$seen" -gt 0 ] || bad
	else
		line "$name: 1 (the session didn't start)"; bad
	fi
	bus_stop
	sed -i "s/^text_size = .*/text_size = 100/" "$conf"
}
desk_up() {   # desk_up NAME: the plain build's desktop running (1024x768) for the step NAME; false (and its line said) when it can't be
	local name=$1 m
	m=$(missing $XSERVER xdotool) && { skip "$name" "$m"; return 1; }
	need_fix || { skip "$name" "the plain build and what's made from it (see $LOG/install.log)"; return 1; }
	sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone" && return 0
	line "$name: 1 (the session didn't start)"; bad
	return 1
}
# (a dictionary Enchant can use: hunspell's by its file, or whatever Enchant itself lists, aspell's too)
dict_there() {
	[ -n "$(ls /usr/share/hunspell/$1.dic /usr/share/myspell/dicts/$1.dic /usr/share/myspell/$1.dic 2>/dev/null)" ] ||
		enchant-lsmod-2 -list-dicts 2>/dev/null | grep -q "^$1 "
}
step() {
	local m n f
	case $1 in
	compilers) compilers;;
	asan) need_asan;;
	plain) need_plain;;
	sweep100) sweep 100;;
	sweep150) sweep 150;;
	# the wallpapers and tiles (files, seams, names, credits), the Background preview against them, the translations
	wallcheck)
		m=$(pymissing PIL numpy) && { skip wallcheck "$m"; return; }
		simple wallcheck problems python3 "$T/checks/wallcheck.py" "$R";;
	wallpreview)
		m=$(missing import xdpyinfo) || m=$(pymissing PIL numpy) && { skip wallpreview "$m"; return; }
		has_locale || { skip wallpreview "the pt_BR.UTF-8 locale"; return; }
		desk_up wallpreview || return
		f=$LOG/wallpreview.txt
		sess env WP_BIN="$WORK/plain" python3 "$T/checks/wallpreview.py" "$WORK/plain" > "$f" 2>&1; n=$?
		sess_stop
		# (one line a picture is how it answers; those that say FAIL are the problems)
		m=$(grep -c FAIL "$f")
		line "wallpreview: $n ($m failed)"
		[ $n = 0 ] && [ "$m" = 0 ] || bad;;
	pocheck) simple pocheck problems bash -c 'r=0; for p in "$1"/po/*.po; do python3 "$0" "$p" || r=1; done; exit $r' "$T/checks/pocheck.py" "$R";;
	helpcheck) simple helpcheck problems python3 "$T/checks/helpcheck.py" "$R";;
	iconcheck) simple iconcheck problems python3 "$T/checks/iconcheck.py" "$R";;
	installcheck)
		need_plain || { skip installcheck "the plain build"; return; }
		simple installcheck problems bash "$T/checks/installcheck.sh" "$WORK/plain";;
	filetest)
		m=$(pcmissing x11 freetype2) && { skip filetest "$m"; return; }
		need_plain || { skip filetest "the plain build"; return; }
		simple filetest problems bash "$T/filetest/filetest.sh" "$R" "$WORK/plain";;
	sheettest) simple sheettest problems bash "$T/sheettest/sheettest.sh" "$R";;
	writetest)
		need_asan || { skip writetest "the asan build"; return; }
		desk_up writetest || return
		simple writetest problems sess bash "$T/writetest/writetest.sh" "$R" "$WORK/asan"
		sess_stop;;
	roundtrip) simple "notepad roundtrip" problems bash "$T/nptest/roundtrip.sh" "$R";;
	syntest) simple syntest problems bash "$T/syntest/run.sh" "$R";;
	proof)
		ldconfig -p 2>/dev/null | grep -q 'libenchant-2\.so\.2' || { skip "proof tests" "Enchant (libenchant-2.so.2)"; return; }
		dict_there pt_BR && dict_there en_US || { skip "proof tests" "pt_BR and en_US dictionaries for Enchant"; return; }
		has_locale || { skip "proof tests" "the pt_BR.UTF-8 locale"; return; }
		desk_up "proof tests" || return
		simple "proof tests" problems sess bash "$T/syntest/proof.sh" "$WORK/plain"
		sess_stop;;
	comptest) simple comptest problems python3 "$T/comptest/comptest.py" "$R";;
	oratest) simple oratest lines bash "$T/oratest/oratest.sh" "$R";;
	psdtest)
		m=$(pymissing psd_tools numpy PIL) && { skip psdtest "$m"; return; }
		simple psdtest lines bash "$T/psdtest/psdtest.sh" "$R";;
	fxtest)
		m=$(pymissing numpy scipy) && { skip fxtest "$m"; return; }
		simple fxtest lines env DESKPAD_SRC="$R" python3 "$T/fxtest/fxtest.py";;
	mmfxtest)
		git -C "$R" cat-file -e '0d9ba99^{commit}' 2>/dev/null || { skip mmfxtest "the git history (commit 0d9ba99: not in a shallow clone)"; return; }
		simple mmfxtest lines bash "$T/mmfxtest/mmfxtest.sh" "$R";;
	overtest)
		git -C "$R" cat-file -e '6ccece8^{commit}' 2>/dev/null || { skip overtest "the git history (commit 6ccece8: not in a shallow clone)"; return; }
		simple overtest lines bash "$T/mmfxtest/overtest.sh" "$R";;
	mtptest)
		has_locale || { skip mtptest "the pt_BR.UTF-8 locale"; return; }
		desk_up mtptest || return
		f=$LOG/mtptest.txt
		for m in gio aft1 aft2 aftsame; do sess env PATH="$WORK/plain:$PATH" LANG=pt_BR.UTF-8 bash "$T/mtptest/mtptest.sh" $m; done > "$f" 2>&1
		sess_stop
		# (each case's stand-in tool logs how it was called: the four command lines that are right)
		n=$(grep -c -e '^gio mount mtp://\[usb:001,004\]/$' -e "^aft-mtp-mount $WORK/mtptest/mnt/1-4\$" -e '^aft-mtp-mount -D 18d1:4ee1 ' -e '^aft-mtp-mount -D R58T123 ' "$f")
		line "mtptest: 4 expected, found $n"
		[ "$n" = 4 ] || bad;;
	traytest)
		# (the tray reads /var/lib/pacman itself: the test has to make one, so it's for machines without pacman)
		command -v pacman >/dev/null 2>&1 && { skip traytest "a machine without pacman (the tray reads /var/lib/pacman, which the test would have to write)"; return; }
		[ ! -e /var/lib/pacman ] && [ -w /var/lib ] || { skip traytest "to be able to make /var/lib/pacman (root, on a machine without pacman)"; return; }
		desk_up traytest || return
		simple traytest problems sess env PATH="$WORK/plain:$PATH" bash "$T/traytest/traytest.sh"
		sess_stop;;
	# (the window manager with a counter in it: what a menu's fade costs)
	fadetest)
		m=$(missing $XSERVER xdotool) && { skip fadetest "$m"; return; }
		need_fix || { skip fadetest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/fadetest"; mkdir -p "$WORK/fadetest"
		cc -shared -fPIC -O1 -o "$WORK/fadetest/count.so" "$T/fadetest/count.c" -ldl > "$LOG/fadetest.txt" 2>&1 || { line "fadetest: 1 (count.c didn't build)"; bad; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone" LD_PRELOAD="$WORK/fadetest/count.so" FADECOUNT="$WORK/fadetest/n"; then
			simple fadetest problems sess bash "$T/fadetest/fadetest.sh" "$WORK/fadetest/n.$WMPID" 1024 768
			sess_stop
		else
			line "fadetest: 1 (the session didn't start)"; bad
		fi;;
	# (the window manager and the desktop slowed down where a menu goes: nothing may be seen there but what was, or what will be)
	blinktest)
		m=$(missing $XSERVER xdotool) && { skip blinktest "$m"; return; }
		need_fix || { skip blinktest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/blinktest"; mkdir -p "$WORK/blinktest"
		cc -shared -fPIC -O1 -o "$WORK/blinktest/hold.so" "$T/blinktest/hold.c" -ldl -lX11 > "$LOG/blinktest.txt" 2>&1 &&
			cc -shared -fPIC -O1 -o "$WORK/blinktest/opened.so" "$T/harness/opened.c" -ldl >> "$LOG/blinktest.txt" 2>&1 &&
			cc -O2 -o "$WORK/blinktest/look" "$T/blinktest/look.c" -lX11 >> "$LOG/blinktest.txt" 2>&1 &&
			cc -O2 -o "$WORK/blinktest/covered" "$T/blinktest/covered.c" -lX11 >> "$LOG/blinktest.txt" 2>&1 || { line "blinktest: 1 (its programs didn't build)"; bad; return; }
		f="DESKPAD_WALLPAPERDIR=$WORK/plain/theme/wallpapers/deskpad"
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/plain" $f LD_PRELOAD="$WORK/blinktest/hold.so:$WORK/blinktest/opened.so" OPENED="$WORK/blinktest/opened"; then
			simple blinktest problems sess env PATH="$WORK/plain:$PATH" bash "$T/blinktest/blinktest.sh" "$WORK/blinktest/look" 1024 768
			sess_stop
		else
			line "blinktest: 1 (the session didn't start)"; bad
		fi;;
	# (menus' shadows, over windows that are still, change and move)
	shadowtest)
		m=$(missing $XSERVER xdotool) || m=$(pymissing PIL) && { skip shadowtest "$m"; return; }
		need_fix || { skip shadowtest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/shadowtest"; mkdir -p "$WORK/shadowtest"
		for p in movie shade strip; do
			cc -O2 -o "$WORK/shadowtest/$p" "$T/shadowtest/$p.c" -lX11 > "$LOG/shadowtest.txt" 2>&1 || { line "shadowtest: 1 ($p.c didn't build)"; bad; return; }
		done
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple shadowtest problems sess sh -c 'python3 "$1/shadowtest.py" "$2" 1024 768; python3 "$1/programs.py" "$2" "$3" 768' sh "$T/shadowtest" "$WORK/shadowtest" "$WORK/plain"
			sess_stop
		else
			line "shadowtest: 1 (the session didn't start)"; bad
		fi;;
	slidetest)
		m=$(missing $XSERVER xdotool xprop xwininfo) || m=$(pymissing PIL) && { skip slidetest "$m"; return; }
		need_fix || { skip slidetest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		simple slidetest problems sess env XSERVER="$XSERVER" bash "$T/slidetest/slidetest.sh" "$WORK/plain";;
	exptest)
		m=$(missing $XSERVER xdotool xprop xclip pgrep md5sum sha1sum sha256sum xwininfo) || m=$(pymissing PIL) && { skip exptest "$m"; return; }
		need_fix || { skip exptest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		simple exptest problems sess env XSERVER="$XSERVER" bash "$T/exptest/exptest.sh" "$WORK/plain";;
	# (Calculator's Unit Conversion: what it works out, and its window)
	calctest)
		m=$(missing $XSERVER xdotool xprop xclip) && { skip calctest "$m"; return; }
		need_fix || { skip calctest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		simple calctest problems sess env XSERVER="$XSERVER" LD_LIBRARY_PATH="$WORK/plain" bash "$T/calctest/calctest.sh" "$WORK/plain";;
	# (what's by the clock: Keep Awake, the low disk space warning, its seconds and weeks, other places' clocks; and Magnifier's Pick Color)
	desktest)
		m=$(missing $XSERVER xdotool xprop xwininfo xclip) || m=$(pymissing PIL) && { skip desktest "$m"; return; }
		need_fix || { skip desktest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		simple desktest problems sess env XSERVER="$XSERVER" bash "$T/desktest/desktest.sh" "$WORK/plain" $DESKTEST_PARTS;;
	# (Add/Remove Programs' list, with a pacman and a yay that only say what they're told to)
	pkgtest)
		m=$(missing $XSERVER xdotool) || m=$(pymissing PIL) && { skip pkgtest "$m"; return; }
		need_fix || { skip pkgtest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/pkgtest"; mkdir -p "$WORK/pkgtest"
		simple pkgtest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/pkgtest/pkgtest.py" "$WORK/plain" "$WORK/pkgtest" "$XSERVER";;
	# (full-screen windows, a pretend game's)
	fulltest)
		m=$(missing $XSERVER xdotool xprop xwininfo xrandr) && { skip fulltest "$m"; return; }
		need_fix || { skip fulltest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/fulltest"; mkdir -p "$WORK/fulltest"
		cc -O1 -o "$WORK/fulltest/game" "$T/fulltest/game.c" -lX11 > "$LOG/fulltest.txt" 2>&1 || { line "fulltest: 1 (game.c didn't build)"; bad; return; }
		simple fulltest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/fulltest/fulltest.py" "$WORK/plain" "$WORK/fulltest" "$XSERVER";;
	# (a window that wants to be looked at: its button)
	flashtest)
		m=$(missing $XSERVER xdotool xprop import) || m=$(pymissing PIL) && { skip flashtest "$m"; return; }
		need_fix || { skip flashtest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/flashtest"; mkdir -p "$WORK/flashtest"
		simple flashtest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/flashtest/flashtest.py" "$WORK/plain" "$WORK/flashtest" "$XSERVER";;
	# (what pops up from the speaker by the clock)
	voltest)
		m=$(missing $XSERVER xdotool xprop xwininfo) || m=$(pcmissing x11 freetype2) && { skip voltest "$m"; return; }
		need_fix || { skip voltest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/voltest"; mkdir -p "$WORK/voltest"
		simple voltest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/voltest/voltest.py" "$R" "$WORK/plain" "$WORK/voltest" "$XSERVER";;
	# (System Properties, and a network that's made up; the Taskbar's Hot Keys button)
	systest)
		m=$(missing $XSERVER xdotool xclip) || m=$(pymissing PIL) && { skip systest "$m"; return; }
		need_fix || { skip systest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/systest"; mkdir -p "$WORK/systest"
		simple systest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/systest/systest.py" "$WORK/plain" "$WORK/systest" "$XSERVER";;
	# (the network's icon and Bluetooth's, with a NetworkManager and a BlueZ that are pretended)
	nettest)
		m=$(missing $XSERVER xdotool xprop xwininfo dbus-daemon) || m=$(pcmissing libsystemd) || m=$(pymissing PIL) && { skip nettest "$m"; return; }
		need_fix || { skip nettest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/nettest"; mkdir -p "$WORK/nettest"
		cc -O1 -o "$WORK/nettest/netd" "$T/nettest/netd.c" $(pkg-config --cflags --libs libsystemd) > "$LOG/nettest.txt" 2>&1 ||
			{ say nettest "the pretend NetworkManager doesn't build (see $LOG/nettest.txt)"; return; }
		simple nettest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/nettest/nettest.py" "$WORK/plain" "$WORK/nettest" "$XSERVER";;
	# (the Fonts folder, with fonts made for it)
	fonttest)
		m=$(missing $XSERVER xdotool fc-match) || m=$(pymissing PIL) && { skip fonttest "$m"; return; }
		need_fix || { skip fonttest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/fonttest"; mkdir -p "$WORK/fonttest"
		simple fonttest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/fonttest/fonttest.py" "$WORK/plain" "$WORK/fonttest" "$XSERVER";;
	# (Archives' progress, with a 7-Zip that's slow and says nothing)
	arctest)
		m=$(missing $XSERVER xdotool) && { skip arctest "$m"; return; }
		command -v 7zz >/dev/null 2>&1 || command -v 7z >/dev/null 2>&1 || command -v 7za >/dev/null 2>&1 || { skip arctest "needs 7-Zip"; return; }
		need_fix || { skip arctest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/arctest"; mkdir -p "$WORK/arctest"
		simple arctest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/arctest/arctest.py" "$WORK/plain" "$WORK/arctest" "$XSERVER";;
	# (what Qt programs are told of their look)
	qttest)
		m=$(missing $XSERVER xdotool xprop xwininfo) && { skip qttest "$m"; return; }
		need_fix || { skip qttest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/qttest"; mkdir -p "$WORK/qttest"
		simple qttest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/qttest/qttest.py" "$WORK/plain" "$WORK/qttest" "$XSERVER";;
	# (the password prompt, with a polkit and a helper that are pretended)
	polkittest)
		m=$(missing $XSERVER xdotool dbus-daemon) || m=$(pymissing PIL) && { skip polkittest "$m"; return; }
		need_fix || { skip polkittest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/polkittest"; mkdir -p "$WORK/polkittest"
		cc -O1 -o "$WORK/polkittest/polkitd" "$T/polkittest/polkitd.c" $(pkg-config --cflags --libs libsystemd) > "$LOG/polkittest.txt" 2>&1 ||
			{ say polkittest "the pretend polkit doesn't build (see $LOG/polkittest.txt)"; return; }
		simple polkittest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/polkittest/polkittest.py" "$WORK/plain" "$WORK/polkittest" "$XSERVER";;
	# (the login screen, LightDM's library pretended)
	greettest)
		m=$(missing $XSERVER xdotool pkill) || m=$(pymissing PIL) && { skip greettest "$m"; return; }
		need_fix || { skip greettest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		[ -x "$WORK/plain/deskpad-greeter" ] || { skip greettest "lightdm (the login screen isn't built without it)"; return; }
		rm -rf "$WORK/greettest"; mkdir -p "$WORK/greettest"
		cc -shared -fPIC -O1 -o "$WORK/greettest/lightdm.so" "$T/greettest/lightdm.c" $(pkg-config --cflags --libs gobject-2.0) > "$LOG/greettest.txt" 2>&1 ||
			{ say greettest "the pretend LightDM doesn't build (see $LOG/greettest.txt)"; return; }
		simple greettest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/greettest/greettest.py" "$WORK/plain" "$WORK/greettest" "$XSERVER";;
	# (two monitors, the taskbar on the main one)
	montest)
		m=$(missing $XSERVER xdotool xprop xwininfo xrandr) && { skip montest "$m"; return; }
		need_fix || { skip montest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/montest"; mkdir -p "$WORK/montest"
		simple montest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/montest/montest.py" "$WORK/plain" "$WORK/montest" "$XSERVER";;
	# (an input method, Chinese or Japanese, and accents, wherever there is to type)
	imtest)
		m=$(missing $XSERVER xdotool xprop xwininfo setxkbmap) || m=$(pymissing PIL) && { skip imtest "$m"; return; }
		need_fix || { skip imtest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		simple imtest problems sess env XSERVER="$XSERVER" bash "$T/imtest/imtest.sh" "$WORK/plain" $IMTEST_PARTS;;
	idletest)
		m=$(missing $XSERVER xdotool) && { skip idletest "$m"; return; }
		need_fix || { skip idletest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple idletest problems sess python3 "$T/idletest/idletest.py" "$WORK/plain" $XPID $WMPID
			sess_stop
		else
			line "idletest: 1 (the session didn't start)"; bad
		fi;;
	# (what days of use would leave behind: its own X server and buses, voltest's sound server, nettest's networks, padstest's controllers)
	soaktest)
		m=$(missing $XSERVER xdotool xprop xwininfo xclip busctl dbus-daemon) || m=$(pcmissing x11 xres freetype2 libsystemd) || m=$(pymissing PIL) && { skip soaktest "$m"; return; }
		need_fix || { skip soaktest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/soaktest"; mkdir -p "$WORK/soaktest" && cp -r "$WORK/alone" "$WORK/soaktest/alone"
		{ cc -shared -fPIC -O1 -o "$WORK/soaktest/heap.so" "$T/soaktest/heap.c" -pthread &&
			cc -O1 -o "$WORK/soaktest/soak" "$T/soaktest/soak.c" $(pkg-config --cflags --libs x11 xres) &&
			cc -shared -fPIC -O1 -o "$WORK/soaktest/shim.so" "$T/padstest/shim.c" -ldl &&
			cc -O1 -o "$WORK/soaktest/netd" "$T/nettest/netd.c" $(pkg-config --cflags --libs libsystemd) &&
			cc -std=gnu11 -O1 -I"$R/common" $(pkg-config --cflags x11 freetype2) -o "$WORK/soaktest/deskpad-volume" "$T/voltest/fake.c" "$R"/daemons/volume/*.c \
				-L"$WORK/plain" -ldeskpad -Wl,-rpath,"$WORK/plain" $(pkg-config --libs x11 xrender) -lm; } > "$LOG/soaktest.txt" 2>&1 ||
			{ line "soaktest: 1 (its helpers didn't build: see $LOG/soaktest.txt)"; bad; return; }
		set -- sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/soaktest/soaktest.py" "$WORK/plain" "$WORK/soaktest" "$XSERVER"
		if [ -n "$SOAK_ARGS" ]; then
			"$@" $SOAK_ARGS 2>&1 | tee "$LOG/soaktest.txt"
			[ ${PIPESTATUS[0]} = 0 ] && line "soaktest: 0" || { line "soaktest: 1 (see $LOG/soaktest.txt)"; bad; }
		else
			simple soaktest problems "$@"
		fi;;
	# (what a mouse, a touchpad and a controller's touchpad are set to: Xvfb's own mouse, given libinput's properties)
	mousetest)
		m=$(missing $XSERVER) || m=$(pcmissing x11 xi) && { skip mousetest "$m"; return; }
		need_fix || { skip mousetest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/mousetest"; mkdir -p "$WORK/mousetest"
		cc -std=gnu11 -O1 -I"$R/common" -o "$WORK/mousetest/mousetest" "$T/mousetest/mousetest.c" -L"$WORK/plain" -ldeskpad -Wl,-rpath,"$WORK/plain" \
			$(pkg-config --cflags --libs x11 xi) > "$LOG/mousetest.txt" 2>&1 || { line "mousetest: 1 (it didn't build: see $LOG/mousetest.txt)"; bad; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple mousetest problems sess env XDG_CONFIG_HOME="$WORK/mousetest" "$WORK/mousetest/mousetest"
			sess_stop
		else
			line "mousetest: 1 (the session didn't start)"; bad
		fi;;
	# (a controller played with, and programs that ask for the screen to stay on: the desktop it's given is ended, for one of its own)
	awaketest)
		m=$(missing $XSERVER dbus-daemon) && { skip awaketest "$m"; return; }
		need_fix || { skip awaketest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/awaketest"; mkdir -p "$WORK/awaketest"
		for m in libsystemd libelogind basu; do pkg-config --exists $m && break; done
		cc -O2 -o "$WORK/awaketest/state" "$T/awaketest/state.c" -lX11 -lXext > "$LOG/awaketest.txt" 2>&1 &&
			cc -shared -fPIC -O1 -o "$WORK/awaketest/dpms.so" "$T/awaketest/dpms.c" >> "$LOG/awaketest.txt" 2>&1 &&
			cc -O2 -I"$R/common" $(pkg-config --cflags $m) -o "$WORK/awaketest/ask" "$T/awaketest/ask.c" $(pkg-config --libs $m) >> "$LOG/awaketest.txt" 2>&1 ||
			{ line "awaketest: 1 (its programs didn't build)"; bad; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple awaketest problems sess python3 "$T/awaketest/awaketest.py" "$WORK/plain" "$WORK/awaketest" $WMPID
			sess_stop
		else
			line "awaketest: 1 (the session didn't start)"; bad
		fi;;
	opentest)
		m=$(missing $XSERVER xdotool) && { skip opentest "$m"; return; }
		need_fix || { skip opentest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/opentest"; mkdir -p "$WORK/opentest"
		cc -O2 -o "$WORK/opentest/first" "$T/opentest/first.c" -lX11 > "$LOG/opentest.txt" 2>&1 || { line "opentest: 1 (first.c didn't build)"; bad; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple opentest problems sess python3 "$T/opentest/opentest.py" "$WORK/opentest/first" "$WORK/plain" "$WORK/opentest"
			sess_stop
		else
			line "opentest: 1 (the session didn't start)"; bad
		fi;;
	accesstest)
		m=$(missing $XSERVER xdotool pgrep) && { skip accesstest "$m"; return; }
		need_fix || { skip accesstest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/accesstest"; mkdir -p "$WORK/accesstest" && cp "$WORK"/alone/* "$WORK/accesstest/"
		printf '#!/bin/sh\nexec "%s" "$@"\n' "$WORK/plain/deskpad-control" > "$WORK/accesstest/deskpad-control"
		cc -O2 -o "$WORK/accesstest/aids" "$T/accesstest/aids.c" -lX11 > "$LOG/accesstest.txt" 2>&1 || { line "accesstest: 1 (aids.c didn't build)"; bad; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/accesstest"; then
			simple accesstest problems sess bash "$T/accesstest/accesstest.sh" "$WORK/accesstest/aids" "$WORK/plain" "$WORK/home/.config/deskpad/deskpad.conf"
			sess_stop
		else
			line "accesstest: 1 (the session didn't start)"; bad
		fi;;
	# (pictures copied and pasted: the clipboard's history and its Edit, and Paint's advanced mode; with monitors larger than the screen)
	cliptest)
		m=$(missing $XSERVER xdotool xclip) || m=$(pymissing PIL) && { skip cliptest "$m"; return; }
		need_fix || { skip cliptest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/cliptest"; mkdir -p "$WORK/cliptest"
		cc -shared -fPIC -O1 -o "$WORK/cliptest/bigmon.so" "$T/cliptest/bigmon.c" -ldl -lX11 -lXrandr > "$LOG/cliptest.txt" 2>&1 ||
			{ line "cliptest: 1 (bigmon.c didn't build)"; bad; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone" LD_PRELOAD="$WORK/cliptest/bigmon.so"; then
			simple cliptest problems sess env PATH="$WORK/plain:$PATH" LD_PRELOAD="$WORK/cliptest/bigmon.so" python3 "$T/cliptest/cliptest.py" "$WORK/cliptest"
			sess_stop
		else
			line "cliptest: 1 (the session didn't start)"; bad
		fi;;
	# (the text in a part of the screen, with a pretend tesseract; and the real one, when there is one)
	texttest)
		m=$(missing $XSERVER xdotool xclip xprop xwininfo dbus-daemon dbus-monitor fc-match) || m=$(pymissing PIL) && { skip texttest "$m"; return; }
		has_locale || { skip texttest "the pt_BR.UTF-8 locale"; return; }
		need_fix || { skip texttest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/texttest"; mkdir -p "$WORK/texttest"
		simple texttest problems sess env LD_LIBRARY_PATH="$WORK/plain" python3 "$T/texttest/texttest.py" "$WORK/plain" "$WORK/texttest" "$XSERVER";;
	# (the middle button: it pastes nothing unless it's asked to)
	pastetest)
		m=$(missing $XSERVER xdotool xprop xwininfo xclip) && { skip pastetest "$m"; return; }
		need_fix || { skip pastetest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/pastetest"; mkdir -p "$WORK/pastetest"
		cc -O1 -Wall -Wextra -o "$WORK/pastetest/middle" "$T/pastetest/middle.c" -lX11 > "$LOG/pastetest.txt" 2>&1 || { line "pastetest: 1 (middle.c didn't build)"; bad; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple pastetest problems sess env SHELL=/bin/sh python3 "$T/pastetest/pastetest.py" "$WORK/plain" "$WORK/pastetest"
			sess_stop
		else
			line "pastetest: 1 (the session didn't start)"; bad
		fi;;
	# (Emoji, over a program that says what's typed in it)
	emojitest)
		m=$(missing $XSERVER xdotool xprop xwininfo xmodmap xclip xrandr) && { skip emojitest "$m"; return; }
		need_fix || { skip emojitest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		fc-list ':color=true:charset=1f600' 2>/dev/null | grep -q . || { skip emojitest "a color emoji font (noto-fonts-emoji)"; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/plain" DESKPAD_EMOJIDIR="$WORK/plain/data/emoji" LANG=pt_BR.UTF-8; then
			simple emojitest problems sess env LANG=pt_BR.UTF-8 bash "$T/emojitest/emojitest.sh" "$WORK/plain"
			sess_stop
		else
			line "emojitest: 1 (the session didn't start)"; bad
		fi;;
	cleantest) simple cleantest problems bash "$T/cleantest/cleantest.sh";;
	# (as an ordinary user, on volumes in files: about a minute and a half)
	ntfstest)
		m=$(missing mkntfs ntfsfix blkid python3) || m=$(pcmissing libntfs-3g) && { skip ntfstest "$m"; return; }
		need_plain || { skip ntfstest "the plain build"; return; }
		simple ntfstest problems bash "$T/ntfstest/ntfstest.sh" "$WORK/plain";;
	# (Disk Management on disks that are files, as an ordinary user, with a pretend UDisks: about four minutes. No real disk is ever
	# opened: drive.c lets none be chosen, and there's no UDisks but that one on its bus)
	disktest)
		m=$(missing $XSERVER dbus-daemon python3) || m=$(PATH=$PATH:/usr/sbin:/sbin; missing sfdisk mke2fs resize2fs debugfs blkid) || m=$(pcmissing x11 libsystemd) &&
			{ skip disktest "$m"; return; }
		need_plain || { skip disktest "the plain build"; return; }
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple disktest problems sess env WORK="$WORK" bash "$T/disktest/disktest.sh" "$WORK/plain"
			sess_stop
		else
			line "disktest: 1 (the session didn't start)"; bad
		fi;;
	warptest) simple warptest problems bash "$T/warptest/warptest.sh" "$R";;
	pivottest) simple pivottest problems bash "$T/pivottest/pivottest.sh" "$R";;
	mmkeys)
		m=$(missing $XSERVER xdotool xwininfo) || m=$(pymissing PIL) && { skip mmkeys "$m"; return; }
		need_fix || { skip mmkeys "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/mmkeys"; mkdir -p "$WORK/mmkeys"
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple mmkeys problems sess env PATH="$WORK/plain:$PATH" python3 "$T/mmkeys/mmkeys.py" "$WORK/mmkeys"
			sess_stop
		else
			line "mmkeys: 1 (the session didn't start)"; bad
		fi;;
	paintkeys)
		m=$(missing $XSERVER xdotool) || m=$(pymissing PIL) && { skip paintkeys "$m"; return; }
		need_fix || { skip paintkeys "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/paintkeys"; mkdir -p "$WORK/paintkeys"
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple paintkeys problems sess env PATH="$WORK/plain:$PATH" python3 "$T/paintkeys/paintkeys.py" "$WORK/paintkeys"
			sess_stop
		else
			line "paintkeys: 1 (the session didn't start)"; bad
		fi;;
	projtest) simple projtest problems bash "$T/mmproj/projtest.sh" "$R";;
	mmtest)
		m=$(missing ffmpeg) || m=$(pcmissing libavformat libavcodec libavutil libswscale libswresample libpulse-simple) || m=$(pymissing PIL) && { skip mmtest "$m"; return; }
		need_home || { skip mmtest "its home folder"; return; }
		simple mmtest problems sess bash "$T/mmtest/mmtest.sh" "$R";;
	playtest)
		m=$(missing ffmpeg) || m=$(pcmissing libavformat libavcodec libavfilter libavutil libswscale libswresample libpulse-simple x11-xcb xcb-dri3) && { skip playtest "$m"; return; }
		need_plain || { skip playtest "the plain build"; return; }
		simple playtest problems bash "$T/playtest/playtest.sh" "$R" "$WORK/plain";;
	fwtest) simple fwtest problems bash "$T/fwtest/fwtest.sh" "$R";;
	firewalltest) simple firewalltest problems bash "$T/firewalltest/firewalltest.sh" "$R";;
	drvtest) simple drvtest problems bash "$T/drvtest/drvtest.sh" "$R";;
	gametest)
		need_plain || { skip gametest "the plain build"; return; }
		simple gametest problems bash "$T/gametest/gametest.sh" "$R" "$WORK/plain";;
	padstest)
		need_plain || { skip padstest "the plain build"; return; }
		cc -shared -fPIC -O1 -o "$WORK/padstest.so" "$T/padstest/shim.c" -ldl > "$LOG/padstest.txt" 2>&1 || { line "padstest: 1 (shim.c didn't build)"; bad; return; }
		simple padstest problems python3 "$T/padstest/padstest.py" "$WORK/plain/deskpad-pads" "$R/data/deskpad-controller-hide" "$WORK/padstest.so";;
	badfiles)
		m=$(missing $XSERVER xdotool) && { skip badfiles "$m"; return; }
		need_asan || { skip badfiles "the asan build"; return; }
		need_fix || { skip badfiles "the plain build and what's made from it (see $LOG/install.log)"; return; }
		rm -rf "$WORK/badfiles"; mkdir -p "$WORK/badfiles"
		if sess_start 1024x768 "$WORK/plain" "$LOG/wm.log" "$WORK/alone"; then
			simple badfiles problems sess python3 "$T/badfiles/badfiles.py" "$WORK/asan" "$WORK/badfiles"
			sess_stop
		else
			line "badfiles: 1 (the session didn't start)"; bad
		fi;;
	# the library most programs share: driven hard, broken, replaced under them (with both builds)
	libtest)
		m=$(missing $XSERVER xdotool readelf nm strip ldd) && { skip libtest "$m"; return; }
		need_asan || { skip libtest "the asan build"; return; }
		need_fix || { skip libtest "the plain build and what's made from it (see $LOG/install.log)"; return; }
		simple libtest problems sess env XSERVER="$XSERVER" bash "$T/libtest/libtest.sh";;
	# the scroll bars of the office programs and Paint, pressed, held and dragged (with the ASan build)
	barcheck)
		m=$(missing $XSERVER xdotool import) || m=$(pymissing PIL) && { skip barcheck "$m"; return; }
		has_locale || { skip barcheck "the pt_BR.UTF-8 locale"; return; }
		need_asan || { skip barcheck "the asan build"; return; }
		need_fix || { skip barcheck "the plain build and what's made from it (see $LOG/install.log)"; return; }
		mkhome "$T/harness/barhome" "$WORK/barhome" || { line "barcheck: 1 (its home folder wasn't made)"; bad; return; }
		rm -rf "$WORK/barasan"; mkdir -p "$WORK/barasan"
		f="LANG=pt_BR.UTF-8 DESKPAD_WALLPAPERDIR=$WORK/plain/theme/wallpapers/deskpad ASAN_OPTIONS=detect_leaks=0:log_path=$WORK/barasan/asan UBSAN_OPTIONS=log_path=$WORK/barasan/asan"
		export SESSION_HOME=$WORK/barhome
		if sess_start 1280x900 "$WORK/plain" "$LOG/wm-bar.log" "$WORK/plain" $f; then
			(cd "$WORK/plain" && sess env $f PATH="$WORK/plain:$PATH" BARFILES="$WORK/barfiles" python3 "$T/checks/barcheck.py" "$WORK/asan") > "$LOG/barcheck.txt" 2>&1; n=$?
			sess_stop
			m=$(ls "$WORK/barasan" | wc -l)
			line "barcheck: $n ($(wc -l < "$LOG/barcheck.txt") problems, $m ASan)"
			[ $n = 0 ] && [ ! -s "$LOG/barcheck.txt" ] && [ "$m" = 0 ] || bad
		else
			line "barcheck: 1 (the session didn't start)"; bad
		fi
		unset SESSION_HOME;;
	esac
}
for s in $WANT; do step $s; done
t=$(($(date +%s) - START))
line "== $FAILED with problems, $SKIPPED skipped, in $((t / 60)) min $((t % 60)) s (logs: $LOG)"
[ $FAILED = 0 ]
