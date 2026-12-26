# source me. win PATTERN: WID set, the first visible window whose name has PATTERN in it (where it is: place.py says why not by xdotool)
win() { local w; for w in $(xdotool search --onlyvisible --name .); do case "$(xdotool getwindowname $w)" in *"$1"*) WID=$w; return 0;; esac; done; return 1; }
