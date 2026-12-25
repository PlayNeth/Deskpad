#!/bin/bash
# libtest.sh: the library most programs share (libdeskpad.so), tested hard: libtest.c drives it (linked with the sanitized
# build's), libtest.py has the programs with it broken, replaced and shared by many. Run by run.sh in the session; WORK is its
# work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
D=$WORK/libtest
F=$(pkg-config --cflags --libs x11 xrender xext freetype2 fontconfig harfbuzz) || { echo "the libraries' headers aren't there"; exit 1; }
rm -rf "$D"; mkdir -p "$D/files" || exit 1
unset LD_LIBRARY_PATH
for b in asan plain; do
	s=; [ $b = asan ] && s="-fsanitize=address,undefined -fno-omit-frame-pointer"
	${CC:-gcc} -std=gnu11 -O1 -g -Wall -Wextra $s -I"$WORK/$b/common" "$T/libtest.c" -o "$D/libtest-$b" -L"$WORK/$b" -ldeskpad -Wl,-rpath,"$WORK/$b" $F -lm -ldl 2>&1 || exit 1
done
# (fontconfig keeps a few things of its own to the end; the sounds of messages find no sound server here)
echo "leak:libfontconfig" > "$D/leaks"
export LSAN_OPTIONS=suppressions=$D/leaks:print_suppressions=0 UBSAN_OPTIONS=print_stacktrace=1
run() { timeout 300 "$@" 2>&1 | grep -v 'Connection failure\|pa_context_connect\|^$' | head -60; [ ${PIPESTATUS[0]} = 0 ] || echo "$(basename "$1") ${*:2}: ended with an error"; }
for i in 1 2 3; do run "$D/libtest-asan" files "$D/files" 400 $i; done
exec 3< <(exec "${XSERVER:-Xvfb}" -displayfd 1 -screen 0 1024x768x24 -nolisten tcp -noreset 2>/dev/null)
X=$!
read -r -t 20 n <&3 || { echo "the X server didn't start"; exit 1; }
trap 'kill $X' EXIT
for i in 1 2 3 4 5 6; do DISPLAY=:$n LANG=$([ $((i % 2)) = 0 ] && echo pt_BR.UTF-8 || echo ar_EG.UTF-8) run "$D/libtest-asan" windows 1500 $i; done
for i in 7 8 9; do DISPLAY=:$n run "$D/libtest-plain" windows 8000 $i; done
DISPLAY=:$n run "$D/libtest-plain" commands 200
python3 "$T/libtest.py" "$WORK/plain" "$WORK/inst" "$D" "${XSERVER:-Xvfb}"
