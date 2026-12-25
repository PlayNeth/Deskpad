#!/bin/bash
# cleantest.sh: Disk Cleanup and pacman's downloaded packages, on a made-up system in WORK: what the window counts (with
# sanitizers) is what the helper deletes, that and nothing else; and neither touches anything while pacman is at work. Prints
# problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
W=$WORK/cleantest
rm -rf "$W"; mkdir -p "$W" || exit 1
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/apps/cleanup" "$T/old.c" "$R/apps/cleanup/pkgcache.c" -o "$W/old" 2>&1 || exit 1
# (the helper itself, but for whose /var and /proc it is)
sed "s|/var/|$W/var/|g; s|/proc/|$W/proc/|g" "$R/data/deskpad-cleanup-helper" > "$W/helper"
L=$W/var/lib/pacman/local C=$W/var/cache/pacman/pkg P=$W/proc

# what goes, and what stays
gone=(foo-1.0-1-x86_64.pkg.tar.zst foo-1.0-1-x86_64.pkg.tar.zst.sig foo-bar-2:3.1-4-any.pkg.tar.xz "with space-1-1-any.pkg.tar.zst")
left=(download-aB3xYz download-000000)
stays=(foo-1.1-1-x86_64.pkg.tar.zst foo-1.1-1-x86_64.pkg.tar.zst.sig foo-bar-2:3.2-1-any.pkg.tar.zst nodash.pkg.tar.zst notes.txt)
kept_dirs=(download-abcde download-abcdefg download-ab_def mine download-)
make_it() {
	rm -rf "$W/var" "$P" "$W/outside"
	mkdir -p "$L"/{foo-1.1-1,foo-bar-2:3.2-1} "$C" "$P"/{1,42,self} "$W/outside"
	echo systemd > "$P/1/comm"; echo pacman-key > "$P/42/comm"; echo pacman > "$P/self/comm"
	echo keep > "$W/outside/file"
	for f in "${gone[@]}" "${stays[@]}"; do echo x > "$C/$f"; done
	for d in "${left[@]}" "${kept_dirs[@]}"; do mkdir "$C/$d"; echo x > "$C/$d/bar-1-1-any.pkg.tar.zst.part"; done
	mkdir "$C/${left[0]}/deeper"
	echo x > "$C/download-aFile1"
	ln -s "$W/outside" "$C/download-LinkTo"
	ln -s "$W/outside/file" "$C/link-1-1-any.pkg.tar.zst"
}
listing() { (cd "$C" && find . -mindepth 1 -maxdepth 1 -printf '%f\n' | sort); }

make_it
before=$(listing)
counted=$("$W/old" "$C" "$L" "$P" 2>&1 | sort)
should=$(printf '%s\n' "${gone[@]}" "${left[@]}" | sort)
[ "$counted" = "$should" ] || echo "counted: $(echo "$counted" | tr '\n' ' '), not $(echo "$should" | tr '\n' ' ')"
sh "$W/helper" packages 2>&1 || echo "the helper: ended with an error"
deleted=$(comm -23 <(echo "$before") <(listing))
[ "$deleted" = "$counted" ] || echo "deleted: $(echo "$deleted" | tr '\n' ' '), not what was counted"
[ "$(cat "$W/outside/file" 2>&1)" = keep ] || echo "something outside the cache was deleted, through a link"
[ -z "$("$W/old" "$C" "$L" "$P" 2>&1)" ] || echo "something is still counted after it was cleaned"
sh "$W/helper" packages 2>&1 || echo "the helper, nothing to do: ended with an error"

for how in lock running; do
	make_it
	before=$(listing)
	if [ $how = lock ]; then : > "$L/../db.lck"; else mkdir "$P/77"; echo pacman > "$P/77/comm"; fi
	[ "$("$W/old" "$C" "$L" "$P" 2>&1)" = busy ] || echo "pacman at work ($how): packages are counted"
	out=$(sh "$W/helper" packages 2>&1) && echo "pacman at work ($how): the helper says all went well"
	case $out in *"pacman is running"*) ;; *) echo "pacman at work ($how): the helper says: $out";; esac
	[ "$(listing)" = "$before" ] || echo "pacman at work ($how): something was deleted"
done
# (no pacman on this system)
rm -rf "$W/var"
sh "$W/helper" packages 2>&1 || echo "the helper, without pacman: ended with an error"
exit 0
