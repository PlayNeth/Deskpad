#!/bin/bash
# stress.sh: Deskpad under stress, in Xephyr. A sanitized build (make SANITIZE=1, or make stress, which builds one
# and runs this) gets random input and misbehaving windows from xstress for a while, its programs restarted when
# they're closed, and at the end the session's logged off, so that every program exits and LeakSanitizer has its
# say. What the sanitizers found is summed up at the end, with each report's file.
#
#   tools/stress.sh [--minutes N | --seconds N] [--seed N] [--rate N] [--size WxH] [--apps "deskpad-x ..."]
#                   [--lang LANG] [--headless] [--keep-going] [--out DIR] [--unsafe-no-sandbox]
#
#   --minutes, --seconds  how long the stress runs (5 minutes)
#   --seed N              xstress's seed (the time): the same seed, the same actions
#   --rate N              actions a second (40)
#   --size WxH            Xephyr's screen (1024x768)
#   --apps "..."          the programs kept open (Explorer, the Control Panel, Notepad, Calculator, Task Manager,
#                         Character Map, Paint and two test windows)
#   --lang LANG           the language to run in (e.g. pt_BR.UTF-8)
#   --headless            no desktop needed: Xephyr shown on an Xvfb of its own (also chosen when DISPLAY is unset)
#   --keep-going          a crashed Deskpad is started again, and the run goes on (normally it ends the run)
#   --out DIR             where the logs go (stress-out/<date-time>)
#
# Random clicks and keys land everywhere: on Shut Down, on Delete in Explorer, on the Run box's Enter. So the run is
# shut in, and nothing it does can reach your computer:
#   - a user and mount namespace of its own (unshare): your home, /tmp, /run/user, /media and /mnt replaced by empty
#     ones, the source tree read-only, only the logs' folder writable
#   - no system bus (no logind, NetworkManager, BlueZ, UDisks, polkit) and a session bus of its own, no PulseAudio
#   - systemctl, loginctl, pkexec, sudo, poweroff, reboot, shutdown and xdg-open replaced by stubs that only write
#     down that they were called (stress-out/.../blocked.log)
#   - the network and Bluetooth tray (it can switch the radios off through /dev/rfkill), the controller service
#     (uinput) and the lock screen not started
# Without unshare (or with unprivileged user namespaces turned off) the run refuses to start; --unsafe-no-sandbox
# runs it anyway, with the rest of the above, in a throwaway HOME.
#
# Exit status: 0 nothing found, 1 the sanitizers reported something, 2 Deskpad crashed or stopped answering,
# 3 the run couldn't be set up.
set -u

here=$(cd "$(dirname "$0")/.." && pwd)
seconds=300 seed=$(date +%s) rate=40 size=1024x768 lang= headless=0 keep_going=0 out= unsafe=0
apps="deskpad-explorer deskpad-control deskpad-notepad deskpad-calc deskpad-taskmgr deskpad-charmap deskpad-paint deskpad-cmd deskpad-write deskpad-sheet deskpad-show deskpad-folio deskpad-fonts deskpad-help"

die() { echo "stress: $*" >&2; exit 3; }

inside=0   # (the second half, run inside the namespace with the options the first half settled: below)
[ "${1:-}" = --inside ] && { inside=1; shift; }
all_args=("$@")
while [ $# -gt 0 ]; do
	case $1 in
	--minutes) seconds=$(( $2 * 60 )); shift ;;
	--seconds) seconds=$2; shift ;;
	--seed) seed=$2; shift ;;
	--rate) rate=$2; shift ;;
	--size) size=$2; shift ;;
	--apps) apps=$2; shift ;;
	--lang) lang=$2; shift ;;
	--headless) headless=1 ;;
	--keep-going) keep_going=1 ;;
	--out) out=$2; shift ;;
	--unsafe-no-sandbox) unsafe=1 ;;
	-h|--help) sed -n '2,/^set -u/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
	*) die "unknown option: $1 (see --help)" ;;
	esac
	shift
done

# ---- the first half: checks, the logs' folder, and into the namespace ----
if [ "$inside" = 0 ]; then
	cd "$here" || die "can't go to $here"
	[ -x ./deskpad ] && [ -x ./xstress ] && [ -x ./deskpadctl ] || die "build first: make SANITIZE=1 all xstress (or: make stress)"
	[ -s .sanitize ] && [ "$(cat .sanitize)" != "" ] ||
		echo "stress: note: this isn't a sanitized build (make SANITIZE=1): only crashes and hangs will show" >&2
	command -v Xephyr >/dev/null || die "Xephyr isn't installed (Arch: xorg-server-xephyr or xlibre-xserver-xephyr)"
	[ -z "${DISPLAY:-}" ] && headless=1
	if [ "$headless" = 1 ]; then command -v Xvfb >/dev/null || die "--headless needs Xvfb"; fi

	out=${out:-stress-out/$(date +%Y%m%d-%H%M%S)}
	mkdir -p "$out/san" || die "can't make $out"
	out=$(cd "$out" && pwd)
	# (your desktop's cookie, for Xephyr's window on it: the copy is what's reachable inside)
	if [ "$headless" = 0 ] && [ -n "${XAUTHORITY:-$HOME/.Xauthority}" ] && [ -r "${XAUTHORITY:-$HOME/.Xauthority}" ]; then
		cp "${XAUTHORITY:-$HOME/.Xauthority}" "$out/.host-xauthority"
	fi
	# free display numbers, chosen here where all of /tmp is seen (Xephyr's, and the headless host's)
	# (and claimed, with this run's process number in /tmp/.deskpad-stress-X<n>: two runs started together would
	# otherwise both find the same number free, and one's Deskpad land on the other's Xephyr. A claim whose run
	# is gone is taken over)
	free_display() {
		local n=$1 claim owner
		while :; do
			claim=/tmp/.deskpad-stress-X$n
			if [ -e "/tmp/.X11-unix/X$n" ] || [ -e "/tmp/.X$n-lock" ] || grep -q "@/tmp/.X11-unix/X$n\$" /proc/net/unix 2>/dev/null; then
				n=$((n + 1)); continue
			fi
			owner=$(cat "$claim" 2>/dev/null)
			if [ -n "$owner" ] && [ "$owner" != $$ ] && kill -0 "$owner" 2>/dev/null; then
				n=$((n + 1)); continue
			fi
			[ -e "$claim" ] && [ "$owner" != $$ ] && rm -f "$claim"
			if [ "$owner" = $$ ] || ! ( set -C; echo $$ > "$claim" ) 2>/dev/null; then
				n=$((n + 1)); continue
			fi
			break
		done
		echo "$n"
	}
	xephyr_dpy=$(free_display 70)
	host_dpy=$(free_display $((xephyr_dpy + 1)))

	export STRESS_HERE=$here STRESS_OUT=$out STRESS_XEPHYR=$xephyr_dpy STRESS_HOSTDPY=$host_dpy \
	       STRESS_UID=$(id -u) STRESS_GID=$(id -g) STRESS_HEADLESS=$headless
	args=(--seconds "$seconds" --seed "$seed" --rate "$rate" --size "$size" --apps "$apps" --out "$out")
	[ -n "$lang" ] && args+=(--lang "$lang")
	[ "$keep_going" = 1 ] && args+=(--keep-going)
	[ "$headless" = 1 ] && args+=(--headless)
	echo "stress: seed $seed, $seconds s, logs in $out"

	if [ "$unsafe" = 1 ]; then
		echo "stress: running WITHOUT the sandbox: random clicks can reach your files and settings" >&2
		export STRESS_SANDBOX=0
		exec "$0" --inside "${args[@]}"
	fi
	command -v unshare >/dev/null || die "unshare (util-linux) is needed for the sandbox (or --unsafe-no-sandbox)"
	export STRESS_SANDBOX=1
	# (as root in a namespace of our own, the mounts are made; then, a second namespace in, back to your own uid)
	exec unshare --user --map-root-user --mount --propagation private "$0" --inside "${args[@]}" ||
		die "unshare failed: are unprivileged user namespaces turned off? (or --unsafe-no-sandbox)"
fi

# ---- the second half, inside ----
[ -n "${STRESS_HERE:-}" ] && [ -n "${STRESS_OUT:-}" ] || die "--inside is the script's own: run tools/stress.sh without it"
here=$STRESS_HERE out=$STRESS_OUT

if [ "${STRESS_SANDBOX:-0}" = 1 ] && [ "$(id -u)" = 0 ] && [ -z "${STRESS_MOUNTED:-}" ]; then
	# the source tree and the logs kept aside while everything around them is covered, then put back
	mount -t tmpfs stress /mnt || die "can't mount in the namespace"
	mkdir -p /mnt/src /mnt/out /mnt/x11
	mount --bind "$here" /mnt/src && mount --bind "$out" /mnt/out || die "can't keep the source tree aside"
	[ -d /tmp/.X11-unix ] && mount --bind /tmp/.X11-unix /mnt/x11
	for d in /home /tmp /var/tmp /run/user /media /run/media /srv; do
		[ -d "$d" ] && mount -t tmpfs -o mode=755 stress "$d"
	done
	[ "$HOME" != / ] && [ -d "$HOME" ] && mount -t tmpfs stress "$HOME" 2>/dev/null   # (a home outside /home)
	chmod 1777 /tmp /var/tmp
	mkdir -p "$here" "$out" /tmp/.X11-unix
	mount --bind /mnt/src "$here" && mount -o remount,bind,ro "$here" || die "can't put the source tree back"
	mount --bind /mnt/out "$out" || die "can't put the logs' folder back"
	mountpoint -q /mnt/x11 && mount --bind /mnt/x11 /tmp/.X11-unix   # (your desktop's socket, for Xephyr)
	chmod 1777 /tmp/.X11-unix 2>/dev/null
	umount -l /mnt/src /mnt/out /mnt/x11 2>/dev/null
	umount -l /mnt 2>/dev/null
	# (what this namespace's root made shows as yours in the next one, which maps your uid onto it)
	export STRESS_MOUNTED=1
	exec unshare --user --map-user="$STRESS_UID" --map-group="$STRESS_GID" "$0" --inside "${all_args[@]}"
fi
cd "$here" || die "can't go to $here"

# a throwaway home and runtime folder, and the menus holding only Deskpad's own programs
work=$(mktemp -d /tmp/deskpad-stress.XXXXXX) || die "no /tmp"
export HOME=$work/home XDG_CONFIG_HOME=$work/home/.config XDG_DATA_HOME=$work/home/.local/share \
       XDG_CACHE_HOME=$work/home/.cache XDG_STATE_HOME=$work/home/.local/state XDG_RUNTIME_DIR=$work/run
mkdir -p "$HOME/Documents" "$XDG_CONFIG_HOME" "$XDG_DATA_HOME" "$XDG_CACHE_HOME" "$XDG_STATE_HOME" "$work/share/applications"
mkdir -p -m 700 "$XDG_RUNTIME_DIR"
printf 'some text\n' > "$HOME/Documents/notes.txt"
mkdir -p "$HOME/Documents/Folder" "$HOME/Desktop"
for d in icons mime themes fonts sounds X11 pixmaps; do
	[ -e "/usr/share/$d" ] && ln -s "/usr/share/$d" "$work/share/$d"
done
cp "$here"/apps/*/deskpad-*.desktop "$here"/daemons/*/deskpad-*.desktop "$work/share/applications/" 2>/dev/null
export XDG_DATA_DIRS=$work/share

# the stubs: what could end the session for real, change the system, or open things outside
stubs=$work/stubs
mkdir -p "$stubs"
for c in systemctl loginctl pkexec sudo doas poweroff reboot shutdown halt xdg-open gio kioclient5 \
         deskpad-connections deskpad-pads deskpad-lock; do
	printf '#!/bin/sh\necho "$(date +%%T) %s $*" >> "%s/blocked.log"\nexit 1\n' "$c" "$out" > "$stubs/$c"
	chmod 755 "$stubs/$c"
done
export PATH=$stubs:$here:/usr/local/bin:/usr/bin:/bin
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=/nonexistent/system_bus_socket PULSE_SERVER=unix:/nonexistent/pulse
unset DBUS_SESSION_BUS_ADDRESS
[ -n "$lang" ] && export LANG=$lang LC_ALL=$lang

# the sanitizers: ASan's and LeakSanitizer's reports in a file for each process (san/asan.<program>.<pid>), a program
# stopped at ASan's first; UBSan's (each spot reported once, the program going on) in the program's own log, as UBSan
# alongside ASan writes to stderr whatever log_path says; leaks checked when each program exits
export ASAN_OPTIONS="log_path=$out/san/asan:log_exe_name=1:detect_leaks=1:exitcode=86:abort_on_error=0:detect_stack_use_after_return=1:strict_string_checks=1:check_initialization_order=1:handle_abort=1"
export UBSAN_OPTIONS="print_stacktrace=1:halt_on_error=0:report_error_type=1"
export LSAN_OPTIONS="suppressions=$here/tools/lsan.supp:print_suppressions=0"

pids_to_kill=()
cleanup() {
	for p in "${pids_to_kill[@]}"; do kill "$p" 2>/dev/null; done
	sleep 0.5
	for p in "${pids_to_kill[@]}"; do kill -9 "$p" 2>/dev/null; done
	rm -rf "$work"
}
trap cleanup EXIT
trap 'echo "stress: stopped"; exit 3' INT TERM

# a session bus of its own (the notifications, the tray, the portal talk on it)
if command -v dbus-daemon >/dev/null; then
	bus=$(dbus-daemon --session --fork --print-address=1 --print-pid=1 --address="unix:path=$XDG_RUNTIME_DIR/bus" 2>/dev/null)
	if [ -n "$bus" ]; then
		export DBUS_SESSION_BUS_ADDRESS=$(echo "$bus" | sed -n 1p)
		pids_to_kill+=("$(echo "$bus" | sed -n 2p)")
	fi
fi

# the X servers: Xephyr, on your desktop or on an Xvfb of its own
if [ "$headless" = 1 ]; then
	Xvfb ":$STRESS_HOSTDPY" -screen 0 "$(echo "$size" | awk -Fx '{print $1+64 "x" $2+64}')x24" -nolisten tcp \
		>"$out/xvfb.log" 2>&1 &
	pids_to_kill+=($!)
	export DISPLAY=":$STRESS_HOSTDPY"
	unset XAUTHORITY
	for _ in $(seq 50); do [ -e "/tmp/.X11-unix/X$STRESS_HOSTDPY" ] && break; sleep 0.1; done
elif [ -r "$out/.host-xauthority" ]; then
	export XAUTHORITY=$out/.host-xauthority
fi
Xephyr ":$STRESS_XEPHYR" -screen "$size" -resizeable -no-host-grab -nolisten tcp -title "Deskpad stress (seed $seed)" \
	>"$out/xephyr.log" 2>&1 &
xephyr=$!
pids_to_kill+=($xephyr)
for _ in $(seq 100); do [ -e "/tmp/.X11-unix/X$STRESS_XEPHYR" ] && break; sleep 0.1; done
[ -e "/tmp/.X11-unix/X$STRESS_XEPHYR" ] || die "Xephyr didn't start (see $out/xephyr.log)"
export DISPLAY=":$STRESS_XEPHYR"
unset XAUTHORITY
rm -f "$out/.host-xauthority"

wm_restarts=0
start_wm() {
	./deskpad >>"$out/deskpad.log" 2>&1 &
	wm=$!
	./xstress --wait-wm 60 || return 1
}
start_wm || die "Deskpad didn't start (see $out/deskpad.log)"
pids_to_kill+=($wm)

declare -A app_pid
start_apps() {
	for a in $apps; do
		if [ -z "${app_pid[$a]:-}" ] || ! kill -0 "${app_pid[$a]}" 2>/dev/null; then
			"./$a" >>"$out/$a.log" 2>&1 &
			app_pid[$a]=$!
		fi
	done
	for t in 1 2; do
		if [ -z "${app_pid[testwin$t]:-}" ] || ! kill -0 "${app_pid[testwin$t]}" 2>/dev/null; then
			./testwin --title "Test window $t" $( [ $t = 2 ] && echo --kind grid ) >>"$out/testwin.log" 2>&1 &
			app_pid[testwin$t]=$!
		fi
	done
}
start_apps

./xstress --seed "$seed" --seconds "$seconds" --rate "$rate" --log "$out/xstress.log" 2>>"$out/xstress.err" &
driver=$!
pids_to_kill+=($driver)

verdict=0
ticks=0
while kill -0 "$driver" 2>/dev/null; do
	sleep 1
	ticks=$((ticks + 1))
	if ! kill -0 "$wm" 2>/dev/null; then
		wait "$wm"; st=$?
		if [ "$st" = 0 ]; then   # (logged off: a click on Log Off got through; a new session)
			echo "$(date +%T) Deskpad ended the session (Log Off): started again" >> "$out/events.log"
		else
			echo "$(date +%T) Deskpad exited with status $st" | tee -a "$out/events.log"
			verdict=2
			[ "$keep_going" = 1 ] || break
		fi
		wm_restarts=$((wm_restarts + 1))
		start_wm || { echo "stress: Deskpad didn't come back" >&2; verdict=2; break; }
		pids_to_kill+=($wm)
	fi
	[ $((ticks % 10)) = 0 ] && start_apps   # (closed by Alt+F4 or a stray click: opened again)
done
if kill -0 "$driver" 2>/dev/null; then
	kill "$driver" 2>/dev/null
else
	wait "$driver"; st=$?
	case $st in
	0) ;;
	3) echo "stress: Xephyr went away" | tee -a "$out/events.log"; verdict=2 ;;
	4) echo "stress: Deskpad stopped answering (no new window framed in 10 s)" | tee -a "$out/events.log"; verdict=2 ;;
	*) echo "stress: xstress exited with $st (see $out/xstress.err)" | tee -a "$out/events.log" ;;
	esac
fi

# the screen as the run left it (ImageMagick's import, when there is one)
shot() { command -v import >/dev/null && import -window root "$out/$1.png" 2>/dev/null; }
shot end

# the end: the session logged off, so every program closes and exits as it should (LeakSanitizer runs then)
if kill -0 "$wm" 2>/dev/null; then
	./deskpadctl end-session logoff
	for _ in $(seq 60); do kill -0 "$wm" 2>/dev/null || break; sleep 0.5; done
	if kill -0 "$wm" 2>/dev/null; then
		shot logoff-refused
		./xstress --list-clients | sed 's/^/    still open (asking to save, most likely): /' >> "$out/events.log"
		echo "stress: a window didn't close when the session was ending: Deskpad told to quit (see logoff-refused.png)" | tee -a "$out/events.log"
		./deskpadctl quit
		sleep 3
	fi
	wait "$wm" 2>/dev/null; st=$?
	[ "$st" != 0 ] && [ "$st" != 127 ] && { echo "stress: Deskpad exited with status $st at the end" | tee -a "$out/events.log"; verdict=2; }
fi
# what's still running (a program asking whether to save what the stress typed into it, most likely) loses its X
# connection when Xephyr goes: Xlib then ends it through exit(), so its leaks are still checked
kill "$xephyr" 2>/dev/null
for _ in $(seq 20); do
	left=0
	for a in "${!app_pid[@]}"; do kill -0 "${app_pid[$a]}" 2>/dev/null && left=1; done
	[ "$left" = 0 ] && break
	sleep 0.5
done
for a in "${!app_pid[@]}"; do   # (and what even that didn't end: made to)
	p=${app_pid[$a]}
	kill -0 "$p" 2>/dev/null && { kill -9 "$p"; echo "$(date +%T) $a ($p) didn't exit when the X server went: killed" >> "$out/events.log"; }
done

# what was found
found=0
summarize() {
	echo "Deskpad stress run: seed $seed, $seconds s at $rate actions/s, screen $size, sandbox $STRESS_SANDBOX"
	echo "Again with: tools/stress.sh --seed $seed --seconds $seconds --rate $rate --size $size${lang:+ --lang $lang}"
	echo "Deskpad started again $wm_restarts time(s)"
	echo
	for f in "$out"/san/*; do
		[ -e "$f" ] || continue
		local asan lsan
		asan=$(grep -c 'ERROR: AddressSanitizer' "$f")
		lsan=$(grep -c 'ERROR: LeakSanitizer' "$f")
		[ $((asan + lsan)) = 0 ] && continue
		found=1
		echo "san/$(basename "$f"): $asan AddressSanitizer, $lsan LeakSanitizer"
		grep -m 3 -E 'ERROR: (Address|Leak)Sanitizer|^SUMMARY' "$f" | sed 's/^/    /'
	done
	local ub
	ub=$(grep -h 'runtime error:' "$out"/*.log 2>/dev/null | sort | uniq -c | sort -rn)
	if [ -n "$ub" ]; then
		found=1
		echo "UBSan (in the programs' logs; each spot once per process):"
		echo "$ub" | sed 's/^/    /'
	fi
	[ "$found" = 0 ] && echo "The sanitizers found nothing."
	if [ -s "$out/blocked.log" ]; then echo; echo "Blocked by the sandbox (stubs called): $(wc -l < "$out/blocked.log")"; fi
	if [ -s "$out/events.log" ]; then echo; echo "Events:"; sed 's/^/    /' "$out/events.log"; fi
}
summarize > "$out/summary.txt"
cat "$out/summary.txt"
[ "$found" = 1 ] && [ "$verdict" = 0 ] && verdict=1
exit "$verdict"
