#!/bin/bash
# make install into a scratch folder, then: everything the source means to ship is there (the wallpapers, tiles
# and their CREDITS, the help, Emoji's data, the translations), every .desktop file's program and icon exist, and make uninstall
# takes away every file install put there; and that missing fonts are said. One line per problem; nothing (exit 0) when all is well.
#   installcheck.sh [BUILD]         (a copy of the source with the programs built already: make; run.sh's is
#                                   $WORK/plain. Not the working tree itself: install is run in it)
W=${WORK:-${TMPDIR:-/tmp}/deskpad-tests-$(id -un)}
R=${1:-$W/plain}
D=$W/instcheck
mkdir -p "$W"; rm -rf "$D"
cd "$R" || exit 2
make -s install DESTDIR=$D PREFIX=/usr SYSCONFDIR=/etc >$W/instcheck.log 2>&1 || { echo "make install failed (see $W/instcheck.log)"; exit 1; }
U=$D/usr
bad=0
say() { echo "$*"; bad=1; }
# (what's shipped from the source tree)
for f in theme/wallpapers/deskpad/*.jpg theme/wallpapers/deskpad/Tiles/*.png theme/wallpapers/deskpad/CREDITS; do
	t=$U/share/deskpad/wallpapers/${f#theme/wallpapers/deskpad/}
	[ -f "$t" ] || say "not installed: $f"
done
[ -f "$U/share/deskpad/logo.png" ] || say "not installed: theme/logo.png"
for f in help/*.txt; do [ -f "$U/share/deskpad/help/${f#help/}" ] || say "not installed: $f"; done
for f in data/emoji/*; do [ -f "$U/share/deskpad/emoji/${f#data/emoji/}" ] || say "not installed: $f"; done
for l in $(sed -n 's/^LANGS = //p' Makefile); do
	[ -f "$U/share/locale/$l/LC_MESSAGES/deskpad.mo" ] || say "not installed: po/$l.mo"
done
# (each .desktop file: its program installed, or one a system has; its icon in Deskpad's theme or hicolor)
for f in $U/share/applications/*.desktop $U/share/xsessions/*.desktop; do
	[ -f "$f" ] || continue
	exe=$(sed -n 's/^Exec=//p' "$f" | head -1 | awk '{print $1}')
	[ "$exe" = env ] && exe=$(sed -n 's/^Exec=//p' "$f" | head -1 | awk '{for(i=2;i<=NF;i++) if ($i !~ /=/) {print $i; exit}}')
	if [ -n "$exe" ] && [ ! -x "$U/bin/$exe" ] && [ ! -x "$D$exe" ] && ! command -v "$exe" >/dev/null; then
		say "$(basename "$f"): Exec $exe isn't installed"
	fi
	icon=$(sed -n 's/^Icon=//p' "$f" | head -1)
	if [ -n "$icon" ] && [ "${icon#/}" = "$icon" ]; then
		find "$U/share/icons/deskpad" "$U/share/icons/hicolor" \( -name "$icon.png" -o -name "$icon.svg" \) 2>/dev/null | grep -q . ||
			say "$(basename "$f"): Icon $icon isn't in Deskpad's icons or hicolor"
	fi
done
# (the Liberation fonts: said when they aren't there, and only then; a package being made hears nothing of them)
F=$W/instcheck.fonts; mkdir -p "$F"
printf '#!/bin/sh\n' > "$F/fc-list"; chmod +x "$F/fc-list"
PATH=$F:$PATH make -s fontcheck 2>&1 | grep -q 'fonts-liberation' || say "make install doesn't say that the Liberation fonts are missing"
printf '#!/bin/sh\necho "/f/LiberationSans-Regular.ttf: Liberation Sans:style=Regular"\n' > "$F/fc-list"
[ -z "$(PATH=$F:$PATH make -s fontcheck 2>&1)" ] || say "make install says that the Liberation fonts are missing when they aren't"
grep -q "Liberation" "$W/instcheck.log" && say "make install speaks of the Liberation fonts to a package being made"
# (uninstall: nothing left but folders)
find $D -type f -o -type l | sort > $W/instcheck.files
make -s uninstall DESTDIR=$D PREFIX=/usr SYSCONFDIR=/etc >>$W/instcheck.log 2>&1 || say "make uninstall failed"
left=$(find $D \( -type f -o -type l \) | sed "s|^$D||")
[ -n "$left" ] && say "left after make uninstall:" && echo "$left" | sed 's/^/  /'
exit $bad
