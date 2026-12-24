#!/bin/bash
# the proofing tools: the grammar client's reading of answers (grammartest.c: samples kept there, no server) and the
# spelling (spelltest.c: Enchant, with the pt_BR and en_US dictionaries), under ASan. Prints problems only.
#   proof.sh [BUILD]        BUILD: a copy of the source built already (its common/*.o are linked in; run.sh's is
#                           $WORK/plain); needs a display
D=$(dirname "$(readlink -f "$0")")
cd "${1:-${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}/plain}" || exit 2
SF="-std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter -Icommon -DDESKPAD_LIBDIR=\"x\" -DLOCALEDIR=\"y\" -DDESKPAD_DATADIR=\"z\""
T=$(mktemp -d); rc=0
b(){ OUT=$1; shift; 
gcc -g -O1 -fsanitize=address,undefined $SF $(pkg-config --cflags x11 freetype2 harfbuzz fribidi xrender) "$@" $(ls common/*.o | grep -E "/(draw|font|icons|config|sys|ui|ui_draw|ui_list|ui_edit|ui_scroll|ui_drop|ui_menu|ui_keys|ui_input|ui_dialog|i18n|mime|folderopts|openwith|input|autostart|pads|hotkeys|image|monitors|evsound|browse|browse_bars|browse_list|browse_ops|browse_tree|toolband|effects|clip|recent|fontpref).o") $(pkg-config --libs x11 xrender xext xi xrandr xcomposite xdamage xfixes fontconfig freetype2 harfbuzz fribidi libpng libjpeg) -lm -o $OUT
}
export HOME=$T XDG_CONFIG_HOME=$T/c ASAN_OPTIONS=detect_leaks=0 LANG=pt_BR.UTF-8 ; mkdir -p $T/c/deskpad; printf '[spelling]\nlanguages = pt_BR en_US\n' > $T/c/deskpad/spelling.conf
b $T/g $D/grammartest.c common/spell.c && timeout 300 $T/g | grep -q "grammar ok" || { echo "grammar test failed"; rc=1; }
b $T/s $D/spelltest.c common/spell.c && timeout 300 $T/s > $T/o 2>&1; grep -q "fuzz ok" $T/o && ! grep -q "CRITICAL\|runtime error" $T/o && grep -q "<guardachuva> guarda-chuva" $T/o || { echo "spelling test failed"; rc=1; }
rm -rf $T; exit $rc
