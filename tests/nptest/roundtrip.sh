#!/bin/bash
# Notepad's files round trip (roundtrip.c): built against Notepad's own file.c and text.c, with files made by
# Python in each encoding and line ending. One line per problem; nothing (exit 0) when all is well.
#   roundtrip.sh [REPO]
T=$(dirname "$(readlink -f "$0")")
R=${1:-$(dirname "$(dirname "$T")")}
W=${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}
D=$W/np-rt-files
rm -rf $D && mkdir -p $D
python3 - "$D" <<'E'
import sys, os
d = sys.argv[1]
text = "Olá, mundo! café\n\tsegunda linha\n\núltima"
for enc, name, bom in (("utf-8", "utf8", b""), ("utf-8", "utf8bom", b"\xef\xbb\xbf"), ("utf-16-le", "utf16le", b"\xff\xfe"),
                       ("utf-16-be", "utf16be", b"\xfe\xff"), ("cp1252", "cp1252", b"")):
    for eol, en in (("\r\n", "crlf"), ("\n", "lf"), ("\r", "cr")):
        for last_nl in (0, 1):
            s = text.replace("\n", eol) + (eol if last_nl else "")
            open(os.path.join(d, f"{name}-{en}-{last_nl}.txt"), "wb").write(bom + s.encode(enc))
open(os.path.join(d, "empty.txt"), "wb").write(b"")
open(os.path.join(d, "ascii-lf.txt"), "wb").write(b"plain ascii\nonly\n")
E
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -I"$R/apps/notepad" -I"$R/common" $(pkg-config --cflags xft x11) \
   -o $W/np-roundtrip "$T/roundtrip.c" "$R/apps/notepad/file.c" "$R/apps/notepad/text.c" "$R/common/textenc.c" "$R/common/i18n.c" "$R/common/config.c" \
   $(pkg-config --libs xft x11) 2>$W/np-roundtrip.log || { echo "roundtrip didn't build (see $W/np-roundtrip.log)"; exit 1; }
ASAN_OPTIONS=detect_leaks=0 $W/np-roundtrip $D $D/*.txt
rc=$?
# (and which of the document's commands may be run to ask their version)
cc -std=gnu11 -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/apps/notepad" -I"$R/common" -o $W/np-tooltest "$T/tooltest.c" && $W/np-tooltest || rc=1
exit $rc
