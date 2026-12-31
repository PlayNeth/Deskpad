#!/bin/bash
# ntfstest.sh BUILD: NTFS volumes defragmented and optimized by what Disk Defragmenter runs (deskpad-defrag-helper and
# deskpad-udefrag), on volumes in files, made here (ntfsvol.c), as an ordinary user: with a checksum of every file, stream,
# name and time before and after, and the whole volume looked over as chkdsk does. In every mode and one after another, with
# several cluster sizes and nearly full; told to stop, killed, not listened to, with the power cut at any writing (and the
# last of them not on the disk yet), with a disk that fails and with no memory; the MFT in pieces, and files at its end; and volumes it mustn't touch, among them
# damaged ones, which must be told from sound ones. NTFSTEST_RUNS: how many of each of the unlucky ones (6). Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
B=${1:-$R}
N=${NTFSTEST_RUNS:-6}
W=$WORK/ntfstest
rm -rf "${W:?}"; mkdir -p "$W" || exit 1
cd "$W" || exit 1
${CC:-cc} -O2 -Wall -Wextra -Wno-unused-parameter -o ntfsvol "$T/ntfsvol.c" -lntfs-3g || exit 1
${CC:-cc} -O2 -Wall -Wextra -shared -fPIC -o faults.so "$T/faults.c" -ldl || exit 1
# (the helper itself, but for the volumes being files)
sed 's/\[ -b /[ -f /' "$B/data/deskpad-defrag-helper" > helper; chmod +x helper
cp "$B/deskpad-udefrag" . || exit 1
sed 's|^    case $arg in /dev/\*) ;; .*||' -i helper
RANDOM=${NTFSTEST_SEED:-$$}; seed=$RANDOM
say() { echo "$*"; }

new() {   # new MB CLUSTER[/SECTOR] WHAT [ARGUMENT...]: v.img, with what ntfsvol's WHAT puts on it, and a list of that in v.list
	local size=$1 cl=$2 what=$3; shift 3
	rm -f v.img; truncate -s "${size}M" v.img
	mkntfs -F -Q -q -c "${cl%/*}" -s "$(case $cl in */*) echo "${cl#*/}";; *) echo 512;; esac)" v.img > mk.log 2>&1 || { say "mkntfs: $(tail -n 1 mk.log)"; return 1; }
	./ntfsvol "$what" v.img "$@" && ./ntfsvol check v.img || return 1
	./ntfsvol list v.img | sort > v.list
	! grep -q "it can't be" v.list || { say "the volume isn't what it should be"; return 1; }
}
volume() {   # volume MB FREE CLUSTER[/SECTOR]: one with files of every kind on it
	new "$1" "$3" fill "$seed" "$2" || return 1
	[ "$(wc -l < v.list)" -gt 3000 ] || { say "the volume isn't what it should be"; return 1; }
}
again() { cp --sparse=always v.img w.img; }
whole() {   # whole WHAT [ALLOWED]: nothing on w.img has changed, and it holds together, but for ALLOWED (a pattern)
	local p
	p=$(./ntfsvol check w.img | grep -v "${2:-^$}" | head -n 3)
	[ -z "$p" ] || say "$1: $p"
	p=$(./ntfsvol list w.img | sort | diff v.list - | grep '^[<>]' | head -n 3 | cut -c1-200)
	[ -z "$p" ] || say "$1: what's on it isn't the same: $p"
}
left() { sed -n 's/^D \([0-9]*\) .*/\1/p' "$1"; }

# every mode, and one after another
while read -r mb free cluster modes; do
	volume "$mb" "$free" "$cluster" || continue
	again
	was=$(./deskpad-udefrag analyze w.img | sed -n 's/^D \([0-9]*\) .*/\1/p')
	cmp -s v.img w.img || say "analyzing changed the volume"
	for m in $modes; do
		./helper ntfs "$W/w.img" "$m" > out 2>&1; rc=$?
		[ $rc = 0 ] || [ "$rc $free" = "5 1" ] || say "$m ($mb MB, clusters of $cluster, seed $seed) ends with $rc: $(tail -n 1 out)"
		whole "$m ($mb MB, clusters of $cluster, seed $seed)"
		case $m in defrag|quick|full)
			# (all of them but one or two, where the room's in too small pieces, or none)
			[ "$(left out)" -le $([ $m = full ] && echo 2 || echo $((was + (free == 1 ? 3 : 0)))) ] || say "$m (clusters of $cluster, seed $seed): $was files were in pieces, and $(left out) are";;
		esac
	done
done <<-'EOF'
	120 20 4096 defrag quick mft
	120 40 4096 full mft
	120 20 4096 mft full
	120 15 2048 quick full
	120 20 512 full defrag
	160 20 65536 defrag full
	120 20 4096/4096 quick full mft
	110 1 4096 mft defrag quick
EOF

# files in pieces near the MFT's end, with free records before them
for ((i = 0; i < 6 + N * 2; i++)); do
	new 30 4096 late $((seed + i)) || continue
	for m in defrag full; do
		again
		./helper ntfs "$W/w.img" $m > out 2>&1; rc=$?
		[ $rc$(left out) = 00 ] || say "$m of files near the MFT's end (seed $((seed + i))) ends with $rc: $(tail -n 1 out)"
		whole "$m of files near the MFT's end (seed $((seed + i)))"
	done
done
# no room to move anything to: that must be said
./ntfsvol stuff v.img && ./ntfsvol list v.img | sort > v.list
for m in defrag quick full; do
	again
	./helper ntfs "$W/w.img" $m > out 2>&1; rc=$?
	[ $rc = 5 ] || say "$m with no room ends with $rc: $(tail -n 1 out)"
	whole "$m with no room"
done
# a folder whose own map has clusters, and the MFT itself in pieces
for what in crowd scatter; do
	new $([ $what = crowd ] && echo 80 || echo 40) 4096 $what || continue
	for m in defrag quick full mft; do
		again
		./helper ntfs "$W/w.img" $m > out 2>&1 || say "$m ($what) ends with $?: $(tail -n 1 out)"
		whole "$m ($what)"
	done
	p=$(./ntfsvol pieces w.img '/$MFT')
	[ "${p% *}" -le 2 ] || say "($what) the MFT's still in ${p% *} pieces"
done
# a hole just as long as the place its file goes to is far (found out with one of another length)
if new 30 4096 hole 1000; then
	again; ./helper ntfs "$W/w.img" defrag > out 2>&1
	p=$(./ntfsvol pieces w.img /holey)
	new 30 4096 hole $((${p#* } + 1)) && { again; ./helper ntfs "$W/w.img" defrag > out 2>&1 || say "a hole: it ends with $?"; whole "a hole as long as its file's place"; }
fi

# the unlucky ones. Killed or cut off, some space may stay taken by nobody. Cut off while the volume's log is emptied, which
# ntfs-3g's library does as it opens any volume, or between the MFT's own record and its copy, ntfs-3g won't open it till
# it's mended, as it's always been (ntfsfix, chkdsk): everything must be there then
volume 120 20 4096 || exit 1
secs() { python3 -c "import random; print(random.uniform(0.01, $1))"; }
for m in defrag quick full; do
	for ((i = 0; i < N; i++)); do
		for sig in INT KILL; do
			again
			{ ./deskpad-udefrag $m w.img > /dev/null & p=$!   # (the shell tells of what's killed)
			sleep "$(secs 0.6)"; kill -$sig $p; wait $p; rc=$?; } 2> /dev/null
			case $sig$rc in INT0|INT4) whole "$m told to stop";; KILL0|KILL137) whole "$m killed" "are nobody's$";;
			*) say "$m, sent $sig, ends with $rc";; esac
		done
		for all in "" 1; do
			again
			n=$(python3 -c "import random; print(int(2 ** random.uniform(0, 10)))")
			env ${all:+FAIL_ALL=1} FAIL_WRITE=$n LD_PRELOAD=./faults.so ./deskpad-udefrag $m w.img > out 2>&1; rc=$?
			[ $rc -le 1 ] || say "$m, with write $n${all:+ and all after it} failing, ends with $rc"
			if [ $rc = 1 ] && ! ./ntfsvol check w.img > ck && grep -q "it can't be opened" ck; then
				[ -n "$all" ] || say "$m, with write $n failing: $(cat ck)"
				ntfsfix w.img > /dev/null 2>&1
			fi
			whole "$m, with write $n${all:+ and all after it} failing" "are nobody's$"
		done
		for ((k = 0; k < 4; k++)); do
			again
			n=$(python3 -c "import random; print(int(2 ** random.uniform(1, 10)))")
			CUT=$n LOSE=$((i * 4 + k)) LD_PRELOAD=./faults.so ./deskpad-udefrag $m w.img > out 2>&1; rc=$?
			case $rc in 0|137) ;; *) say "$m, with the power cut at write $n, ends with $rc";; esac
			./ntfsvol check w.img | grep -q "it can't be opened" && ntfsfix w.img > /dev/null 2>&1
			whole "$m, with the power cut at write $n (seed $seed, $((i * 4 + k)))" "are nobody's$"
		done
		again
		n=$(python3 -c "import random; print(int(2 ** random.uniform(0, 15)))")
		FAIL_MALLOC=$n LD_PRELOAD=./faults.so ./deskpad-udefrag $m w.img > out 2>&1; rc=$?
		[ $rc -le 5 ] || say "$m, with no memory at request $n, ends with $rc"
		whole "$m, with no memory at request $n" "are nobody's$"
	done
done
# (every write failing from the first of a file's: it must be said)
again
FAIL_ALL=1 FAIL_WRITE=12 LD_PRELOAD=./faults.so ./helper ntfs "$W/w.img" full > out 2>&1 && say "a disk that takes nothing is told as done"
# (no memory for what a file is copied through: it isn't copied, and mustn't be taken as if it was)
again
FAIL_SIZE=32768 LD_PRELOAD=./faults.so ./helper ntfs "$W/w.img" full > out 2>&1 && say "files copied through no memory are told as done"
whole "with no memory to copy through" "are nobody's$"
# (Stop: whoever listens goes away, and it isn't told)
again
{ ./helper ntfs "$W/w.img" full 2> /dev/null; echo $? > ended; } | head -n 3 > /dev/null
[ "$(cat ended)" = 4 ] || say "with nobody listening it ends with $(cat ended)"
whole "with nobody listening"

# what it mustn't touch
refused() {   # refused WHAT MODE: w.img
	local rc
	cp --sparse=always w.img x.img
	./helper ntfs "$W/w.img" "$2" > out 2>&1; rc=$?
	[ $rc = "${3:-3}" ] || say "$1 ends with $rc: $(tail -n 1 out)"
	cmp -s w.img x.img || say "$1 was changed"
}
for how in dirty asleep crossed; do again; ./ntfsvol mark w.img $how; for m in defrag full mft; do refused "a volume that's $how" $m; done; done
again; refused "a mode that there isn't" --help 1
head -c 5000000 /dev/zero > w.img; refused "what isn't NTFS" defrag 1
again; dd if=/dev/urandom of=w.img bs=4096 seek=4 count=64 conv=notrunc 2> /dev/null; ./helper ntfs "$W/w.img" full > out 2>&1 && say "a volume whose MFT is lost is told as done"
# (damaged anywhere: it's refused or done, or it fails, and that soon. What becomes of the files on one isn't to be known)
for ((i = 0; i < N * 10; i++)); do
	again; python3 "$T/damage.py" w.img $((seed * 100 + i))
	m=$(set -- analyze defrag quick full mft; shift $((i % 5)); echo "$1")
	timeout 120 ./deskpad-udefrag "$m" w.img > out 2>&1; rc=$?
	case $rc in 0|1|3|5) ;; *) say "$m of a damaged volume (seed $((seed * 100 + i))) ends with $rc: $(tail -n 1 out)";; esac
	grep -m 1 "Sanitizer\|runtime error" out
done
[ "$(./deskpad-udefrag 2>&1; echo $?)" = "usage: deskpad-udefrag analyze|defrag|quick|full|mft DEVICE
2" ] || say "used wrongly, it doesn't end with 2 (Disk Defragmenter asks it that way whether it's there)"
rm -f ./*.img
exit 0
