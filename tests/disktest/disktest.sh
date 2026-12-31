#!/bin/bash
# disktest.sh BUILD [disktest.py's options]: Disk Management (apps/disks, driven by drive.c) put to work on scratch disks by
# disktest.py, which says how, twice over. DISKTEST_SEED: the first one's seed; DISKTEST_STEPS: how many things are done in
# each (100). Prints problems only.
#   sudo WORK=/tmp/x DISPLAY=:N disktest.sh BUILD --real     on loop devices, with UDisks itself
T=$(dirname "$(readlink -f "$0")")
B=$(readlink -f "$1"); shift
W=$WORK/disktest.build
mkdir -p "$W" || exit 1
PATH=$PATH:/usr/sbin:/sbin
CC=${CC:-cc}
F="-std=gnu11 -O1 -g -Wall -Wextra -Wno-unused-parameter"
$CC $F -I"$B/common" -I"$B/apps/disks" -DDISKS_MAIN="\"$B/apps/disks/main.c\"" $(pkg-config --cflags x11 freetype2 libsystemd) -o "$W/drive" "$T/drive.c" \
	"$B/apps/disks/ud.o" "$B/apps/disks/smart.o" "$B/common/bus.o" "$B/common/job.o" -L"$B" -ldeskpad -Wl,-rpath,"$B" $(pkg-config --libs x11 libsystemd) -lm &&
	$CC $F -o "$W/diskd" "$T/diskd.c" $(pkg-config --cflags --libs libsystemd) || { echo "it didn't build"; exit 1; }
seed=${DISKTEST_SEED:-$((RANDOM * 32768 + RANDOM))}
for s in "$seed" $((seed + 1)); do
	python3 "$T/disktest.py" "$W/drive" "$W/diskd" --steps "${DISKTEST_STEPS:-100}" --seed "$s" "$@"
done
exit 0
