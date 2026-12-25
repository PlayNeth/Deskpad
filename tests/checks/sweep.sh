#!/bin/sh
# sweep.sh LANG OUT [BUILD]: every applet's and program's window, each tab page shown, with DESKPAD_UI_CHECK=1
# (BUILD: the sanitized build's folder, $WORK/asan; the session's display and window manager are run.sh's)
S=$(dirname "$(dirname "$(readlink -f "$0")")")/harness
. $S/env.sh; DP=${3:-$WORK/asan}; export ASAN_OPTIONS=detect_leaks=0
# (an applet that hands over to another program gets this build's, not one that's installed)
export PATH=$DP:$PATH
export LANG=$1 DESKPAD_UI_CHECK=1 DESKPAD_EMOJIDIR=$DP/data/emoji XDG_DATA_DIRS=$WORK/inst/usr/share:/usr/share
export DESKPAD_XLOG=$S/xs/Xorg.0.log DESKPAD_SYSROOT=$WORK/xs/sys DESKPAD_XORG_DIR=$WORK/xs/xorg.conf.d
OUT=$2; : > $OUT
SEEN=$OUT.windows; : > $SEEN
cd $DP || exit 2
marked() {   # (run.sh's sessions: the processes that are theirs, by the mark in their environment)
	[ -n "$DESKPAD_TESTS_MARK" ] && grep -lsa "DESKPAD_TESTS_MARK=$DESKPAD_TESTS_MARK" /proc/[0-9]*/environ 2>/dev/null | cut -d/ -f3
}
run() {   # run NAME CMD...: shown, its tabs gone through, closed
	name=$1; shift
	before=" $(marked | tr '\n' ' ') "
	echo "### $name" >> $OUT
	( "$@" >/dev/null 2>> $OUT & echo $! > $WORK/run/sweep.pid )
	sleep 3.5
	pid=$(cat $WORK/run/sweep.pid)
	w=$(xdotool search --pid $pid 2>/dev/null | tail -1)
	echo "$name: ${w:-no window}" >> $SEEN
	for i in 1 2 3 4 5 6 7 8; do
		[ -n "$w" ] && xdotool key --window $w ctrl+Tab 2>/dev/null; sleep 0.35
	done
	kill $pid 2>/dev/null; sleep 0.2; kill -9 $pid 2>/dev/null
	# (and the program it handed over to, if it started one: Firewall's applet, say)
	for p in $(marked); do case $before in *" $p "*) ;; *) kill $p 2>/dev/null;; esac; done
}
for a in access graphics admin bluetooth datetime display firewall folders controllers keyboard mouse network power regional security sounds system taskbar users shutdown logoff; do
	run "control $a" ./deskpad-control $a
done
run control ./deskpad-control
for p in explorer taskmgr media moviemaker calc screenshot notepad paint archive disks security defrag firewall clipboard cleanup devices services events sysinfo charmap emoji notes clock magnifier osk volume connections; do
	run $p ./deskpad-$p
done
export DESKPAD_HELPDIR=$DP/help DESKPAD_CAMERA_FAKE=1 SHELL=/bin/sh
export DESKPAD_SCANNER_FAKE=1
for p in screenrec cmd fonts help camera write sheet show folio programs welcome scanner; do
	run $p ./deskpad-$p
done
run "control fonts" ./deskpad-control fonts
exit 0
