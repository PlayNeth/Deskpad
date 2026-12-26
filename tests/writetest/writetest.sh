#!/bin/bash
# Write's reading and saving of .docx, .odt and rich text (writetest.py makes the documents), and a chart of Deskpad Works',
# with the sanitized build's own objects. In a session (it asks for the display's fonts). Problems only.
#   writetest.sh SOURCE ASAN-BUILD
D=$(dirname "$(readlink -f "$0")")
R=$(realpath "$1") B=$(realpath "$2")
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
gcc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-unused-parameter -Wno-format-truncation \
	-I"$R/common" $(pkg-config --cflags freetype2 fribidi) "$D/writetest.c" \
	$(ls "$B"/apps/write/*.o "$B"/apps/works/*.o "$B"/apps/show/{geom,paint,node,art,odg}.o "$B"/common/{zip,xml,spell,grammar,job}.o 2>/dev/null |
		grep -v '/write/\(main\|boxes\|view\|edit\|cmds\|tables\|drawn\)\.o') "$B/apps/sheet/numfmt.o" \
	-o "$T/writetest" -L"$B" -ldeskpad -Wl,-rpath,"$B" -Wl,--gc-sections \
	$(pkg-config --libs x11 xrender fontconfig freetype2 harfbuzz harfbuzz-subset fribidi libpng libjpeg) -lz -ldl -pthread -lm 2>&1 | grep -E 'error|warning|undefined' | head -20
[ -x "$T/writetest" ] || exit 1
export ASAN_OPTIONS=detect_leaks=0
python3 -P "$D/writetest.py" "$T/writetest" "$T"
