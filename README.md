# Deskpad

A lightweight **X11 desktop environment** with a Windows 2000-style interface, written in C and Xlib with an XLibre-first focus.

Deskpad ships as a complete desktop suite: window manager, taskbar, Start menu, desktop icons, file manager, Control Panel, GTK 3 and 4 theme, icon, cursor and sound themes, system services, a native `xdg-desktop-portal` backend, everyday utilities, and an office suite. It runs directly on X11 without a compositor.

---

## Contents

- [Screenshots](#screenshots)
- [Requirements](#requirements)
- [Installing](#installing)
- [Uninstalling](#uninstalling)
- [What it does](#what-it-does)
- [Keyboard shortcuts](#keyboard-shortcuts)
- [Testing](#testing)
- [Project layout](#project-layout)
- [How Deskpad is made](#how-deskpad-is-made)
- [License](#license)

---

## Screenshots

| Desktop and Start menu | File Explorer |
| :---: | :---: |
| ![Deskpad Desktop and Start menu](docs/screenshots/desktop.png) | ![Deskpad File Explorer](docs/screenshots/explorer.png) |

| Control Panel and Display Properties | Built-in applications |
| :---: | :---: |
| ![Deskpad Control Panel and Display Properties](docs/screenshots/control-panel.png) | ![Deskpad Paint, Calculator, and Task Manager](docs/screenshots/apps.png) |

| Deskpad Works: Write and Sheet | Deskpad Works: Show and Folio |
| :---: | :---: |
| ![Deskpad Write and Sheet](docs/screenshots/write-sheet.png) | ![Deskpad Show and Folio](docs/screenshots/show-folio.png) |

---

## Requirements

- **X11 / XLibre** on Linux (x86_64).
- **Core libraries** (needed to build and run): `libx11`, `libxrender`, `libxext`, `libxi`, `libxcursor`, `libxrandr`, `libxtst`, `libxfixes`, `libxcomposite`, `libxdamage`, `fontconfig`, `freetype2`, `harfbuzz`, `fribidi`, `libpng`, `libjpeg-turbo`, `pam`, `libsystemd` (or `libelogind` / `basu`, selectable with `BUS_PKG=`), `libpulse`, `ffmpeg`, `vulkan-headers`, `pkg-config`, and `python3` (used to compile `.po` translations and generate the polkit policy; GNU gettext is not required).
- **Fonts:** the Liberation fonts (`ttf-liberation` on Arch, `fonts-liberation` on Debian and Ubuntu, `liberation-sans-fonts` on Fedora, `liberation-fonts` on openSUSE). Deskpad's text is in Tahoma, and in Liberation Sans where Tahoma isn't installed or has no bold.
- **Optional, for building:** `liblightdm-gobject-1` (Deskpad's login screen) and `libntfs-3g` (Disk Defragmenter on NTFS volumes; on Arch it's in `ntfs-3g`, which the package requires). What needs them is left out without them.
- **Optional runtime packages** (used when installed; Deskpad runs without them): `udisks2` (mounting disks in Explorer and Disk Management), `gvfs-mtp` or `android-file-transfer` (Android/MTP phones), `gvfs-smb` and `sshfs` (network shares), `pipewire-pulse` / `wireplumber` (audio tray and sound settings), `networkmanager` or `iwd` and `bluez` (network and Bluetooth tray), `polkit`, `upower`, `power-profiles-daemon`, `poppler-glib` (PDF documents in Deskpad Folio and Explorer's Preview Pane), `djvulibre` (DjVu documents in both), `fcitx5` or `ibus` (typing Chinese, Japanese, Korean and more, in the Start menu and Run too; every program is told which there is when you log on, unless `XMODIFIERS` is already set; or choose one, or none, in Control Panel > Keyboard > Input Locales), `noto-fonts-emoji` (emoji in color, and Emoji's), `cups` (Printers), `7zip` (Archives), `libratbag` (a mouse's own settings: its DPI, polling rate, buttons and lights), `taglib` (a music file's tags in Properties), `enchant` with a dictionary such as `hunspell-en_us` or `aspell-pt` (checking spelling in Deskpad Write, Notepad and Sticky Notes), `languagetool` (checking grammar, on this computer), `tesseract` with a language's data such as `tesseract-data-eng` or `tesseract-data-por` (copying text from the screen), `pandoc-cli` (building Markdown files into web pages in Notepad), `clamav` (Security Center), a hardware-monitoring driver that names the memory's voltage input, such as `nct6687d` on MSI boards (the measured memory voltage in System Information), `ufw` (Firewall), `xdg-desktop-portal`, and `yay` / `pacman-contrib` (Add/Remove Programs on Arch). See [`arch/PKGBUILD`](arch/PKGBUILD) for the full list.

## Installing

### Arch Linux

Install the prebuilt `.pkg.tar.zst` from the release page:

```sh
sudo pacman -U deskpad-5.2.0-1-x86_64.pkg.tar.zst
```

Or build and install from source with `makepkg`:

```sh
git clone https://github.com/PlayNeth/Deskpad.git
cd Deskpad/arch
makepkg -si
```

### Other Linux distributions

Install the development packages listed under [Requirements](#requirements), then build and install:

```sh
make -j$(nproc) PREFIX=/usr
sudo make PREFIX=/usr install
```

### Starting Deskpad

Pick **Deskpad** in your display manager (LightDM, SDDM, GDM, ly, and others), or start it from `~/.xinitrc` with `exec deskpad`.

Deskpad has a login screen of its own for LightDM, `deskpad-greeter` (built when `liblightdm-gobject-1` is installed; on Arch, the `lightdm` package). Installing it changes nothing in LightDM's configuration: to use it, set `greeter-session=deskpad-greeter` under `[Seat:*]` in `/etc/lightdm/lightdm.conf`. Its background, title and keyboard layouts are set in `/etc/deskpad/greeter.conf`, where each key is explained. `deskpad-greeter --test-mode` shows it without LightDM (any user, the password `test`).

To try Deskpad nested inside an existing desktop session using Xephyr:

```sh
make run
```

### Screen tearing

Deskpad doesn't use a compositor, so it's the X server that keeps the screen from tearing, with its driver's `TearFree` option. The recommended setup is **XLibre with the `modesetting` driver**, where it's on by default.

- **XLibre:** nothing to set up.
- **X.Org 26.1 and newer:** on by default too, with `modesetting`.
- **X.Org 21.1**, which many distributions still have: its `modesetting` driver has no such option. Use XLibre, or a driver of your card's own that has it, such as `amdgpu` or `intel`.

Other drivers may have it off. To turn it on, go to **Control Panel > Display > Settings > Advanced > Adapter**, or put `Option "TearFree" "on"` in the card's `Device` section.

## Uninstalling

- **Arch Linux:** `sudo pacman -R deskpad`.
- **Source install:** `sudo make PREFIX=/usr uninstall` from the source tree.

---

## What it does

### Desktop and window manager

- **Window manager (`deskpad`, `deskpadctl`):** floating X11/XLibre window manager with classic 3D title bars, window snapping, Alt-drag, middle-click paste off unless asked for, per-application window rules, virtual desktops, Alt+Tab switcher, Run dialog, Start menu, Quick Launch, XEmbed notification area, and menu fade, scroll and drop-shadow effects without a compositor.
- **Desktop portal (`xdg-desktop-portal-deskpad`):** native `sd-bus` backend implementing FileChooser, Screenshot, PickColor, Settings and Inhibit for GTK, Qt and Flatpak programs.

### File Explorer

- **Desktop and file manager (`deskpad-explorer`):** desktop icons, a picture or a slide show of them behind, Recycle Bin, multi-tab Explorer with folder tree, Thumbnails, Large Icons, Small Icons, List and Details views, a Preview Pane (pictures, films, documents, texts, and sounds to listen to), drag-and-drop with translucent previews, `.exe` icon extraction, renaming several files at once, checksums (MD5, SHA-1, SHA-256) in Properties, and Open and Save As dialogs.
- **Drives and network locations:** My Computer with removable drives, Android/MTP mounting (`gvfs-mtp`, or `aft-mtp-mount` without it), and SMB (`smb://`) and SFTP (`sftp://`) locations.

### Control Panel

- **Unified settings (`deskpad-control`):** Display (resolution, refresh rate, EDID overrides, modelines), Themes and Appearance (including GTK 3/4 theme checks, and the fonts of Deskpad's own title bars, menus, icons and windows), Taskbar and Start Menu, Power Options, Sounds and Multimedia, Mouse (its acceleration is off unless you turn it on), Keyboard (layouts and hot keys), Date/Time, Regional Options, Users and Passwords, System, Printers, Scheduled Tasks, Game Controllers, 3D Graphics profiles, and X Server settings.

### System services and integration

- **Notifications and battery (`deskpad-notify`):** `org.freedesktop.Notifications` balloons, notification center, UPower/sysfs battery tray and alarms (wireless peripherals and gamepads included), Keep Awake, `org.freedesktop.ScreenSaver` for programs that keep the screen on, and a warning when a disk is running out of space.
- **Audio (`deskpad-volume`):** system tray volume for PipeWire and PulseAudio: the output device, and each program's volume, balance and device.
- **Network and Bluetooth (`deskpad-connections`):** tray icons with a pop-up each (the networks in range and the VPNs; the paired devices and their batteries) and configuration for NetworkManager, `iwd`, WireGuard, OpenVPN, mobile broadband and BlueZ.
- **Polkit agent (`deskpad-polkit`):** native password prompt for privileged actions.
- **Login screen (`deskpad-greeter`):** a LightDM greeter in Deskpad's look: the users with their pictures, the password and Caps Lock warning, the session and keyboard layout, Shut Down and Accessibility.
- **Screen lock and screensavers (`deskpad-lock`):** PAM-backed lock screen with classic screensavers (Blank, Starfield, Mystify, Marquee, Deskpad Logo).
- **Controller service (`deskpad-pads`):** gamepad remapping, gyro-to-mouse/stick, touchpad support, and DualSense adaptive triggers.
- **3D graphics runner (`deskpad-run`, `libdeskpad_gl.so`, `libVkLayer_deskpad.so`):** per-game OpenGL and Vulkan overrides (anisotropic filtering, MSAA, frame rate limit), the OpenGL driver's own options (Mesa's driconf), and shortcuts on the desktop to games with their settings.

### Applications and utilities

- **Everyday tools:** Notepad (`deskpad-notepad`), Paint (`deskpad-paint`), Recorder (`deskpad-screenrec`: the screen as video, or the sound alone), Command Prompt (`deskpad-cmd`), Emoji (`deskpad-emoji`: Win+. types one into any program), Fonts (`deskpad-fonts`), Help (`deskpad-help`), Deskpad Write (`deskpad-write`: letters, reports and other documents, in OpenDocument, Word and rich text), Deskpad Sheet (`deskpad-sheet`: spreadsheets, in OpenDocument and Excel), Deskpad Show (`deskpad-show`: presentations, in OpenDocument and PowerPoint), Deskpad Folio (`deskpad-folio`: reads PDF, EPUB, comics, pictures of several pages and DjVu; marks, fills in, signs and rearranges PDFs), Camera (`deskpad-camera`), Scanner and Camera Wizard (`deskpad-scanner`: pictures from a scanner through SANE or a digital camera through gPhoto2), Calculator (`deskpad-calc`), Sticky Notes (`deskpad-notes`), Character Map (`deskpad-charmap`), Clipboard History (`deskpad-clipboard`), Archives (`deskpad-archive`), Media Player and Picture Viewer (`deskpad-media`, with thumbnailer and MPRIS), Screenshot and Annotation Editor (`deskpad-screenshot`), Copy Text from Screen (`deskpad-screenshot --text`: the text in any part of the screen, a picture's or a video's too, read by `tesseract`), Alarms and Clock (`deskpad-clock`), Magnifier (`deskpad-magnifier`), Pick Color (`deskpad-magnifier --pick`: the color of any point of the screen, on the clipboard), On-Screen Keyboard (`deskpad-osk`), and First-Run Welcome Wizard (`deskpad-welcome`).
- **System administration:** Task Manager (`deskpad-taskmgr`, with GPU and hardware sensors), Add/Remove Programs (`deskpad-programs`, pacman/AUR management, interactive prompts, Arch Linux news, orphan and cache cleanup, and configurable update tray), Disk Management (`deskpad-disks`), Disk Defragmenter (`deskpad-defrag`), Disk Cleanup (`deskpad-cleanup`), Device Manager (`deskpad-devices`), Services (`deskpad-services`), Event Viewer (`deskpad-events`), System Information (`deskpad-sysinfo`), Firewall (`deskpad-firewall`), and Security Center (`deskpad-security`).

### Theme and languages

- **Included themes:** `deskpad-gtk` (GTK 3 and GTK 4), the `deskpad` icon theme, pointer theme, wallpapers (Geometry is the default; Deskpad's own and the five landscapes come in 16:9 and 4:3 shapes), and event sound theme.
- **Languages:** English, Brazilian and European Portuguese, Spanish, French, German, Italian, Polish, Russian, Japanese, Simplified and Traditional Chinese, and Arabic (with the desktop mirrored).

---

## Keyboard shortcuts

All shortcuts can be changed or disabled in **Control Panel > Keyboard > Hot Keys**.

| Shortcut | Action |
| :--- | :--- |
| `Super` / `Ctrl+Escape` | Open the Start menu |
| `Alt+Tab` / `Alt+Escape` | Switch or cycle windows |
| `Alt+F4` | Close active window (or Shut Down on the desktop) |
| `Super+E` | Open File Explorer |
| `Super+R` | Run dialog |
| `Super+D` / `Super+M` | Show desktop / minimize all windows |
| `Super+L` | Lock the screen |
| `Super+V` | Clipboard history |
| `Shift+Super+T` | Copy text from the screen (with `tesseract`) |
| `Shift+Super+C` | Pick a color from the screen |
| `Super+G` | Recorder (over a game or anything full screen: its bar) |
| `Alt+Super+R` | Start or stop recording the screen |
| `Alt+Super+P` | Pause or resume the recording |
| `Ctrl+Alt+T` | Command Prompt (or the terminal chosen in Folder Options) |
| `Super+Left` / `Super+Right` | Snap window left or right |
| `Ctrl+Super+Left` / `Right` / `D` / `F4` | Switch, create or close virtual desktops |
| `Ctrl+Shift+Escape` | Task Manager |
| `Print` / `Alt+Print` / `Shift+Print` | Interactive screenshot (area, window or screen) |
| `Super+Print` | Quick screenshot (save to `Pictures/Screenshots` and copy) |
| `Ctrl+Print` | Quick screenshot straight to clipboard |

---

## Testing

`make check` runs the test suite (`tests/run.sh`): Deskpad built with each compiler and with the sanitizers, every program opened at two text sizes, and the tests of its file formats, effects, icons, translations and installing. It works in a folder of its own, takes about half an hour on two cores, and prints one line a step; `make check CHECK="sweep100 mmtest"` runs only those. `make soak SOAK_ARGS="--minutes 480"` uses the desktop over and over for as long as it's told and says whether Deskpad holds more and more of anything. What it checks and what it needs are in [`tests/README.md`](tests/README.md).

`make SANITIZE=1` builds every program with AddressSanitizer and UBSan (`SANITIZE=address` or `SANITIZE=undefined` for one of them). Switching between a sanitized and a normal build rebuilds everything, and `make install` refuses a sanitized build.

`make stress` builds that, then runs the stress test (`tools/stress.sh`):
- Deskpad and its programs run in Xephyr.
- `xstress` sends random input and windows that misbehave on purpose: garbage properties, odd sizes, clients that vanish without closing.
- At the end the session is logged off, so every program exits and LeakSanitizer checks it.
- What the sanitizers found is summed up in `stress-out/<date-time>/summary.txt`.

```sh
make stress                                          # 5 minutes on your desktop
make stress STRESS_ARGS="--minutes 30 --seed 42"     # longer, with a fixed seed
tools/stress.sh --headless --lang pt_BR.UTF-8        # no desktop needed (Xvfb), in Portuguese
```

`make glitch` looks at what the sanitizers and the stress test don't: the screen while the programs are used (`tools/glitch.sh`). Each program is opened on an Xvfb of the run's own, with a throwaway home, and measured:
- **blank**: resized and paged through, is the window ever blank for a moment (a blink)? Does it use the processor doing nothing, or hold more pixmaps and descriptors afterwards?
- **start**: how long until its window, and until the window shows what it goes on showing.
- **keys**: how long a key takes to show, and the longest the program goes without answering.
- **fit**: is the window larger than the screen, or across two monitors (`--monitors 2`)?
- **slow** (asked for with `--only slow`): every outside command takes five seconds; a program that waits for one before it shows or answers is found.

```sh
make glitch                                              # blank, start, keys and fit: about 20 minutes
make glitch GLITCH_ARGS="--only fit --size 800x600"      # one pass, on a small screen
make glitch GLITCH_ARGS="--only fit --size 2048x768 --monitors 2"
```

What's out of the ordinary is listed at the end and in `glitch-out/<date-time>/summary.txt`. Needs Xvfb, `xdotool`, `xorg-xrandr` and `libxres`.

The stress run is shut in, so random clicks can't reach your computer. It runs in a user and mount namespace (`unshare`) where your home, `/tmp`, `/media` and `/mnt` are empty and the source tree is read-only. It has no system bus and no PulseAudio. `systemctl`, `pkexec`, `poweroff` and the like are replaced by stubs that only log the call. Needs Xephyr (`xorg-server-xephyr` or `xlibre-xserver-xephyr`); `--help` lists the options.

---

## Project layout

- `src/`: window manager (`deskpad`)
- `common/`: shared UI toolkit, drawing, text, icons, config, clipboard and bus helpers
- `apps/`: Explorer, Control Panel, everyday utilities and system administration tools
- `daemons/`: notifications, volume, network/Bluetooth, polkit agent, screen lock, controller service, 3D runner and desktop portal
- `theme/`: GTK 3/4 theme, icon theme, cursors, sounds and wallpapers
- `data/`: X session file, helper scripts, polkit actions, PAM and udev rules
- `po/`: translations (`deskpad.pot`, `pt_BR.po`)
- `arch/`: Arch Linux `PKGBUILD`
- `tests/`: the test suite (`run.sh`) and what it runs with
- `tools/`: `deskpadctl`, `mediakey`, `testwin`, the stress test (`stress.sh`, `xstress`) and Python build helpers
- `docs/`: screenshots and documentation

---

## How Deskpad is made

Deskpad is built with AI assistance for writing a good part of the code and debugging X11 and system integration. I steer the work, review the changes and run it daily, backed by automated checks:

- **Sanitizers and stress testing:** `make SANITIZE=1` (AddressSanitizer, UBSan and LeakSanitizer) and `make stress` (`tools/stress.sh`), throwing random input and misbehaving clients in a sandboxed Xephyr session.
- **UI and visual checks:** `make glitch` (`tools/glitch.sh`) checks apps for redraw blinks, startup latency, input stalls, multi-monitor fit and slow external commands.
- **Builds and parsers:** zero-warning fortified builds under both GCC and Clang, plus fuzzing on file, RTF and config parsers and daily desktop use.

---

## License

Deskpad is licensed under the **GNU General Public License v3.0 or later** ([`LICENSE`](LICENSE)).

`theme/sounds/deskpad/stereo/trash-empty.oga` is derived from `sound-theme-freedesktop`'s `trash-empty.oga` (Berklee College of Music Sampling Archive, CC-BY-3.0; see [`theme/sounds/deskpad/CREDITS`](theme/sounds/deskpad/CREDITS)). Where the wallpapers come from is in [`theme/wallpapers/deskpad/CREDITS`](theme/wallpapers/deskpad/CREDITS).

[`apps/defrag/ntfs`](apps/defrag/ntfs), which defragments NTFS volumes, is **UltraDefrag** by Dmitri Arkhangelski, Stefan Pendl and Justin Dearing, in Jean-Pierre André's Linux version (GPL v2 or later), with changes: see [its README](apps/defrag/ntfs/README).
