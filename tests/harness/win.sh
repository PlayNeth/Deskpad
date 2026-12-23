# source me. win PATTERN: X Y WIDTH HEIGHT and WID set for the first visible window whose name has PATTERN in it
win() { for w in $(xdotool search --onlyvisible --name .); do case "$(xdotool getwindowname $w)" in *"$1"*) eval $(xdotool getwindowgeometry --shell $w); WID=$w; return 0;; esac; done; return 1; }
