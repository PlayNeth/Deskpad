#!/bin/bash
# cleantest.sh: Disk Cleanup and pacman's downloaded packages, on a made-up system in WORK: what the window counts (with
# sanitizers) is what the helper deletes, that and nothing else; Add/Remove Programs' Clean Cache takes the folders downloads
# leave behind, and then has paccache (or pacman) do the rest; and none touches anything while pacman is at work. Prints
# problems only.
T=$(dirname "$(readlink -f "$0")")
R=$(dirname "$(dirname "$T")")
W=$WORK/cleantest
rm -rf "$W"; mkdir -p "$W" || exit 1
cc -std=c11 -D_DEFAULT_SOURCE -O1 -g -fsanitize=address,undefined -Wall -Wextra -I"$R/common" "$T/old.c" "$R/common/pkgcache.c" -o "$W/old" 2>&1 || exit 1
# (the helpers themselves, but for whose /var and /proc it is, and whose programs come first)
mkdir -p "$W/lib" "$W/bin"
for h in cleanup packages; do
	sed "s|/var/|$W/var/|g; s|/proc/|$W/proc/|g; s|^PATH=|PATH=$W/bin:|" "$R/data/deskpad-$h-helper" > "$W/lib/deskpad-$h-helper"
	chmod +x "$W/lib/deskpad-$h-helper"
done
helper=$W/lib/deskpad-cleanup-helper packages=$W/lib/deskpad-packages-helper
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
counted=$("$W/old" "$C" "$L" "$P" 2>"$W/said" | sort)
should=$(printf '%s\n' "${gone[@]}" "${left[@]}" | sort)
[ "$(cat "$W/said")" = ${#left[@]} ] || echo "folders counted: $(cat "$W/said"), not ${#left[@]}"
[ "$counted" = "$should" ] || echo "counted: $(echo "$counted" | tr '\n' ' '), not $(echo "$should" | tr '\n' ' ')"
"$helper" packages 2>&1 || echo "the helper: ended with an error"
deleted=$(comm -23 <(echo "$before") <(listing))
[ "$deleted" = "$counted" ] || echo "deleted: $(echo "$deleted" | tr '\n' ' '), not what was counted"
[ "$(cat "$W/outside/file" 2>&1)" = keep ] || echo "something outside the cache was deleted, through a link"
[ -z "$("$W/old" "$C" "$L" "$P" 2>"$W/said")" ] || echo "something is still counted after it was cleaned"
"$helper" packages 2>&1 || echo "the helper, nothing to do: ended with an error"

for how in lock running; do
	make_it
	before=$(listing)
	if [ $how = lock ]; then : > "$L/../db.lck"; else mkdir "$P/77"; echo pacman > "$P/77/comm"; fi
	[ "$("$W/old" "$C" "$L" "$P" 2>"$W/said")" = busy ] || echo "pacman at work ($how): packages are counted"
	out=$("$helper" packages 2>&1) && echo "pacman at work ($how): the helper says all went well"
	case $out in *"pacman is running"*) ;; *) echo "pacman at work ($how): the helper says: $out";; esac
	[ "$(listing)" = "$before" ] || echo "pacman at work ($how): something was deleted"
done
# Add/Remove Programs' Clean Cache: the folders, and then paccache, or pacman when it isn't there, as it was
fake() { printf '#!/bin/sh\necho "%s $*" >> "%s"\n' "$1" "$W/ran" > "$W/bin/$1"; chmod +x "$W/bin/$1"; }
fake paccache; fake pacman
sed -i "s|command -v paccache|[ -x $W/bin/paccache ] \\&\\& command -v paccache|" "$packages"
for with in paccache pacman; do
	[ $with = paccache ] || rm "$W/bin/paccache"
	make_it; : > "$W/ran"
	before=$(listing)
	"$packages" clean-cache > "$W/said" 2>&1 || echo "clean-cache with $with: ended with an error: $(cat "$W/said")"
	[ "$(comm -23 <(echo "$before") <(listing))" = "$(printf '%s\n' "${left[@]}" | sort)" ] || echo "clean-cache with $with: what went isn't the folders left behind"
	[ "$(cat "$W/outside/file" 2>&1)" = keep ] || echo "clean-cache with $with: something outside the cache was deleted"
	grep -q "removed: ${#left[@]}\$" "$W/said" || echo "clean-cache with $with: how many isn't said: $(cat "$W/said")"
	case $with in paccache) want="paccache --nocolor -rk2|paccache --nocolor -ruk0|";; *) want="pacman -Sc --noconfirm|";; esac
	[ "$(tr '\n' '|' < "$W/ran")" = "$want" ] || echo "clean-cache with $with: ran $(tr '\n' '|' < "$W/ran")"
	make_it; : > "$W/ran"; : > "$L/../db.lck"
	before=$(listing)
	"$packages" clean-cache > "$W/said" 2>&1 && echo "clean-cache with $with, pacman at work: it says all went well"
	[ ! -s "$W/ran" ] && [ "$(listing)" = "$before" ] || echo "clean-cache with $with, pacman at work: it cleaned all the same"
	grep -q "pacman is running" "$W/said" || echo "clean-cache with $with, pacman at work: it says: $(cat "$W/said")"
done
# (no pacman on this system)
rm -rf "$W/var"
"$helper" packages 2>&1 || echo "the helper, without pacman: ended with an error"
exit 0
