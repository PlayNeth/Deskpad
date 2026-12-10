# Deskpad

A lightweight, floating X11 desktop environment built around a Windows 2000-style interface, written in C and Xlib with an XLibre-first focus. Deskpad ships as a complete desktop suite—window manager, taskbar, Start menu, desktop icons, file manager, Control Panel, GTK 3/4 theme, icon/cursor/sound themes, system daemons, native `xdg-desktop-portal` backend, and everyday utilities—without requiring a compositor.

## Screenshots

| Desktop & Start Menu | File Explorer |
| :---: | :---: |
| ![Deskpad Desktop and Start Menu](docs/screenshots/desktop.png) | ![Deskpad File Explorer](docs/screenshots/explorer.png) |

| Control Panel & Display Properties | Built-in Applications |
| :---: | :---: |
| ![Deskpad Control Panel and Display Properties](docs/screenshots/control-panel.png) | ![Deskpad Paint, Calculator, and Task Manager](docs/screenshots/apps.png) |

## Components

### Core Desktop
- **Window Manager (`deskpad`, `deskpadctl`)** — floating X11/XLibre window manager with classic 3D title bars, window snapping, Alt-drag, per-application window rules, virtual desktops, Alt+Tab switcher, Run dialog, Start menu, Quick Launch, notification area (XEmbed tray), and menu fade/scroll/shadow effects without a compositor.
- **File Explorer & Desktop (`deskpad-explorer`)** — desktop icons, Recycle Bin, multi-tab Explorer with folder tree, Thumbnails / Large Icons / Small Icons / List / Details views, drag-and-drop with translucent previews, My Computer with removable drives, Android/MTP mounting (`aft-mtp-mount` / `gvfs-mtp`), SMB/SFTP network locations, `.exe` icon extraction, and Windows-style Open / Save As dialogs.
- **Control Panel (`deskpad-control`)** — Display, Themes & Appearance (including GTK 3/4 theme checks), Taskbar and Start Menu, Power Options, Sounds and Multimedia, Mouse, Keyboard, Date/Time, Regional Options, Users and Passwords, System, Printers, Scheduled Tasks, Game Controllers, 3D Graphics profiles, and X Server settings.
- **Desktop Portal (`xdg-desktop-portal-deskpad`)** — native `sd-bus` portal implementing FileChooser, Screenshot, PickColor, and Settings for GTK, Qt, and Flatpak applications.

### System Daemons & Integration
- **Notifications & Battery (`deskpad-notify`)** — `org.freedesktop.Notifications` balloons, notification center, and UPower/sysfs battery tray and alarms (including wireless peripherals and controllers).
- **Volume (`deskpad-volume`)** — system tray volume slider and mixer for PipeWire/PulseAudio.
- **Network & Bluetooth (`deskpad-connections`)** — tray icons and configuration for NetworkManager, `iwd`, WireGuard, OpenVPN, mobile broadband, and BlueZ.
- **Polkit Agent (`deskpad-polkit`)** — native authentication prompt.
- **Screen Lock & Savers (`deskpad-lock`)** — PAM-backed lock screen with classic screensavers (Blank, Starfield, Mystify, Marquee, Deskpad Logo).
- **Controller Service (`deskpad-pads`)** — gamepad mapping, gyro-to-mouse/stick, touchpad, and DualSense adaptive triggers.
- **3D Graphics Runner (`deskpad-run`, `libdeskpad_gl.so`, `libVkLayer_deskpad.so`)** — per-game OpenGL and Vulkan overrides (anisotropic filtering, MSAA, frame rate limit).

### Applications & Utilities
- **Productivity & Editing:** Notepad (`deskpad-notepad`), Paint (`deskpad-paint`), Document Viewer (`deskpad-pdf`), Calculator (`deskpad-calc`), Sticky Notes (`deskpad-notes`), Character Map (`deskpad-charmap`), Clipboard History (`deskpad-clipboard`), Archives (`deskpad-archive`).
- **Media & Capture:** Media Player & Picture Viewer (`deskpad-media`, plus freedesktop thumbnailer and MPRIS), Screenshot & Annotation Editor (`deskpad-screenshot`), Sound Recorder (`deskpad-recorder`).
- **System Administration:** Task Manager (`deskpad-taskmgr`, including GPU & hardware sensors), Add/Remove Programs (`deskpad-programs`, with pacman/AUR support, interactive prompts, Arch news, orphan & cache cleanup, and tray update checker), Disk Management (`deskpad-disks`), Disk Defragmenter (`deskpad-defrag`), Disk Cleanup (`deskpad-cleanup`), Device Manager (`deskpad-devices`), Services (`deskpad-services`), Event Viewer (`deskpad-events`), System Information (`deskpad-sysinfo`), Firewall (`deskpad-firewall`), Security Center (`deskpad-security`).
- **Accessories & Accessibility:** Alarms & Clock (`deskpad-clock`), Magnifier (`deskpad-magnifier`), On-Screen Keyboard (`deskpad-osk`), First-Run Welcome Wizard (`deskpad-welcome`).

### Theme & Localization
- Includes `deskpad-gtk` (GTK 3 and GTK 4), the `deskpad` icon theme, pointer theme, wallpapers, and event sound theme.
- Ships with English (`en`) and Brazilian Portuguese (`pt_BR`) translations.

## Building & Installing

### Arch Linux (Recommended)
```bash
git clone https://github.com/PlayNeth/Deskpad.git
cd Deskpad/arch
makepkg -si
```

### Other Linux Distributions
Install the required development libraries (`libx11`, `libxrender`, `libxext`, `libxi`, `libxcursor`, `libxrandr`, `libxtst`, `libxfixes`, `libxcomposite`, `libxdamage`, `fontconfig`, `freetype2`, `harfbuzz`, `fribidi`, `libpng`, `libjpeg`, `pam`, `libsystemd` or `libelogind`/`basu`, `libpulse`, `ffmpeg`, `vulkan-headers`, `pkg-config`, and `python3`), then build and install:

```bash
make -j$(nproc) PREFIX=/usr
sudo make PREFIX=/usr install
```

Select **Deskpad** from your display manager (LightDM, SDDM, GDM, ly, etc.) or start it from `~/.xinitrc` with `exec deskpad`.

To preview Deskpad nested inside your current session using Xephyr:
```bash
make run
```

See [arch/PKGBUILD](arch/PKGBUILD) for the full list of optional runtime packages (e.g. `udisks2`, `android-file-transfer`, `poppler`, `cups`, `networkmanager`, `bluez`, `clamav`, `ufw`, `7zip`, `xdg-desktop-portal`).

## Credits & License

Deskpad is licensed under the **GNU General Public License v3.0 or later** ([LICENSE](LICENSE)).

- `theme/sounds/deskpad/stereo/trash-empty.oga` is derived from `sound-theme-freedesktop`'s `trash-empty.oga` (Berklee College of Music Sampling Archive, CC-BY-3.0; see `theme/sounds/deskpad/CREDITS`).
