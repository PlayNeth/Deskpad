#!/bin/bash
# defragtest.sh: an NTFS volume's defragmenting, with a pretend udefrag that ends as the real one does: well, with 0 for a
# volume it won't touch, crashed, or stopped by who was listening. What the helper tells Disk Defragmenter must be true, and
# Stop must reach udefrag as Ctrl+C does (killed, it could be halfway through a move). Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
W=$WORK/defragtest
rm -rf "$W"; mkdir -p "$W/bin" "$W/tmp" || exit 1
# (the helper itself, but for the programs that come first, the volume, which isn't one, and what's mounted)
sed "s|^PATH=|PATH=$W/bin:|; s|\[ -b |[ -c |g; s|/proc/self/mounts|/dev/null|" "$R/data/deskpad-defrag-helper" > "$W/helper"
printf '#!/bin/sh\necho ntfs\n' > "$W/bin/blkid"
cat > "$W/bin/udefrag" <<-'EOF'
	#!/bin/bash
	W=$(dirname "$(dirname "$0")")
	echo "$*" > "$W/args"
	printf 'UltraDefrag, with no warranty\n\nthe volume\n'
	case $(cat "$W/how") in
	well) printf 'the volume: defrag:    50.00%% complete\rthe volume: defrag:   100.00%% complete, fragmented/total = 0/6100\n';;
	refused) echo 'Cannot process volume the volume';;
	crash) kill -SEGV $$;;
long) exec python3 - "$W/ended" <<-'PY'
	import signal, sys, time
	def ends(how):
	    open(sys.argv[1], 'w').write(how), sys.exit(1)
	signal.signal(signal.SIGINT, lambda *a: ends('INT')), signal.signal(signal.SIGTERM, lambda *a: ends('TERM'))
	for i in range(400):
	    try:
	        print('moving', i, flush=True)
	    except BrokenPipeError:
	        pass
	    time.sleep(0.05)
	ends('its end')
	PY
	;;
	esac
	exit 0
EOF
chmod +x "$W/helper" "$W/bin"/*
try() {   # what it does, the mode, whether it's to be told as done, what must be heard
	echo "$1" > "$W/how"
	said=$(TMPDIR=$W/tmp "$W/helper" ntfs /dev/null $2 2>&1); rc=$?
	[ $((rc == 0)) = "$3" ] || echo "udefrag that ends $1 ($2): the helper ends with $rc"
	case $said in *"$4"*) ;; *) echo "udefrag that ends $1 ($2): '$4' isn't heard, but: $said";; esac
	[ -z "$(ls -A "$W/tmp")" ] || echo "udefrag that ends $1: left behind: $(ls -A "$W/tmp")"
}
for m in defrag:-- "quick:--quick-optimize --" "full:-o --"; do   # (it has no -q on Linux: that would be a plain defragmenting)
	try well ${m%%:*} 1 "100.00% complete"
	case $(cat "$W/args") in "${m#*:} "*) ;; *) echo "${m%%:*} is asked for with: $(cat "$W/args")";; esac
done
try refused defrag 0 "Cannot process volume"
try crash defrag 0 "UltraDefrag"
# (Stop: whoever listens goes away)
echo long > "$W/how"
TMPDIR=$W/tmp timeout 15 "$W/helper" ntfs /dev/null full 2> /dev/null | head -n 5 > /dev/null
for ((i = 0; i < 50; i++)); do [ -s "$W/ended" ] && break; sleep 0.1; done
[ "$(cat "$W/ended" 2> /dev/null)" = INT ] || echo "stopped, udefrag ended by: $(cat "$W/ended" 2> /dev/null || echo "nothing it could tell of")"
exit 0
