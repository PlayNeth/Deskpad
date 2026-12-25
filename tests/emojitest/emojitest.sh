#!/bin/bash
# emojitest.sh PROGRAMS: Emoji: its table (table.c, with sanitizers: every one whole, in every skin tone; what words find, in several
# languages), then used (emojitest.py), in a session that's running. WORK is run.sh's work folder. Prints problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
D=$WORK/emojitest P=$1
rm -rf "$D"; mkdir -p "$D" || exit 1
cc -O1 -Wall -Wextra -o "$D/typed" "$T/typed.c" -lX11 2>&1 || exit 1
cc -std=c11 -D_DEFAULT_SOURCE -DDESKPAD_DATADIR='""' -O1 -g -fsanitize=address,undefined -Wall -Wextra -Wno-parentheses -Wno-unused-parameter -I"$R/common" -I"$R/apps/emoji" \
	$(pkg-config --cflags freetype2) "$T/table.c" "$R/apps/emoji/table.c" -o "$D/table" "$P/libdeskpad.so" -Wl,-rpath,"$P" -lX11 2>&1 || exit 1
export DESKPAD_EMOJIDIR=$P/data/emoji ASAN_OPTIONS=detect_leaks=0
find_in() {   # find_in LANG WORD=EMOJI...: only in languages this system has
	local l=$1 want got w; shift
	want=$(printf '%s\n' "$@")
	got=$(LANG=$l.UTF-8 "$D/table" "${@%%=*}" 2>&1 >"$D/said"); w=$?
	[ $w = 3 ] && { echo "there is no color emoji font (noto-fonts-emoji)"; exit 0; }
	[ $w = 0 ] || echo "the table in $l: ended with $w"
	cat "$D/said"
	[ "$got" = "$want" ] || diff <(echo "$want") <(echo "$got") | sed "s/^/$l: /"
}
find_in en_US 'red heart=❤️' 'cat=🐈' 'pizza=🍕' 'thumbs up=👍' 'brazil=🇧🇷' 'keycap 1=1️⃣'
find_in pt_BR 'coracao vermelho=❤️' 'coração vermelho=❤️' 'Gato=🐈' 'maçã vermelha=🍎' 'maca vermelha=🍎' 'pizza=🍕' 'thumbs up=👍' 'xyzxyz='
python3 "$T/emojitest.py" "$P" "$D"
