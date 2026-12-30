#!/usr/bin/env python3
"""The Deskpad icon theme: Deskpad's own pictures (smooth.py draws them), at 16 pixels to 128, under all the names they
go by; and the classic ones (classic.py), a theme of their own over it; and the small ones of one colour that newer GTK programs
ask for (symbolic.py), the same for both. What isn't here comes from Adwaita (Inherits).

    python3 make-icons.py        (writes deskpad/ and deskpad-classic/ next to itself; needs Pillow and cairocffi)
"""
import os
import shutil

import classic
import smooth
import symbolic

HERE = os.path.dirname(os.path.abspath(__file__))
SIZES = (16, 20, 22, 24, 32, 48, 64, 96, 128)
CLASSIC_SIZES = SIZES[:-1]

# a folder of the theme's -> its pictures (as smooth.py names them) and the other names each has. No other program's
# own name is here: each keeps its icon (and common/icons.c says which of these stands in for one that has none)
NAMES = {
    "places": {
        "folder": "inode-directory folder-remote",
        "folder-open": "folder-drag-accept",
        "user-home": "",
        "folder-documents": "",
        "folder-music": "",
        "folder-pictures": "",
        "folder-videos": "",
        "folder-download": "",
        "folder-publicshare": "",
        "folder-templates": "",
        "user-bookmarks": "",
        "user-desktop": "folder-desktop",
        "user-trash": "user-trash-empty",
        "user-trash-full": "",
    },
    "devices": {
        "computer": "computer-laptop",
        "drive-harddisk": "drive-harddisk-system drive-multidisk",
        "media-optical": "drive-optical media-optical-cd-audio media-optical-dvd",
        "input-keyboard": "",
        "input-mouse": "",
        "printer": "",
        "network-wired": "network-workgroup network-server",
        "camera-photo": "applets-screenshooter accessories-screenshot",
        "audio-input-microphone": "",
        "drive-removable-media": "drive-removable-media-usb media-removable media-flash",
        "phone": "smartphone pda",
        "input-touchpad": "input-tablet",
        "audio-speakers": "multimedia-player",
        "audio-card": "",
        "input-gaming": "",
        "audio-headphones": "audio-headset",
        "scanner": "scanner-photo deskpad-scanner",
        "cpu": "processor deskpad-chip",
        "video-card": "deskpad-video-card",
        "usb": "deskpad-usb",
    },
    "mimetypes": {
        "application-x-cd-image": "application-x-iso9660-image application-x-raw-disk-image",
        "text-x-generic": "text-plain text-x-readme application-x-generic text-x-changelog",
        "application-octet-stream": "unknown",
        "text-html": "application-xhtml+xml text-xml application-xml",
        "image-x-generic": "image-png image-jpeg image-gif image-bmp image-svg+xml image-webp",
        "audio-x-generic": "audio-mpeg audio-x-wav audio-flac audio-ogg audio-x-vorbis+ogg",
        "video-x-generic": "video-mp4 video-x-matroska video-webm video-x-msvideo",
        "font-x-generic": "font-ttf font-otf",
        "package-x-generic":
            "application-x-archive application-x-compressed-tar application-zip application-x-7z-compressed "
            "application-x-rar application-x-xz-compressed-tar application-gzip application-x-bzip-compressed-tar "
            "application-x-zstd-compressed-tar",
        "text-x-script": "application-x-shellscript text-x-python application-x-perl",
        "text-x-csrc":
            "text-x-chdr text-x-c++src text-x-c++hdr text-x-source text-x-java text-x-makefile "
            "application-javascript text-css application-json text-x-rust",
        "deskpad-wallpaper-tile": "",
        "application-x-executable":
            "application-x-sharedlib application-x-object application-x-msi application-x-ms-dos-executable "
            "application-x-appimage",
        "application-pdf": "application-postscript",
        "x-office-document":
            "application-msword application-vnd.oasis.opendocument.text application-rtf "
            "application-vnd.openxmlformats-officedocument.wordprocessingml.document "
            "application-vnd.openxmlformats-officedocument.wordprocessingml.template application-vnd.oasis.opendocument.text-template",
        "x-office-spreadsheet":
            "application-vnd.ms-excel application-vnd.oasis.opendocument.spreadsheet text-csv "
            "application-vnd.openxmlformats-officedocument.spreadsheetml.sheet "
            "application-vnd.openxmlformats-officedocument.spreadsheetml.template application-vnd.oasis.opendocument.spreadsheet-template",
        "x-office-presentation":
            "application-vnd.ms-powerpoint application-vnd.oasis.opendocument.presentation "
            "application-vnd.openxmlformats-officedocument.presentationml.presentation "
            "application-vnd.openxmlformats-officedocument.presentationml.slideshow "
            "application-vnd.openxmlformats-officedocument.presentationml.template application-vnd.oasis.opendocument.presentation-template",
        "application-x-desktop": "application-x-theme",
        "application-x-bittorrent": "application-x-addon application-x-firmware",
    },
    "apps": {
        "preferences-desktop-wallpaper": "preferences-desktop-display video-display",
        "preferences-desktop-keyboard": "preferences-desktop-keyboard-shortcuts",
        "preferences-desktop-mouse": "preferences-desktop-peripherals",
        "preferences-system-network": "network-transmit-receive preferences-system-network-proxy",
        "applications-games": "",
        "accessories-archiver": "",
        "utilities-terminal": "deskpad-cmd terminal",
        "system-file-manager": "deskpad-explorer",
        "preferences-system": "preferences-desktop deskpad-control",
        "preferences-desktop-theme": "preferences-desktop-color applications-graphics",
        "system-run": "application-x-executable-run",
        "system-search": "edit-find search",
        "deskpad-magnifier": "zoom accessories-magnifier",
        "deskpad-copytext": "",
        "web-browser": "internet-web-browser",
        "image-viewer": "",
        "help-browser": "help-contents help-about system-help",
        "accessories-text-editor": "text-editor",
        "accessories-calculator": "",
        "multimedia-video-player": "",
        "multimedia-audio-player": "",
        "applications-other":
            "application-default-icon applications-utilities applications-system applications-accessories "
            "applications-internet applications-office applications-development applications-multimedia "
            "applications-science applications-education",
        "system-software-install": "system-software-update software-update-available",
        "utilities-system-monitor": "",
        "preferences-system-power": "preferences-system-power-management",
        "preferences-desktop-sound": "multimedia-volume-control",
        "preferences-system-time": "preferences-system-date x-office-calendar clock",
        "system-users": "preferences-desktop-user user-info avatar-default",
        "appointment-soon": "appointment-new",
        "preferences-desktop-locale": "preferences-desktop-language",
        "deskpad-taskbar": "",
        "deskpad": "start-here distributor-logo",
        "deskpad-cleanup": "",
        "deskpad-programs": "",
        "deskpad-programs-add": "",
        "deskpad-programs-update": "",
        "deskpad-devices": "",
        "deskpad-services": "preferences-system-services",
        "deskpad-events": "",
        "deskpad-sysinfo": "",
        "deskpad-charmap": "accessories-character-map",
        "deskpad-emoji": "",
        "deskpad-notes": "accessories-notes",
        "deskpad-recorder": "audio-recorder",
        "deskpad-write": "accessories-word-processor wordpad deskpad-wordpad",
        "deskpad-sheet": "accessories-spreadsheet",
        "deskpad-show": "accessories-presentation",
        "deskpad-folio": "accessories-document-viewer evince deskpad-pdf",
        "deskpad-camera": "camera-web webcam",
        "deskpad-fonts": "preferences-desktop-font",
        "deskpad-screenrec": "screen-recorder",
        "deskpad-clock": "alarm-clock",
        "deskpad-osk": "",
        "preferences-desktop-accessibility": "",
        "deskpad-admin": "preferences-system-administration",
        "deskpad-firewall": "",
        "deskpad-security": "",
        "deskpad-defrag": "",
        "deskpad-moviemaker": "",
    },
    "status": {
        "network-idle": "network-wired-symbolic-fallback network-offline",
        "audio-volume-medium": "",
        "audio-volume-high": "",
        "audio-volume-low": "",
        "audio-volume-muted": "audio-volume-off",
        "network-wireless": "network-wireless-connected",
        "network-wireless-signal-none": "",
        "network-wireless-signal-weak": "",
        "network-wireless-signal-ok": "",
        "network-wireless-signal-good": "",
        "network-wireless-signal-excellent": "",
        "network-wireless-offline": "",
        "network-wired-disconnected": "",
        "deskpad-notify": "",
        "deskpad-notify-new": "",
        "deskpad-notify-quiet": "",
        "deskpad-awake": "",
        "bluetooth-disabled": "",
        "bluetooth": "bluetooth-active preferences-bluetooth",
        "notifications-disabled": "notification-disabled weather-clear-night",
        "display-brightness": "weather-clear",
        "dialog-information": "gtk-dialog-info dialog-info",
        "dialog-warning": "gtk-dialog-warning important",
        "dialog-error": "gtk-dialog-error process-stop dialog-cancel",
        "dialog-question": "gtk-dialog-question",
        "dialog-password": "channel-secure security-high system-lock-screen",
        "image-missing": "image-loading",
        "battery": "battery-full battery-good battery-full-charged",
        "battery-low": "battery-caution",
        "mail-unread": "mail-message-new emblem-mail",
    },
    "actions": {
        "document-open": "document-open-recent folder-open-symbolic-fallback",
        "document-print": "",
        "zoom-in": "",
        "zoom-out": "",
        "view-refresh": "view-refresh-symbolic-fallback",
        "system-reboot": "system-restart",
        "media-record": "",
        "system-suspend": "system-hibernate",
        "mail-send": "mail-reply-sender",
        "go-previous": "",
        "go-next": "go-jump",
        "go-down": "",
        "go-home": "",
        "go-up": "go-top",
        "document-new": "window-new tab-new",
        "folder-new": "",
        "document-save": "document-save-as media-floppy",
        "document-print-preview": "",
        "edit-cut": "",
        "edit-copy": "",
        "edit-paste": "",
        "edit-delete": "list-remove-all",
        "window-close": "application-exit gtk-close edit-clear edit-clear-all",
        "edit-undo": "document-revert",
        "edit-redo": "",
        "list-add": "add contact-new",
        "list-remove": "remove",
        "document-properties": "preferences-other configure",
        "system-shutdown": "system-shutdown-panel gnome-shutdown",
        "system-log-out": "gnome-logout",
        "media-playback-start": "",
        "media-playback-pause": "",
        "media-playback-stop": "",
        "media-seek-backward": "",
        "media-seek-forward": "",
        "media-skip-backward": "",
        "media-skip-forward": "",
        "media-playlist-repeat": "",
        "edit-select-all": "",
        "bookmark-new": "",
        "view-list": "view-list-details",
        "view-grid": "view-list-icons",
        "deskpad-tool-select": "",
        "deskpad-tool-freeselect": "",
        "deskpad-tool-select-ellipse": "",
        "deskpad-tool-eraser": "",
        "deskpad-tool-fill": "",
        "deskpad-tool-picker": "",
        "deskpad-tool-pencil": "",
        "deskpad-tool-brush": "",
        "deskpad-tool-airbrush": "",
        "deskpad-tool-text": "",
        "deskpad-tool-line": "",
        "deskpad-tool-arrow": "",
        "deskpad-tool-curve": "",
        "deskpad-tool-rectangle": "",
        "deskpad-tool-roundrect": "",
        "deskpad-tool-ellipse": "",
        "deskpad-tool-polygon": "",
        "deskpad-tool-move": "",
        "deskpad-tool-wand": "",
        "deskpad-tool-crop": "",
        "deskpad-tool-gradient": "",
        "deskpad-tool-hand": "",
        "deskpad-tool-marker": "",
        "deskpad-tool-pixelate": "",
        "deskpad-tool-counter": "",
        "deskpad-tool-painter": "",
        "deskpad-tool-filter": "",
        "deskpad-tool-freeze": "",
        "deskpad-tool-chart": "",
    },
}
CONTEXTS = {"places": "Places", "devices": "Devices", "mimetypes": "MimeTypes", "apps": "Applications",
            "status": "Status", "actions": "Actions"}


def small_ones(out):
    """symbolic.py's, as SVG: a folder for each kind, like the sizes'"""
    shutil.rmtree(out, ignore_errors=True)
    count = 0
    for ctx in symbolic.ICONS:
        os.makedirs(os.path.join(out, ctx))
        for name, svg in symbolic.pictures(ctx).items():
            path = os.path.join(out, ctx, name + ".svg")
            if svg.startswith("<"):
                with open(path, "w") as f:
                    f.write(svg)
                count += 1
            else:
                os.symlink(svg + ".svg", path)
    print(f"symbolic: {count} pictures")


def write(theme, title, inherits, sizes, names, draw):
    """a theme's folders: draw(name, size) gives a picture, None: it has none of that one"""
    out = os.path.join(HERE, theme)
    # (only the icons' own folders are made again: the pointers live beside them, in cursors, from make-cursors.py)
    for size in sizes:
        shutil.rmtree(os.path.join(out, f"{size}x{size}"), ignore_errors=True)
    dirs = [(size, ctx) for size in sizes for ctx in CONTEXTS]
    count = 0
    for size, ctx in dirs:
        folder = os.path.join(out, f"{size}x{size}", ctx)
        os.makedirs(folder)
        for name, others in names[ctx].items():
            image = draw(name, size)
            if not image:
                continue
            image.save(os.path.join(folder, name + ".png"), optimize=True)
            count += 1
            for other in others.split():
                os.symlink(name + ".png", os.path.join(folder, other + ".png"))
    with open(os.path.join(out, "index.theme"), "w") as f:
        f.write(f"[Icon Theme]\nName={title}\nComment=Deskpad's icons, in the manner of Windows 2000\n"
                f"Inherits={inherits}\nExample=folder\n")
        # (none of the pictures goes by a name of the small ones' too: GTK would take it, in all its colours, for theirs)
        small = [f"symbolic/{ctx}" for ctx in symbolic.ICONS]
        f.write("Directories=" + ",".join([f"{size}x{size}/{ctx}" for size, ctx in dirs] + small) + "\n\n")
        for size, ctx in dirs:   # (bigger than the biggest: that one, grown)
            kind = f"Scalable\nMinSize={size - 31}\nMaxSize=512" if size == sizes[-1] else "Fixed"
            f.write(f"[{size}x{size}/{ctx}]\nSize={size}\nContext={CONTEXTS[ctx]}\nType={kind}\n\n")
        for ctx in symbolic.ICONS:
            f.write(f"[symbolic/{ctx}]\nSize=16\nMinSize=8\nMaxSize=512\nContext={CONTEXTS[ctx]}\nType=Scalable\n\n")
    print(f"{theme}: {count // len(sizes)} pictures, {len(sizes)} sizes")


def modern(name, size):
    if smooth.cut_off(name, size):
        raise SystemExit(f"{name} at {size}: it's cut off at the picture's edge")
    pen = smooth.Pen(size)
    smooth.PICTURES[name](pen)
    return pen.image()


def pixels(name, size):
    pen = classic.Pen(size)
    classic.ICONS[name][1](pen)
    return pen.img


def main():
    named = [n for pictures in NAMES.values() for n in pictures]
    if sorted(named) != sorted(smooth.PICTURES):
        raise SystemExit("no name, or no picture: " + ", ".join(sorted(set(named) ^ set(smooth.PICTURES))))
    write("deskpad", "Deskpad", "Adwaita,hicolor", SIZES, NAMES, modern)
    modern("deskpad", 512).save(os.path.join(HERE, "..", "logo.png"), optimize=True)   # (the screen saver's)
    write("deskpad-classic", "Deskpad Classic", "deskpad,Adwaita,hicolor", CLASSIC_SIZES, NAMES, pixels)
    small_ones(os.path.join(HERE, "deskpad", "symbolic"))
    if not os.path.islink(os.path.join(HERE, "deskpad-classic", "symbolic")):   # (a theme looked in before the one it inherits: its own, then)
        os.symlink("../deskpad/symbolic", os.path.join(HERE, "deskpad-classic", "symbolic"))


if __name__ == "__main__":
    main()
