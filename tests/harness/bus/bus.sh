# source me (run.sh does, for BUS=1). bus_start: the private system bus and session bus at the addresses
# harness/env.sh gives, and on the system one the fake services (logind and power profiles, UDisks2, timedated,
# UPower), built here from their sources; bus_stop: all of them ended (by the process numbers kept in BUSPIDS)
BUSDIR=$(dirname "$(readlink -f "${BASH_SOURCE[0]}")")
BUSPIDS=
bus_start() {
	local t n s pkg
	mkdir -p "$WORK/bus" "$WORK/run"
	pkg-config --exists libsystemd || { echo "bus.sh: libsystemd's headers aren't here"; return 1; }
	for s in fakebus fakeudisks faketime fakeupower; do
		[ "$WORK/bus/$s" -nt "$BUSDIR/$s.c" ] || cc -O1 -g -o "$WORK/bus/$s" "$BUSDIR/$s.c" $(pkg-config --cflags --libs libsystemd) || return 1
	done
	for t in system:bus session:sbus; do
		n=${t#*:}; rm -f "$WORK/run/$n"
		sed "s|@TYPE@|${t%%:*}|; s|@SOCK@|$WORK/run/$n|" "$BUSDIR/bus.conf.in" > "$WORK/bus/$n.conf"
		dbus-daemon --config-file="$WORK/bus/$n.conf" --nofork --nopidfile > "$WORK/bus/$n.log" 2>&1 &
		BUSPIDS="$BUSPIDS $!"
	done
	sleep 0.5
	for s in fakebus fakeudisks faketime fakeupower; do
		FAKE_RUN=$WORK/run DBUS_SYSTEM_BUS_ADDRESS=unix:path=$WORK/run/bus "$WORK/bus/$s" > "$WORK/bus/$s.log" 2>&1 &
		BUSPIDS="$BUSPIDS $!"
		sleep 0.2
	done
}
bus_stop() {
	local p
	for p in $BUSPIDS; do kill $p 2>/dev/null; done
	BUSPIDS=
}
