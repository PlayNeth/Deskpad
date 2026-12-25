# source me: the throwaway session (WORK: the work folder run.sh made; nothing of the real session is used: a home
# of its own, D-Bus addresses of its own, and the display run.sh's X server gave)
export H=${SESSION_HOME:-$WORK/home}
export HOME=$H XDG_CONFIG_HOME=$H/.config XDG_DATA_HOME=$H/.local/share XDG_CACHE_HOME=$H/.cache XDG_RUNTIME_DIR=$H/run
export DESKPAD_LOCALEDIR=$WORK/loc
# (private buses: harness/bus/bus.sh starts them when asked; otherwise nothing answers there, as on a machine
# without those services, and the real ones are never asked)
export DBUS_SYSTEM_BUS_ADDRESS=unix:path=$WORK/run/bus
export DBUS_SESSION_BUS_ADDRESS=unix:path=$WORK/run/sbus
# (what would lead a program back to the real session, or change its language behind LANG's back)
unset XDG_STATE_HOME WAYLAND_DISPLAY XAUTHORITY PULSE_SERVER LANGUAGE LC_ALL LC_MESSAGES LC_NUMERIC LC_TIME LC_COLLATE LC_CTYPE LC_MONETARY
# (nor the session's input method: Deskpad works out which there is, and a program with none is what's tried)
unset XMODIFIERS GTK_IM_MODULE QT_IM_MODULE DESKPAD_INPUT_METHOD
