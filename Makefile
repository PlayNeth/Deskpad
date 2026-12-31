# (what a plain "make" builds: otherwise the first rule, and some come before "all")
.DEFAULT_GOAL := all

PREFIX ?= /usr/local
CC ?= cc
PKGS = x11 xrender xext xi xrandr xcomposite xdamage xfixes fontconfig freetype2 harfbuzz fribidi libpng libjpeg
LIBDIR ?= $(PREFIX)/lib/deskpad
CFLAGS ?= -O2 -g
# the sanitizers, for testing (tools/stress.sh): make SANITIZE=1 builds every program with AddressSanitizer and
# UBSan (SANITIZE=address, =undefined... for one of them alone). The games' OpenGL shim and Vulkan layer stay plain:
# they're loaded into games, which don't have ASan's runtime. A build of each kind remembers itself in .sanitize, so
# switching rebuilds everything, and a sanitized build is never installed by accident.
ifeq ($(SANITIZE),1)
override SANITIZE := address,undefined
endif
# (GCC's checks see null pointers on paths UBSan's own checks add: those warnings are its, not the code's)
SAN_FLAGS = $(if $(SANITIZE),-fsanitize=$(SANITIZE) -fno-omit-frame-pointer -fno-optimize-sibling-calls \
            -Wno-format-truncation -Wno-format-overflow -Wno-array-bounds)
ifneq ($(SANITIZE),)
ifneq ($(filter install,$(MAKECMDGOALS)),)
$(error a sanitized build (SANITIZE=$(SANITIZE)) is for testing only: make install without SANITIZE)
endif
endif
SAN_STAMP := .sanitize
$(shell [ -f $(SAN_STAMP) ] && [ "$$(cat $(SAN_STAMP))" = "$(SANITIZE)" ] || echo "$(SANITIZE)" > $(SAN_STAMP))
# the project's own flags, kept apart so CFLAGS from makepkg (or the command line) can't drop them
DP_CFLAGS = $(SAN_FLAGS) -ffunction-sections -fdata-sections -std=c11 -D_DEFAULT_SOURCE -Wall -Wextra -Wno-unused-parameter -Icommon -DDESKPAD_LIBDIR='"$(LIBDIR)"' -DLOCALEDIR='"$(PREFIX)/share/locale"' -DDESKPAD_DATADIR='"$(PREFIX)/share/deskpad"' $(shell pkg-config --cflags $(PKGS))
# (what a program doesn't use of what it's linked with is left out)
LDLIBS = -Wl,--gc-sections $(shell pkg-config --libs $(PKGS)) -lm
# the pointers' pictures (Mouse > Pointers): libXcursor
XCURSOR_LIBS = $(shell pkg-config --libs xcursor)
# D-Bus (sd-bus): the Control Panel and Explorer; Deskpad itself doesn't use it. libsystemd, else libelogind, else
# basu (BUS_PKG= to choose)
BUS_PKG ?= $(shell for p in libsystemd libelogind basu; do pkg-config --exists $$p && echo $$p && break; done)
BUS_CFLAGS = $(shell pkg-config --cflags $(BUS_PKG))
BUS_LIBS = $(shell pkg-config --libs $(BUS_PKG))

COMMON = common/draw.c common/font.c common/icons.c common/config.c common/sys.c common/qtlook.c common/deskfile.c common/winrules.c common/trash.c common/ui.c common/ui_draw.c common/ui_list.c common/ui_edit.c common/ui_scroll.c common/ui_drop.c common/ui_menu.c common/ui_keys.c common/ui_input.c common/ui_dialog.c common/i18n.c common/mime.c common/folderopts.c common/openwith.c common/input.c common/autostart.c common/pads.c common/hotkeys.c common/image.c common/monitors.c common/evsound.c common/browse.c common/browse_bars.c common/browse_list.c common/browse_ops.c common/browse_tree.c common/toolband.c common/effects.c common/clip.c common/recent.c common/fontpref.c common/clockface.c common/zone.c common/colorfield.c common/slides.c common/inputmethod.c common/trayicon.c common/traypop.c common/rows.c common/transfer.c common/one.c common/idle.c
COMMON_OBJ = $(COMMON:.c=.o)
# the common code is one library, for every program but the few that have to come up whatever's become of it (they have a
# copy of their own: Deskpad itself, the locked screen, the login screen, the Command Prompt). It's for Deskpad's programs
# alone and always comes with them, so nothing in it has to stay as it is for anyone else. They find it beside themselves
# (where they're built), or in lib/deskpad beside the folder they're in, wherever that's been put. (Order-only, after the |: a
# change inside it makes it again and none of them; one in its headers, all that use those.)
$(COMMON_OBJ): DP_CFLAGS += -fPIC
libdeskpad.so: $(COMMON_OBJ)
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -shared -Wl,-soname,$@ -Wl,-Bsymbolic-functions $(if $(SANITIZE),,-Wl,-z,defs) -o $@ $(COMMON_OBJ) $(LDLIBS)
DESKPAD_LIB = libdeskpad.so -Wl,-z,now -Wl,-rpath,'$$ORIGIN:$$ORIGIN/../lib/deskpad:$(LIBDIR)'
# (spelling and grammar: only in what checks them)
PROOF_OBJ = common/spell.o common/grammar.o common/proof.o
$(PROOF_OBJ): common/spell.h common/grammar.h common/proof.h common/ui.h common/config.h common/i18n.h
SRC = src/main.c src/client.c src/frame.c src/taskbar.c src/taskbar_groups.c src/taskbar_menus.c src/taskbar_draw.c src/taskbar_input.c src/menu.c src/apps.c src/run.c src/tray.c src/xsettings.c src/power.c src/gamepads.c src/screen.c src/dpi.c src/bell.c src/userdirs.c src/calendar.c src/pointers.c src/place.c src/winmenu.c src/switcher.c src/rules.c src/frequent.c src/access.c src/background.c src/typing.c src/folders.c
OBJ = $(SRC:.c=.o)

CPL = apps/cpl/main.c apps/cpl/access.c apps/cpl/admin.c apps/cpl/taskbar.c apps/cpl/display.c apps/cpl/power.c apps/cpl/printers.c apps/cpl/tasks.c apps/cpl/shutdown.c apps/cpl/sys.c apps/cpl/sounds.c apps/cpl/themes.c apps/cpl/mouse.c apps/cpl/mousedev.c apps/cpl/keyboard.c apps/cpl/datetime.c apps/cpl/regional.c apps/cpl/spelling.c apps/cpl/users.c apps/cpl/system.c apps/cpl/netid.c apps/cpl/graphics.c apps/cpl/driveropts.c apps/cpl/gameshort.c apps/cpl/controllers.c apps/cpl/padservice.c apps/cpl/xserver.c apps/cpl/advdisplay.c apps/cpl/modelines.c apps/cpl/hotkeys_page.c apps/cpl/desktop_pages.c apps/cpl/slideshow.c apps/cpl/eventsounds.c apps/cpl/userpics.c apps/cpl/edid.c apps/cpl/edidoverride.c apps/cpl/xrandr.c apps/cpl/xoptdesc.c apps/cpl/looks.c apps/cpl/appcheck.c apps/cpl/winfonts.c
CPL_OBJ = $(CPL:.c=.o)

EXP = apps/explorer/main.c apps/explorer/bars.c apps/explorer/volumes.c apps/explorer/find.c apps/explorer/tabs.c apps/explorer/ops.c apps/explorer/rename.c apps/explorer/undo.c apps/explorer/views.c apps/explorer/dnd.c apps/explorer/props.c apps/explorer/checksums.c apps/explorer/menus.c apps/explorer/tags.c apps/explorer/restore.c apps/explorer/open.c apps/explorer/progress.c apps/explorer/desktop.c apps/explorer/desktop_draw.c apps/explorer/desktop_ops.c apps/explorer/desktop_input.c apps/explorer/fs.c apps/explorer/xsel.c apps/explorer/tree.c apps/explorer/options.c apps/explorer/exeicon.c apps/explorer/disks.c apps/explorer/mtp.c apps/explorer/fm1.c apps/explorer/driveprops.c apps/explorer/search.c apps/explorer/network.c apps/explorer/imaging.c apps/explorer/preview.c apps/explorer/peek.c
EXP_OBJ = $(EXP:.c=.o)

VOL = daemons/volume/main.c daemons/volume/popup.c
VOL_OBJ = $(VOL:.c=.o)

NOTIFY = daemons/notify/main.c daemons/notify/battery.c daemons/notify/batterytray.c daemons/notify/keepawake.c daemons/notify/holds.c daemons/notify/disks.c daemons/notify/lowdisk.c daemons/notify/session.c daemons/notify/devices.c daemons/notify/center.c
NOTIFY_OBJ = $(NOTIFY:.c=.o)
POLKIT_OBJ = daemons/polkit/main.o
CONN = daemons/connections/main.c daemons/connections/network.c daemons/connections/bluetooth.c daemons/connections/btbattery.c daemons/connections/nmconn.c daemons/connections/wgkey.c daemons/connections/form.c daemons/connections/netprops.c daemons/connections/netprops_ip.c daemons/connections/netprops_general.c daemons/connections/netprops_adapter.c daemons/connections/netprops_vpn.c daemons/connections/netprops_bridge.c daemons/connections/wireless.c daemons/connections/popup.c daemons/connections/newconn.c daemons/connections/agent.c daemons/connections/rfkill.c daemons/connections/iwd.c
CONN_OBJ = $(CONN:.c=.o)
PADSVC = daemons/padsvc/main.c daemons/padsvc/map.c daemons/padsvc/gyro.c daemons/padsvc/touch.c
PADSVC_OBJ = $(PADSVC:.c=.o)
TASKMGR = apps/taskmgr/main.c apps/taskmgr/apps.c apps/taskmgr/procs.c apps/taskmgr/perf.c apps/taskmgr/stats.c apps/taskmgr/sensors.c apps/taskmgr/engines.c apps/taskmgr/usage.c
TASKMGR_OBJ = $(TASKMGR:.c=.o)

CALC = apps/calc/main.c apps/calc/engine.c apps/calc/convert.c apps/calc/units.c
DEFRAG_OBJ = apps/defrag/main.o
FIREWALL_OBJ = apps/firewall/main.o apps/firewall/ufw.o
CLIPBOARD_OBJ = apps/clipboard/main.o
SECURITY = apps/security/main.c
SECURITY_OBJ = $(SECURITY:.c=.o)
DISKS = apps/disks/main.c apps/disks/ud.c apps/disks/smart.c
DISKS_OBJ = $(DISKS:.c=.o)
ARCHIVE = apps/archive/main.c apps/archive/extract.c apps/archive/edit.c apps/archive/newarc.c apps/archive/backend.c apps/archive/progress.c apps/archive/zipnames.c
ARCHIVE_OBJ = $(ARCHIVE:.c=.o)
CALC_OBJ = $(CALC:.c=.o)

NOTEPAD = apps/notepad/main.c apps/notepad/docs.c apps/notepad/tabs.c apps/notepad/menus.c apps/notepad/session.c \
          apps/notepad/text.c apps/notepad/view.c apps/notepad/file.c apps/notepad/dialogs.c \
          apps/notepad/syntax.c apps/notepad/dev.c apps/notepad/dev_run.c apps/notepad/dev_out.c apps/notepad/dev_diag.c \
          apps/notepad/dev_band.c apps/notepad/dev_files.c apps/notepad/devdlg.c apps/notepad/colors.c apps/notepad/colordlg.c
NOTEPAD_OBJ = $(NOTEPAD:.c=.o)

PAINT = apps/paint/main.c apps/paint/canvas.c apps/paint/adv.c apps/paint/advtools.c apps/paint/advpanels.c apps/paint/advdlg.c \
        apps/paint/advmenu.c apps/paint/advview.c apps/paint/advxform.c apps/paint/advdoc.c \
        common/comp.c common/compfx.c common/warp.c common/ora.c common/psd.c
PAINT_OBJ = $(PAINT:.c=.o)

SHOT = apps/shot/main.c apps/shot/editor.c apps/shot/text.c
SHOT_OBJ = $(SHOT:.c=.o)
# (drawing on pictures, and reading and writing them through FFmpeg: the screenshot's editor and Paint)
PICS_OBJ = common/raster.o common/imgio.o

MEDIA = apps/media/main.c apps/media/engine.c apps/media/common.c apps/media/player.c apps/media/viewer.c apps/media/viz.c apps/media/thumb.c apps/media/listen.c apps/media/mpris.c
MEDIA_OBJ = $(MEDIA:.c=.o)
MOVIE = apps/moviemaker/main.c apps/moviemaker/project.c apps/moviemaker/timeline.c apps/moviemaker/render.c \
        apps/moviemaker/mix.c apps/moviemaker/play.c apps/moviemaker/cache.c apps/moviemaker/titles.c apps/moviemaker/fxdlg.c apps/moviemaker/fx.c \
        apps/moviemaker/export.c apps/moviemaker/mmio.c apps/moviemaker/mmexport.c apps/moviemaker/mmaudio.c \
        apps/moviemaker/trimmer.c
MOVIE_OBJ = $(MOVIE:.c=.o)
LOCK = daemons/lock/main.c daemons/lock/savers.c
LOCK_OBJ = $(LOCK:.c=.o)
SYSCONFDIR ?= /etc
# the login screen, for LightDM: built only when pkg-config finds liblightdm-gobject-1 (quietly left out otherwise)
GREETER_PKG := $(shell pkg-config --exists liblightdm-gobject-1 2>/dev/null && echo liblightdm-gobject-1)
GREETER = daemons/greeter/main.c daemons/greeter/backend.c daemons/greeter/faces.c
GREETER_OBJ = $(GREETER:.c=.o)
GREETER_BIN = $(if $(GREETER_PKG),deskpad-greeter)
# (GLib's own calls are made too: its loop, its signals)
GREETER_PKGS = $(GREETER_PKG) glib-2.0 gobject-2.0

# UltraDefrag's NTFS defragmenter (apps/defrag/ntfs/README): built only when pkg-config finds libntfs-3g, as the login
# screen is with its library
NTFS_PKG := $(shell pkg-config --exists libntfs-3g 2>/dev/null && echo libntfs-3g)
NTFS_DIR = apps/defrag/ntfs
NTFS_SRC = $(wildcard $(NTFS_DIR)/*.c $(NTFS_DIR)/*/*.c)
NTFS_BIN = $(if $(NTFS_PKG),deskpad-udefrag)

# the smaller programs, each deskpad-<name> from apps/<name>/*.c, the common code, EXTRA_<name> (more of Deskpad's own
# objects) and LIBS_<name>, with apps/<name>/deskpad-<name>.desktop for the menu
SMALL = cleanup devices services events sysinfo charmap emoji notes clock magnifier osk programs folio welcome screenrec cmd fonts help camera scanner sheet write show
SMALL_BIN = $(SMALL:%=deskpad-%)
# (Pick Color's is the tool's, among the actions; hicolor has no folder for 20 pixels)
HICOLOR_ICONS = $(filter-out theme/icons/deskpad/20x20/%,$(wildcard theme/icons/deskpad/*/apps/deskpad-*.png theme/icons/deskpad/*/actions/deskpad-tool-picker.png))
SMALL_HDR = common/rows.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h common/version.h
EXTRA_cleanup = common/job.o common/pkgcache.o
EXTRA_programs = common/job.o common/pkgcache.o
# (the Scanner and Camera Wizard: scanimage and gphoto2 run in the background)
EXTRA_scanner = common/job.o
EXTRA_devices = common/hwinfo.o
common/hwinfo.o: common/hwinfo.h
common/checksum.o apps/explorer/checksums.o: common/checksum.h
common/textenc.o apps/explorer/peek.o: common/textenc.h
common/exif.o apps/explorer/props.o apps/media/viewer.o: common/exif.h
EXTRA_services = common/bus.o
LIBS_services = $(BUS_LIBS)
EXTRA_events = common/job.o
# (Pick Color reads the screen as the screenshot does)
EXTRA_magnifier = common/raster.o
EXTRA_sysinfo = common/hwinfo.o common/spd.o
common/spd.o apps/sysinfo/main.o: common/spd.h
EXTRA_notes = apps/notepad/view.o apps/notepad/text.o apps/notepad/syntax.o apps/notepad/colors.o $(PROOF_OBJ)
LIBS_notes = -pthread -ldl
# (Deskpad Works' programs share apps/works, and the readers of zipped XML their files are)
WORKS_OBJ = apps/works/tools.o apps/works/box.o apps/works/put.o apps/works/paper.o apps/works/print.o apps/works/recover.o apps/works/filing.o apps/works/metafile.o apps/works/color.o common/job.o common/zip.o common/xml.o
PLOT_OBJ = apps/works/plot.o apps/works/plotfile.o
EXTRA_sheet = $(WORKS_OBJ) $(PLOT_OBJ)
# (what's drawn in Write's documents is Show's: its outlines, how they're painted, and read and written in files)
ART_OBJ = apps/show/geom.o apps/show/paint.o apps/show/node.o apps/show/art.o apps/show/odg.o
EXTRA_write = $(WORKS_OBJ) $(PLOT_OBJ) apps/sheet/numfmt.o $(PROOF_OBJ) $(ART_OBJ)
# (Show's text is Write's: its paragraphs, its lines, its rich text)
TEXT_OBJ = $(addprefix apps/write/,text.o lay.o layline.o layblock.o laydraw.o files.o kept.o docx.o docxstyle.o docxdraw.o docxout.o odt.o rtf.o shape.o track.o pics.o)
EXTRA_show = $(WORKS_OBJ) $(PLOT_OBJ) apps/sheet/numfmt.o $(PROOF_OBJ) $(TEXT_OBJ)
LIBS_show = $(LIBS_write)
# (Folio's books are laid out as Write's documents are; its pictures are FFmpeg's to read)
EXTRA_folio = $(WORKS_OBJ) $(PLOT_OBJ) apps/sheet/numfmt.o $(TEXT_OBJ) $(ART_OBJ) common/raster.o common/imgio.o common/thumbs.o common/checksum.o
LIBS_folio = $(LIBS_write) $(shell pkg-config --libs libavformat libavcodec libavutil libswscale)
LIBS_write = -lz -pthread -ldl $(shell pkg-config --libs harfbuzz-subset)
LIBS_sheet = -lz $(shell pkg-config --libs harfbuzz-subset)
apps/works/tools.o: apps/works/tools.h common/toolband.h
apps/works/metafile.o apps/sheet/pics.o apps/sheet/picfile.o apps/write/pics.o apps/write/files.o apps/write/kept.o apps/write/docx.o apps/write/rtf.o: apps/works/metafile.h common/image.h
apps/works/paper.o: apps/works/paper.h apps/works/tools.h
$(PLOT_OBJ): apps/works/plot.h apps/works/plotfile.h apps/works/paper.h common/zip.h common/xml.h
$(PLOT_OBJ) apps/works/paper.o: common/buf.h
apps/works/color.o: apps/works/plot.h
apps/works/recover.o: apps/works/recover.h
apps/works/filing.o: apps/works/filing.h apps/works/recover.h apps/works/tools.h common/browse.h
apps/works/print.o: apps/works/print.h apps/works/paper.h common/job.h
common/zip.o: common/zip.h
common/xml.o: common/xml.h
EXTRA_clock = common/notice.o
LIBS_clock = $(BUS_LIBS)
EXTRA_screenrec = common/notice.o
LIBS_screenrec = $(BUS_LIBS)
LIBS_cmd = -lutil
LIBS_camera = -pthread
LIBS_osk = $(shell pkg-config --libs xtst)
LIBS_emoji = $(LIBS_osk)
# (the ones with a copy of their own)
WHOLE = cmd
define small_program
DESKPAD_LIB_$(1) = $$(if $$(filter $(1),$$(WHOLE)),$$(COMMON_OBJ),$$(DESKPAD_LIB))
$(1)_OBJ = $$(patsubst %.c,%.o,$$(wildcard apps/$(1)/*.c))
deskpad-$(1): $$($(1)_OBJ) $$(EXTRA_$(1)) $$(if $$(filter $(1),$$(WHOLE)),$$(COMMON_OBJ),| libdeskpad.so)
	$$(CC) $$(DP_CFLAGS) $$(CFLAGS) $$(LDFLAGS) -o $$@ $$($(1)_OBJ) $$(EXTRA_$(1)) $$(DESKPAD_LIB_$(1)) $$(LDLIBS) $$(LIBS_$(1)) -lm
$$($(1)_OBJ): $$(SMALL_HDR) $$(wildcard apps/$(1)/*.h)
endef
$(foreach p,$(SMALL),$(eval $(call small_program,$(p))))
$(services_OBJ): DP_CFLAGS += $(BUS_CFLAGS)
$(show_OBJ): $(wildcard apps/write/*.h)
$(sheet_OBJ): common/image.h common/browse.h
$(write_OBJ): apps/show/art.h apps/show/deck.h apps/works/plot.h
$(folio_OBJ): $(wildcard apps/write/*.h) apps/works/paper.h
$(sheet_OBJ) $(write_OBJ) $(show_OBJ) $(folio_OBJ): apps/works/filing.h
$(write_OBJ) $(show_OBJ) $(folio_OBJ): common/buf.h
$(sheet_OBJ) $(write_OBJ) $(show_OBJ): apps/works/print.h apps/works/paper.h apps/works/recover.h apps/works/tools.h common/zip.h common/xml.h common/clip.h
$(sheet_OBJ) $(show_OBJ): apps/works/plot.h apps/works/plotfile.h
$(notes_OBJ): apps/notepad/notepad.h apps/notepad/text.h common/proof.h
$(scanner_OBJ): common/job.h common/browse.h common/image.h

# the translations: po/<language>.po, compiled to .mo by our own msgfmt (Python 3; no GNU gettext needed)
LANGS = pt_BR es fr de it pt_PT ru pl ja zh_CN zh_TW ar
MO = $(LANGS:%=po/%.mo)

# what's installed, from these lists (install, uninstall and clean go by them): the programs (to bin, with the
# small ones above), the helpers (to LIBDIR: deskpad-fragscan, deskpad-udefrag and deskpad-mediakey built, the others data/'s scripts), the menu entries
# (each program's folder's deskpad-*.desktop)
BIN = deskpad deskpadctl deskpad-control deskpad-explorer deskpad-volume deskpad-notify deskpad-polkit deskpad-pads \
      deskpad-lock deskpad-connections deskpad-taskmgr deskpad-media deskpad-calc deskpad-screenshot deskpad-notepad \
      deskpad-paint deskpad-archive deskpad-disks deskpad-security deskpad-defrag deskpad-firewall deskpad-clipboard \
      deskpad-run deskpad-moviemaker $(SMALL_BIN)
HELPERS = deskpad-defrag-helper deskpad-firewall-helper deskpad-smart-helper deskpad-cleanup-helper deskpad-power-helper \
          deskpad-greeter-helper \
          deskpad-packages-helper deskpad-packages-sudo \
          deskpad-session deskpad-session-helper deskpad-locale-helper deskpad-user-helper deskpad-controller-hide \
          deskpad-controller-helper deskpad-xorg-helper deskpad-xlog-helper deskpad-edid-helper
# programs that have had another name: the old one still starts them (old:new)
RENAMED = deskpad-wordpad:deskpad-write deskpad-pdf:deskpad-folio
DESKTOP = $(wildcard apps/*/deskpad-*.desktop daemons/*/deskpad-*.desktop)
GAMES_LIBS = libdeskpad_gl.so libVkLayer_deskpad.so

all: libdeskpad.so $(BIN) $(GREETER_BIN) $(NTFS_BIN) deskpad-fragscan deskpad-mediakey xdg-desktop-portal-deskpad games-libs testwin $(MO)

# 3D Graphics: deskpad-run starts games with their settings; the OpenGL shim (LD_PRELOAD) and the Vulkan layer
# force what Mesa has no knob for (Vulkan's headers needed to build the layer)
LAYERDIR ?= $(PREFIX)/share/vulkan/implicit_layer.d
SHIM_CFLAGS = $(CFLAGS) -fPIC -fvisibility=hidden -Wall -Wextra
games-libs: $(GAMES_LIBS)
# (the dlsym hook must compile to a tail jump: see gl_shim.c)
libdeskpad_gl.so: daemons/games/gl_shim.c daemons/games/pace.h
	$(CC) $(CPPFLAGS) $(SHIM_CFLAGS) -foptimize-sibling-calls $(LDFLAGS) -shared -o $@ $< -ldl -lpthread
libVkLayer_deskpad.so: daemons/games/vk_layer.c daemons/games/pace.h
	$(CC) $(CPPFLAGS) $(SHIM_CFLAGS) $(LDFLAGS) -shared -o $@ $< -lpthread
deskpad-run: daemons/games/run.o daemons/games/driverask.o common/games.o common/drvopts.o common/xml.o common/config.o
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^ -ldl
daemons/games/run.o daemons/games/driverask.o common/games.o common/drvopts.o: common/games.h common/drvopts.h common/config.h daemons/games/driverask.h
common/drvopts.o: common/xml.h common/util.h

daemons/portal/main.o: DP_CFLAGS += $(BUS_CFLAGS)
daemons/portal/main.o: common/config.h
xdg-desktop-portal-deskpad: daemons/portal/main.o common/config.o
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $^ $(BUS_LIBS) -lX11 -lpng16

deskpad-explorer: $(EXP_OBJ) common/bus.o common/thumbs.o common/exif.o common/checksum.o common/job.o common/hwinfo.o common/textenc.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(EXP_OBJ) $(DESKPAD_LIB) common/bus.o common/thumbs.o common/exif.o common/checksum.o common/job.o common/hwinfo.o common/textenc.o $(LDLIBS) $(BUS_LIBS) -ldl -lm


# the volume icon: libpulse (PulseAudio's client library; PipeWire answers it too)
PULSE_CFLAGS = $(shell pkg-config --cflags libpulse)
PULSE_LIBS = $(shell pkg-config --libs libpulse)
$(VOL_OBJ) common/sound.o: DP_CFLAGS += $(PULSE_CFLAGS) -pthread
$(VOL_OBJ): daemons/volume/volume.h common/traypop.h common/sound.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h common/trayicon.h common/mime.h
common/sound.o: common/sound.h common/ui.h

deskpad-volume: $(VOL_OBJ) common/sound.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(VOL_OBJ) $(DESKPAD_LIB) common/sound.o $(LDLIBS) $(PULSE_LIBS) -lm

deskpad-control: $(CPL_OBJ) common/bus.o common/ratbag.o common/sound.o common/games.o common/drvopts.o common/xml.o common/job.o common/padcfg.o common/hwinfo.o common/spell.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(CPL_OBJ) $(DESKPAD_LIB) common/bus.o common/ratbag.o common/sound.o common/games.o common/drvopts.o common/xml.o common/job.o common/padcfg.o common/hwinfo.o common/spell.o $(LDLIBS) $(BUS_LIBS) $(PULSE_LIBS) $(XCURSOR_LIBS) -ldl -lm

# the notifications and the battery alarms: the session bus and the system bus (UPower)
deskpad-notify: $(NOTIFY_OBJ) common/bus.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(NOTIFY_OBJ) $(DESKPAD_LIB) common/bus.o $(LDLIBS) $(BUS_LIBS)
$(NOTIFY_OBJ): DP_CFLAGS += -pthread
$(NOTIFY_OBJ): daemons/notify/disks.h daemons/notify/notify.h common/trayicon.h common/bus.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h common/pads.h common/version.h

# the password prompt for polkit (an authentication agent): the system bus, and logind's session (sd-login)
deskpad-polkit: $(POLKIT_OBJ) common/bus.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(POLKIT_OBJ) $(DESKPAD_LIB) common/bus.o $(LDLIBS) $(BUS_LIBS)
$(POLKIT_OBJ): common/bus.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h

# the controller service: the virtual Xbox pad (uinput), remapping, gyro, adaptive triggers
deskpad-pads: $(PADSVC_OBJ) common/padcfg.o common/config.o
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(PADSVC_OBJ) common/padcfg.o common/config.o -lX11 -lm
$(PADSVC_OBJ): daemons/padsvc/svc.h common/padcfg.h common/config.h
common/padcfg.o: common/padcfg.h common/config.h

# the network and Bluetooth: NetworkManager and BlueZ, on the system bus
deskpad-connections: $(CONN_OBJ) common/bus.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(CONN_OBJ) $(DESKPAD_LIB) common/bus.o $(LDLIBS) $(BUS_LIBS)
$(CONN_OBJ): daemons/connections/conn.h daemons/connections/nmconn.h daemons/connections/net.h common/trayicon.h common/traypop.h common/rows.h common/icons.h common/browse.h common/bus.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h
daemons/connections/netprops.o daemons/connections/netprops_ip.o daemons/connections/netprops_general.o daemons/connections/netprops_adapter.o daemons/connections/netprops_vpn.o daemons/connections/netprops_bridge.o: daemons/connections/netprops_internal.h

# the locked screen and the screen savers: PAM checks the password
deskpad-lock: $(LOCK_OBJ) $(COMMON_OBJ)
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(LOCK_OBJ) $(COMMON_OBJ) $(LDLIBS) -lpam -lm
$(LOCK_OBJ): daemons/lock/lock.h common/icons.h common/image.h common/monitors.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h

# the login screen (deskpad-greeter): liblightdm-gobject-1, whose GLib loop runs inside the toolkit's
deskpad-greeter: $(GREETER_OBJ) $(COMMON_OBJ)
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(GREETER_OBJ) $(COMMON_OBJ) $(LDLIBS) $(shell pkg-config --libs $(GREETER_PKGS)) -lm
daemons/greeter/backend.o: DP_CFLAGS += $(shell pkg-config --cflags $(GREETER_PKGS))
daemons/greeter/main.o apps/cpl/display.o: DP_CFLAGS += -DSYSCONFDIR='"$(SYSCONFDIR)"'
$(GREETER_OBJ): common/sys.h daemons/greeter/greeter.h common/i18n.h common/ui.h common/draw.h common/font.h common/image.h common/monitors.h common/config.h common/icons.h

# Task Manager: /proc and /sys; Wi-Fi's network name from NetworkManager (the system bus); NVIDIA's cards through
# NVML, opened at run time
deskpad-taskmgr: $(TASKMGR_OBJ) common/bus.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(TASKMGR_OBJ) $(DESKPAD_LIB) common/bus.o $(LDLIBS) $(BUS_LIBS) -ldl -lm
$(TASKMGR_OBJ): apps/taskmgr/taskmgr.h common/bus.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h common/version.h

# Media Player and Picture Viewer: FFmpeg (VA-API through it, its video processor through libavfilter), PulseAudio,
# MIT-SHM, DRI3 (VA surfaces shown without copies); thumbnails with libpng
FFMPEG_PKGS = libavformat libavcodec libavfilter libavutil libswscale libswresample
deskpad-media: $(MEDIA_OBJ) common/bus.o common/thumbs.o common/checksum.o common/exif.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(MEDIA_OBJ) $(DESKPAD_LIB) common/bus.o common/thumbs.o common/checksum.o common/exif.o $(LDLIBS) $(BUS_LIBS) $(shell pkg-config --libs $(FFMPEG_PKGS) libpulse-simple x11-xcb xcb-dri3) -lm
$(MEDIA_OBJ): DP_CFLAGS += $(shell pkg-config --cflags $(FFMPEG_PKGS) libpulse-simple x11-xcb xcb-dri3) -pthread

# Movie Maker: FFmpeg reads and writes the files, PulseAudio plays the sound
deskpad-moviemaker: $(MOVIE_OBJ) | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(MOVIE_OBJ) $(DESKPAD_LIB) $(LDLIBS) $(shell pkg-config --libs $(FFMPEG_PKGS) libpulse-simple) -lm
$(MOVIE_OBJ): DP_CFLAGS += $(shell pkg-config --cflags $(FFMPEG_PKGS) libpulse-simple) -pthread
$(MOVIE_OBJ): apps/moviemaker/mm.h apps/moviemaker/mmio.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h common/browse.h
apps/media/mpris.o: DP_CFLAGS += $(BUS_CFLAGS)
apps/media/mpris.o: common/bus.h common/sdbus.h
$(MEDIA_OBJ): apps/media/media.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h common/browse.h common/version.h

# Screenshot: the screen through Xlib, PNG and the others through FFmpeg, the notification over D-Bus; its text by tesseract,
# run in the background
deskpad-screenshot: $(SHOT_OBJ) $(PICS_OBJ) common/notice.o common/job.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(SHOT_OBJ) $(PICS_OBJ) common/notice.o common/job.o $(DESKPAD_LIB) $(LDLIBS) $(shell pkg-config --libs libavformat libavcodec libavutil libswscale) $(BUS_LIBS) -lm
$(SHOT_OBJ): apps/shot/shot.h common/job.h common/one.h common/hotkeys.h common/notice.h common/raster.h common/imgio.h common/clip.h common/browse.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h
common/imgio.o: DP_CFLAGS += $(shell pkg-config --cflags libavformat libavcodec libavutil libswscale)
$(PICS_OBJ): common/raster.h common/imgio.h common/draw.h common/font.h common/i18n.h

# Paint: pictures read, written and stretched by FFmpeg
deskpad-paint: $(PAINT_OBJ) $(PICS_OBJ) | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(PAINT_OBJ) $(PICS_OBJ) $(DESKPAD_LIB) $(LDLIBS) $(shell pkg-config --libs libavformat libavcodec libavutil libswscale libpng zlib) -pthread -lm
$(PAINT_OBJ): apps/paint/paint.h apps/paint/adv.h apps/paint/advwin.h common/comp.h common/compfx.h common/toolband.h common/warp.h common/raster.h common/imgio.h common/clip.h common/browse.h common/image.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h common/version.h

# Notepad
deskpad-notepad: $(NOTEPAD_OBJ) $(PROOF_OBJ) common/textenc.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(NOTEPAD_OBJ) $(PROOF_OBJ) common/textenc.o $(DESKPAD_LIB) $(LDLIBS) -ldl
$(NOTEPAD_OBJ): $(wildcard apps/notepad/*.h) common/textenc.h common/proof.h common/clip.h common/browse.h common/toolband.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h common/version.h

# Archives
deskpad-archive: $(ARCHIVE_OBJ) apps/explorer/fs.o apps/explorer/xsel.o common/job.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(ARCHIVE_OBJ) apps/explorer/fs.o apps/explorer/xsel.o common/job.o $(DESKPAD_LIB) $(LDLIBS) -lm
$(ARCHIVE_OBJ): apps/archive/archive.h common/job.h apps/explorer/explorer.h common/browse.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h common/version.h common/openwith.h
apps/archive/main.o apps/archive/extract.o apps/archive/edit.o apps/archive/newarc.o: apps/archive/window.h

deskpad-disks: $(DISKS_OBJ) common/bus.o common/job.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(DISKS_OBJ) $(DESKPAD_LIB) common/bus.o common/job.o $(LDLIBS) $(BUS_LIBS) -lm
$(DISKS_OBJ): apps/disks/disks.h common/bus.h common/sdbus.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/version.h
$(DISKS_OBJ): DP_CFLAGS += $(BUS_CFLAGS)

deskpad-security: $(SECURITY_OBJ) common/job.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(SECURITY_OBJ) common/job.o $(DESKPAD_LIB) $(LDLIBS) -lm
$(SECURITY_OBJ): common/job.h common/browse.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h common/version.h

deskpad-defrag: $(DEFRAG_OBJ) common/job.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(DEFRAG_OBJ) common/job.o $(DESKPAD_LIB) $(LDLIBS) -lm
$(DEFRAG_OBJ): common/job.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h common/version.h
# the media keys, sent to the player over MPRIS (Deskpad runs it)
deskpad-mediakey: tools/mediakey.c common/sdbus.h $(SAN_STAMP)
	$(CC) $(DP_CFLAGS) $(BUS_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ tools/mediakey.c $(BUS_LIBS)

# how fragmented a volume's files are: no windows, nothing but libc (Disk Defragmenter runs it)
deskpad-fragscan: apps/defrag/fragscan.c $(SAN_STAMP)
	$(CC) $(SAN_FLAGS) -std=c11 -D_FILE_OFFSET_BITS=64 -Wall -Wextra $(CFLAGS) $(LDFLAGS) -o $@ apps/defrag/fragscan.c

# NTFS volumes that aren't mounted, defragmented (Disk Defragmenter runs it, as root). -fno-strict-aliasing comes last: it
# must be there whatever CFLAGS has (the README there)
deskpad-udefrag: $(NTFS_SRC) $(wildcard $(NTFS_DIR)/*/*.h) $(SAN_STAMP)
	$(CC) $(SAN_FLAGS) -std=gnu11 -ffunction-sections -fdata-sections -Wall -Wextra -Wno-unused-parameter $(CFLAGS) -fno-strict-aliasing \
		$(patsubst %,-I$(NTFS_DIR)/%,udefrag zenwinx wincalls include) $(shell pkg-config --cflags libntfs-3g) \
		$(LDFLAGS) -Wl,--gc-sections -o $@ $(NTFS_SRC) $(shell pkg-config --libs libntfs-3g) -lm

deskpad-firewall: $(FIREWALL_OBJ) common/job.o | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(FIREWALL_OBJ) common/job.o $(DESKPAD_LIB) $(LDLIBS) -lm
$(FIREWALL_OBJ): apps/firewall/ufw.h common/job.h common/i18n.h common/ui.h common/draw.h common/font.h common/version.h

# the clipboard's history: XFIXES tells of what's copied, XTest types the Ctrl+V that pastes a choice
deskpad-clipboard: $(CLIPBOARD_OBJ) | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(CLIPBOARD_OBJ) $(DESKPAD_LIB) $(LDLIBS) $(shell pkg-config --libs xtst) -lm
$(CLIPBOARD_OBJ): common/clip.h common/image.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h

deskpad-calc: $(CALC_OBJ) | libdeskpad.so
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(CALC_OBJ) $(DESKPAD_LIB) $(LDLIBS) -lm
$(CALC_OBJ): apps/calc/calc.h apps/calc/units.h common/util.h common/clip.h common/i18n.h common/ui.h common/draw.h common/font.h common/config.h common/version.h

deskpad: $(OBJ) $(COMMON_OBJ)
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -pthread -o $@ $(OBJ) $(COMMON_OBJ) $(LDLIBS) $(XCURSOR_LIBS) -lm

deskpadctl: tools/deskpadctl.c $(SAN_STAMP)
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< -lX11

# the stress test's input and its misbehaving windows (tools/stress.sh builds and runs it; not installed)
xstress: tools/xstress.c $(SAN_STAMP)
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(shell pkg-config --libs x11 xtst xrandr)

# a sanitized build, run in Xephyr under random input and window churn (see tools/stress.sh for its options:
# make stress STRESS_ARGS="--minutes 30 --seed 42")
stress:
	$(MAKE) SANITIZE=$(or $(SANITIZE),1) all xstress
	tools/stress.sh $(STRESS_ARGS)

# what tools/glitch.sh measures windows with (not installed), and the run itself: blank frames, slow starts, late
# keys, windows that don't fit (make glitch GLITCH_ARGS="--only slow")
xglitch: tools/xglitch.c
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $< $(shell pkg-config --libs x11 xtst xdamage xres)

glitch: all xglitch
	tools/glitch.sh $(GLITCH_ARGS)

testwin: tools/testwin.c common/draw.o common/font.o common/config.o $(SAN_STAMP)
	$(CC) $(DP_CFLAGS) $(CFLAGS) $(LDFLAGS) -o $@ $(filter-out $(SAN_STAMP),$^) $(LDLIBS)

translations: $(MO)

po/%.mo: po/%.po tools/msgfmt.py
	python3 tools/msgfmt.py $< $@

# the tests (tests/README.md): built several ways and checked, in a work folder of their own; CHECK="step..." for some
check:
	tests/run.sh $(CHECK)

# the same things done over and over for an hour, or as long as it's told, and whether Deskpad holds more and more of
# anything (make soak SOAK_ARGS="--minutes 480"; it's the tests' soaktest, which takes 5 minutes, let go on)
soak:
	SOAK_ARGS="$(or $(SOAK_ARGS),--minutes 60)" tests/run.sh soaktest

# the message template, pulled out of the sources again (then merge it into each po/<language>.po)
pot:
	python3 tools/xgettext.py po/deskpad.pot src/*.c apps/cpl/*.c apps/explorer/*.c daemons/volume/*.c daemons/notify/*.c daemons/polkit/*.c daemons/padsvc/*.c daemons/lock/*.c daemons/connections/*.c apps/taskmgr/*.c apps/media/*.c apps/moviemaker/*.c apps/calc/*.c apps/shot/*.c apps/notepad/*.c apps/paint/*.c apps/archive/*.c apps/disks/*.c apps/security/*.c apps/defrag/main.c apps/firewall/*.c apps/clipboard/*.c daemons/greeter/*.c $(SMALL:%=apps/%/*.c) apps/works/*.c common/*.c common/applets.h apps/sheet/pivotjob.h data/org.deskpad.policy.in

# (and all it includes, as the compiler tells it: the lists below are for what was compiled before that was kept. Made with
# another idea of a window than the rest of a program has, an object would bring it down)
%.o: %.c common/util.h common/ui.h $(SAN_STAMP)
	$(CC) $(CPPFLAGS) $(DP_CFLAGS) $(CFLAGS) -MMD -MP -c -o $@ $<
-include $(wildcard */*.d */*/*.d)

common/bus.o $(CPL_OBJ) $(EXP_OBJ) $(NOTIFY_OBJ) $(POLKIT_OBJ) $(CONN_OBJ) $(TASKMGR_OBJ): DP_CFLAGS += $(BUS_CFLAGS)
$(EXP_OBJ): DP_CFLAGS += -pthread
common/bus.o: common/bus.h common/ui.h
common/notice.o: DP_CFLAGS += $(BUS_CFLAGS)
common/notice.o: common/notice.h common/sdbus.h
common/thumbs.o: DP_CFLAGS += -pthread
common/thumbs.o: common/thumbs.h common/checksum.h common/icons.h common/ui.h common/draw.h

$(OBJ): src/deskpad.h common/draw.h common/font.h common/icons.h common/config.h common/i18n.h
src/taskbar.o src/taskbar_groups.o src/taskbar_menus.o src/taskbar_draw.o src/taskbar_input.o: src/taskbar_internal.h
$(COMMON_OBJ) src/calendar.o apps/cpl/datetime.o: common/clockface.h
common/transfer.o apps/explorer/progress.o apps/archive/progress.o: common/transfer.h common/icons.h
common/zone.o src/calendar.o apps/cpl/datetime.o: common/zone.h common/isoweek.h
common/ratbag.o apps/cpl/mouse.o apps/cpl/mousedev.o: common/ratbag.h common/bus.h common/sdbus.h
common/sys.o: common/sys.h common/qtlook.h
common/qtlook.o: common/qtlook.h common/config.h
src/main.o: common/qtlook.h
apps/cpl/looks.o: common/qtlook.h
$(COMMON_OBJ): common/draw.h common/font.h common/icons.h common/config.h common/ui.h common/i18n.h common/mime.h common/folderopts.h common/openwith.h common/input.h common/autostart.h common/version.h common/pads.h common/hotkeys.h common/image.h common/monitors.h common/evsound.h
src/menu.o: common/ui_internal.h common/effects.h
common/browse.o common/browse_bars.o common/browse_list.o common/browse_ops.o common/browse_tree.o: common/browse_internal.h
common/ui.o common/ui_draw.o common/ui_list.o common/ui_edit.o common/ui_scroll.o common/ui_drop.o common/ui_menu.o common/ui_keys.o common/ui_input.o common/ui_dialog.o: common/ui_internal.h common/effects.h
apps/explorer/imaging.o: common/job.h
$(EXP_OBJ): apps/explorer/explorer.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h
apps/explorer/desktop.o apps/explorer/desktop_draw.o apps/explorer/desktop_ops.o apps/explorer/desktop_input.o: apps/explorer/desktop_internal.h
apps/explorer/main.o apps/explorer/bars.o apps/explorer/volumes.o apps/explorer/find.o apps/explorer/tabs.o apps/explorer/ops.o apps/explorer/dnd.o apps/explorer/props.o apps/explorer/menus.o apps/explorer/preview.o: apps/explorer/window.h
apps/explorer/peek.o apps/explorer/preview.o: apps/explorer/peek.h
apps/explorer/peek.o apps/folio/thumb.o: common/thumbs.h
$(CPL_OBJ): common/spell.h common/hwinfo.h common/games.h common/drvopts.h common/job.h common/padcfg.h apps/cpl/cpl.h apps/cpl/driveropts.h apps/cpl/gameshort.h apps/cpl/xrandr.h apps/cpl/xserver.h apps/cpl/modelines.h apps/cpl/edid.h common/evsound.h common/bus.h common/i18n.h common/ui.h common/draw.h common/font.h common/icons.h common/config.h

# try it in a window of its own: Xephyr on your desktop, Deskpad inside
run: deskpad testwin
	Xephyr :9 -screen 1024x768 -no-host-grab & sleep 1; \
	DISPLAY=:9 ./deskpad & sleep 0.5; \
	DISPLAY=:9 ./testwin & DISPLAY=:9 ./testwin --kind grid --title "My Documents" & wait

# the session file goes where display managers (LightDM, SDDM, GDM, ly...) look for X sessions
install: libdeskpad.so $(BIN) $(GREETER_BIN) $(NTFS_BIN) deskpad-fragscan deskpad-mediakey xdg-desktop-portal-deskpad games-libs $(MO)
	set -e; for p in $(BIN); do install -Dm755 $$p "$(DESTDIR)$(PREFIX)/bin/$$p"; done
	set -e; for r in $(RENAMED); do ln -sf $${r#*:} "$(DESTDIR)$(PREFIX)/bin/$${r%:*}"; done
	set -e; for f in $(DESKTOP); do install -Dm644 $$f "$(DESTDIR)$(PREFIX)/share/applications/$${f##*/}"; done
	rm -f "$(DESTDIR)$(PREFIX)/share/applications/deskpad-volume.desktop"   # (Volume Control's, till 4.3: it's the speaker's now)
	install -Dm755 deskpad-fragscan "$(DESTDIR)$(LIBDIR)/deskpad-fragscan"
	if [ -n "$(NTFS_BIN)" ]; then install -Dm755 deskpad-udefrag "$(DESTDIR)$(LIBDIR)/deskpad-udefrag"; fi
	install -Dm755 deskpad-mediakey "$(DESTDIR)$(LIBDIR)/deskpad-mediakey"
	install -Dm755 xdg-desktop-portal-deskpad "$(DESTDIR)$(LIBDIR)/xdg-desktop-portal-deskpad"
	install -Dm644 data/deskpad.portal "$(DESTDIR)$(PREFIX)/share/xdg-desktop-portal/portals/deskpad.portal"
	install -Dm644 data/deskpad-portals.conf "$(DESTDIR)$(PREFIX)/share/xdg-desktop-portal/deskpad-portals.conf"
	install -dm755 "$(DESTDIR)$(PREFIX)/share/dbus-1/services"
	sed 's|@LIBDIR@|$(LIBDIR)|g' data/org.freedesktop.impl.portal.desktop.deskpad.service.in > "$(DESTDIR)$(PREFIX)/share/dbus-1/services/org.freedesktop.impl.portal.desktop.deskpad.service"
	chmod 644 "$(DESTDIR)$(PREFIX)/share/dbus-1/services/org.freedesktop.impl.portal.desktop.deskpad.service"
	set -e; for h in $(HELPERS); do install -Dm755 data/$$h "$(DESTDIR)$(LIBDIR)/$$h"; done
	set -e; for l in libdeskpad.so $(GAMES_LIBS); do install -Dm755 $$l "$(DESTDIR)$(LIBDIR)/$$l"; done
	install -dm755 "$(DESTDIR)$(LAYERDIR)"
	sed 's|@LIBDIR@|$(LIBDIR)|g' daemons/games/VkLayer_deskpad.json.in > "$(DESTDIR)$(LAYERDIR)/VkLayer_deskpad.json"
	chmod 644 "$(DESTDIR)$(LAYERDIR)/VkLayer_deskpad.json"
	install -Dm644 data/deskpad-lock.pam "$(DESTDIR)$(SYSCONFDIR)/pam.d/deskpad-lock"
	install -Dm644 data/deskpad.desktop "$(DESTDIR)$(PREFIX)/share/xsessions/deskpad.desktop"
	# the login screen, when it was built: where LightDM finds greeters, and its settings (kept when they're there
	# already and this isn't a package being made)
	if [ -n "$(GREETER_BIN)" ]; then \
		install -Dm755 deskpad-greeter "$(DESTDIR)$(PREFIX)/bin/deskpad-greeter"; \
		install -Dm644 data/deskpad-greeter.desktop "$(DESTDIR)$(PREFIX)/share/xgreeters/deskpad-greeter.desktop"; \
		if [ -n "$(DESTDIR)" ] || [ ! -e "$(SYSCONFDIR)/deskpad/greeter.conf" ]; then \
			install -Dm644 data/greeter.conf "$(DESTDIR)$(SYSCONFDIR)/deskpad/greeter.conf"; fi; fi
	install -Dm644 apps/media/deskpad-media.thumbnailer "$(DESTDIR)$(PREFIX)/share/thumbnailers/deskpad-media.thumbnailer"
	set -e; for l in $(LANGS); do install -Dm644 po/$$l.mo "$(DESTDIR)$(PREFIX)/share/locale/$$l/LC_MESSAGES/deskpad.mo"; done
	install -Dm644 data/70-deskpad-controllers.rules "$(DESTDIR)$(PREFIX)/lib/udev/rules.d/70-deskpad-controllers.rules"
	install -dm755 "$(DESTDIR)$(PREFIX)/share/polkit-1/actions"
	python3 tools/policy.py data/org.deskpad.policy.in "$(DESTDIR)$(PREFIX)/share/polkit-1/actions/org.deskpad.policy" "$(LIBDIR)" $(LANGS:%=po/%.po)
	chmod 644 "$(DESTDIR)$(PREFIX)/share/polkit-1/actions/org.deskpad.policy"
	# the look: deskpad-gtk (GTK 3 and 4: GTK 4's pictures a link to GTK 3's), and the Deskpad icons and pointers
	# (links kept as links)
	install -dm755 "$(DESTDIR)$(PREFIX)/share/themes/deskpad-gtk" "$(DESTDIR)$(PREFIX)/share/icons"
	install -Dm644 theme/gtk/index.theme "$(DESTDIR)$(PREFIX)/share/themes/deskpad-gtk/index.theme"
	rm -rf "$(DESTDIR)$(PREFIX)/share/themes/deskpad-gtk/gtk-3.0" "$(DESTDIR)$(PREFIX)/share/themes/deskpad-gtk/gtk-4.0"
	cp -R -P theme/gtk/gtk-3.0 theme/gtk/gtk-4.0 "$(DESTDIR)$(PREFIX)/share/themes/deskpad-gtk/"
	rm -rf "$(DESTDIR)$(PREFIX)/share/icons/deskpad" "$(DESTDIR)$(PREFIX)/share/icons/deskpad-classic"
	cp -R -P theme/icons/deskpad theme/icons/deskpad-classic "$(DESTDIR)$(PREFIX)/share/icons/"
	chmod -R u=rwX,go=rX "$(DESTDIR)$(PREFIX)/share/themes/deskpad-gtk" "$(DESTDIR)$(PREFIX)/share/icons/deskpad" "$(DESTDIR)$(PREFIX)/share/icons/deskpad-classic"
	# (the programs' own icons in hicolor too, the theme every other falls back on: menus and docks find them
	# whatever icon theme is chosen)
	set -e; for f in $(HICOLOR_ICONS); do \
		install -Dm644 $$f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/$${f#theme/icons/deskpad/}"; done
	# the sounds: Deskpad's own sound theme
	install -Dm644 theme/sounds/deskpad/index.theme "$(DESTDIR)$(PREFIX)/share/sounds/deskpad/index.theme"
	install -Dm644 theme/sounds/deskpad/CREDITS "$(DESTDIR)$(PREFIX)/share/sounds/deskpad/CREDITS"
	install -m644 -t "$(DESTDIR)$(PREFIX)/share/sounds/deskpad/stereo" -D theme/sounds/deskpad/stereo/*.oga
	# the mark, large (the Deskpad Logo screen saver's)
	install -Dm644 theme/logo.png "$(DESTDIR)$(PREFIX)/share/deskpad/logo.png"
	# the wallpapers and the tiles (Display Properties > Background lists them)
	install -m644 -t "$(DESTDIR)$(PREFIX)/share/deskpad/wallpapers" -D theme/wallpapers/deskpad/*.jpg theme/wallpapers/deskpad/CREDITS
	install -m644 -t "$(DESTDIR)$(PREFIX)/share/deskpad/help" -D help/*.txt
	install -m644 -t "$(DESTDIR)$(PREFIX)/share/deskpad/emoji" -D data/emoji/*.txt data/emoji/CREDITS
	install -m644 -t "$(DESTDIR)$(PREFIX)/share/deskpad/wallpapers/Tiles" -D theme/wallpapers/deskpad/Tiles/*.png
	# (the icons' cache, so GTK programs needn't search the folders when they start; packages get it from
	# their own hook, as Arch's gtk-update-icon-cache does)
	if [ -z "$(DESTDIR)" ] && command -v gtk-update-icon-cache >/dev/null; then \
		gtk-update-icon-cache -qtf "$(PREFIX)/share/icons/deskpad"; \
		gtk-update-icon-cache -qtf "$(PREFIX)/share/icons/deskpad-classic"; \
		gtk-update-icon-cache -qtf "$(PREFIX)/share/icons/hicolor"; fi
	@[ -n "$(DESTDIR)" ] || $(MAKE) -s --no-print-directory fontcheck

# (said after installing by hand: a package has it among what it needs)
fontcheck:
	@if command -v fc-list >/dev/null && [ -z "$$(fc-list 'Liberation Sans')" ]; then \
		echo; echo "The Liberation fonts weren't found. Without them, some of Deskpad's text may come out in another font."; \
		echo "They're in fonts-liberation (Debian, Ubuntu, Mint), liberation-sans-fonts (Fedora), liberation-fonts (openSUSE)"; \
		echo "or ttf-liberation (Arch). Then log off and on."; fi

# the theme's pictures and sounds, made again from their scripts (needs Python 3 and Pillow; for the sounds numpy,
# scipy and ffmpeg; the results are shipped)
theme:
	python3 theme/gtk/make-assets.py
	python3 theme/icons/make-icons.py
	python3 theme/cursors/make-cursors.py
	python3 theme/sounds/make-sounds.py
	python3 theme/wallpapers/make-wallpapers.py

uninstall:
	for p in $(BIN); do rm -f "$(DESTDIR)$(PREFIX)/bin/$$p"; done
	for r in $(RENAMED); do rm -f "$(DESTDIR)$(PREFIX)/bin/$${r%:*}"; done
	for f in $(DESKTOP); do rm -f "$(DESTDIR)$(PREFIX)/share/applications/$${f##*/}"; done
	for h in deskpad-fragscan deskpad-udefrag deskpad-mediakey xdg-desktop-portal-deskpad $(HELPERS) libdeskpad.so $(GAMES_LIBS); do rm -f "$(DESTDIR)$(LIBDIR)/$$h"; done
	rm -f "$(DESTDIR)$(PREFIX)/share/xdg-desktop-portal/portals/deskpad.portal" \
	      "$(DESTDIR)$(PREFIX)/share/xdg-desktop-portal/deskpad-portals.conf" \
	      "$(DESTDIR)$(PREFIX)/share/dbus-1/services/org.freedesktop.impl.portal.desktop.deskpad.service"
	rm -f "$(DESTDIR)$(LAYERDIR)/VkLayer_deskpad.json" "$(DESTDIR)$(SYSCONFDIR)/pam.d/deskpad-lock" \
	      "$(DESTDIR)$(PREFIX)/share/xsessions/deskpad.desktop" "$(DESTDIR)$(PREFIX)/share/thumbnailers/deskpad-media.thumbnailer" \
	      "$(DESTDIR)$(PREFIX)/lib/udev/rules.d/70-deskpad-controllers.rules" "$(DESTDIR)$(PREFIX)/share/polkit-1/actions/org.deskpad.policy"
	rm -f "$(DESTDIR)$(PREFIX)/bin/deskpad-greeter" "$(DESTDIR)$(PREFIX)/share/xgreeters/deskpad-greeter.desktop" \
	      "$(DESTDIR)$(SYSCONFDIR)/deskpad/greeter.conf"
	rmdir "$(DESTDIR)$(SYSCONFDIR)/deskpad" 2>/dev/null || true
	for l in $(LANGS); do rm -f "$(DESTDIR)$(PREFIX)/share/locale/$$l/LC_MESSAGES/deskpad.mo"; done
	for f in $(HICOLOR_ICONS); do rm -f "$(DESTDIR)$(PREFIX)/share/icons/hicolor/$${f#theme/icons/deskpad/}"; done
	rm -rf "$(DESTDIR)$(PREFIX)/share/themes/deskpad-gtk" "$(DESTDIR)$(PREFIX)/share/icons/deskpad" "$(DESTDIR)$(PREFIX)/share/icons/deskpad-classic" "$(DESTDIR)$(PREFIX)/share/sounds/deskpad" \
	       "$(DESTDIR)$(PREFIX)/share/deskpad/wallpapers" "$(DESTDIR)$(PREFIX)/share/deskpad/logo.png" "$(DESTDIR)$(PREFIX)/share/deskpad/help" "$(DESTDIR)$(PREFIX)/share/deskpad/emoji"
	rmdir "$(DESTDIR)$(LIBDIR)" "$(DESTDIR)$(PREFIX)/share/deskpad" 2>/dev/null || true

clean:
	rm -f $(wildcard */*.d */*/*.d */*.o */*/*.o) $(BIN) deskpad-greeter deskpad-fragscan deskpad-udefrag deskpad-mediakey xdg-desktop-portal-deskpad testwin xstress xglitch \
	      $(SAN_STAMP) libdeskpad.so $(GAMES_LIBS) $(MO)

.PHONY: all run install uninstall clean theme pot translations games-libs stress glitch check soak fontcheck
