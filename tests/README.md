# Deskpad's tests

`tests/run.sh` builds Deskpad several ways and checks it. Nothing is installed and nothing in the source tree is
changed: the source is copied to a work folder, built there, and the programs run in a throwaway session (an X
server of its own, a home folder of its own, D-Bus addresses of its own).

## Running

    tests/run.sh                 # everything
    tests/run.sh sweep100 mmtest # only these steps
    tests/run.sh -l              # the steps' names

Run it as an ordinary user, from anywhere. It needs the source to be a git checkout with its history (two steps
read old commits; a shallow clone skips them).

Settings, in the environment:

| Variable | Meaning | Default |
|---|---|---|
| `DESKPAD_TESTS_WORK` | the work folder | `${TMPDIR:-/tmp}/deskpad-tests-$USER` |
| `COMPILERS` | the compilers of the `compilers` step | `gcc clang gcc-14` |
| `JOBS` | make's `-j` | `nproc` |
| `XSERVER` | the X server program | `Xvfb` |
| `BUS=1` | the sweeps with private D-Bus buses and fake services on them (see below) | off |

Running everything empties the work folder first. Running named steps keeps it, and only brings its builds up to
date. The work folder must not be inside the source, and neither path may have a space in it. About 2.5 GB is used
(the builds, and 0.9 GB of pictures `oratest` writes).

## Results

One line per step is printed, and kept in `summary.txt` in the work folder:

    gcc: 0 warnings, 0 errors, exit 0
    asan build: 0
    sweep 100: 0 (0 sanitizer errors, 56 of 61 windows)
    wallcheck: 0 (0 problems)
    mtptest: 4 expected, found 4
    barcheck: 0 (0 problems, 0 ASan)
    psdtest: skipped: needs python's psd_tools
    == 0 with problems, 1 skipped, in 31 min 2 s (logs: /tmp/deskpad-tests-me/log)

- The first number after the name is the step's exit status; the number in brackets counts its problems. A step is
  right when both are 0 (for `mtptest`: when it found 4).
- Each problem is a line in `log/NAME.txt` in the work folder. Builds keep their output in `build.log` in their own
  folder (`asan/`, `plain/`, `cc/gcc/` ...).
- `skipped: needs X` means the step wasn't run because X is missing. It isn't counted as a problem.
- `run.sh` exits 1 when any step had problems, 0 otherwise.
- In a sweep's line, "56 of 61 windows" says how many of the programs showed a window of their own. Five Control
  Panel entries (bluetooth, firewall, network, security, fonts) hand over to another program, so 56 is the usual
  figure; `log/sweep100.txt.windows` lists them.

## The steps

| Step | What it checks |
|---|---|
| `compilers` | builds with each compiler, makepkg's flags (LTO for GCC): no warning, no error. One line per compiler |
| `asan` | builds with AddressSanitizer and UBSan (`asan/`) |
| `plain` | a plain `make` (`plain/`): the programs the other steps run, and the tree `make install` is tried in |
| `sweep100`, `sweep150` | every applet and program of the sanitized build opened in Portuguese, each tab shown, at text size 100% and 150%: no sanitizer report |
| `wallcheck` | the wallpapers and tiles: sizes, seams, names, credits |
| `wallpreview` | Display's background preview against each picture |
| `pocheck` | every `po/*.po`: printf formats, tabs, fuzzy and double entries |
| `helpcheck` | `help/*.txt`: every language has the same topics and lines, links go somewhere, shortcuts are named as the menus name them |
| `iconcheck` | every icon name the code asks for is in Deskpad's icon theme; and every one of its pictures there in the classic set too, at each size; the small icons of one colour as symbolic.py draws them, in both; and none of the modern ones cut off at its edge (with `python-cairocffi`); and each of the Control Panel's items in one of its categories |
| `installcheck` | `make install` into a scratch folder ships everything; `make uninstall` removes it all |
| `roundtrip` | Notepad's files, each encoding and line ending, read and written back; and developer mode asking only tools it knows for their version, never a command of the user's own |
| `syntest` | Notepad's syntax colouring |
| `proof` | the grammar client (on samples kept in the test: no server is used) and the spelling |
| `filetest` | the user's files under ASan: settings and lists saved through a link, on a full disk and over what couldn't be read; addresses escaped; programs started; Explorer's copies, renames and Recycle Bin with dangling links, a folder into itself, names as long as they can be and a disk that fails halfway |
| `sheettest` | Sheet's formulas, number formats, names and files (.xlsx, .ods), under ASan, from the script in `sheettest/book.txt`; damaged .xlsx files, which mustn't open; and what's marked as out of date when a formula it doesn't know reads something else |
| `writetest` | Write's documents (.docx, .odt, rich text) read, saved as one another and read back, under ASan: long names and addresses in other scripts, the line after a table, lists numbered with words, hidden text said to be lost; charts, diagrams, equations and other programs' objects as they came, part by part, and files with those damaged; a chart with 399-letter names |
| `comptest` | the blend modes against a reference |
| `oratest`, `psdtest` | OpenRaster and Photoshop files: round trips, other readers, damaged files |
| `fxtest` | the picture effects against numpy, scipy and Pillow |
| `mmfxtest`, `overtest` | Movie Maker's SSE2 code against its first plain version (taken from git's history), to the bit |
| `mtptest` | Explorer's mounting of phones, against a fake sysfs and stand-in tools |
| `traytest` | the update tray icon, against a fake pacman database |
| `fadetest` | how many frames a menu's fade takes: about 13, not as many as the machine can draw |
| `blinktest` | that nothing gray is seen for a moment where a menu was: over the desktop, a submenu, the Start menu, over Notepad; and that nothing comes over the lock screen's dialog, the lock screen itself least of all; nor any connection to the X server opened by a thread of Deskpad's as keys are typed (`harness/opened.c`), which could stop the whole screen |
| `shadowtest` | menus' shadows, over windows that are still, that change and that move, where they never come and go; those of Sheet, Write, Show, Notepad, Folio, Explorer and Movie Maker as they're used, and the Start menu's over each, a caret blinking under them, and as it's typed in; and the screen as it was once they're gone, at each text size |
| `opentest` | programs opened again as they were left, maximized: in the very moment a window's on the screen it is what it is a moment later, never empty or at another size first |
| `idletest` | every program and applet opened and left alone, and the Start menu over it: neither it, the desktop nor the X server is kept busy (nothing answers itself over and over, or draws what hasn't changed) |
| `soaktest` | what days of use would leave behind: menus, windows, notifications, the clipboard, the slide show, locking, programs, the volume, networks and controllers, each over and over; the programs that are always there mustn't hold more memory, files, threads or things in the X server every time. `make soak SOAK_ARGS="--minutes 480"` goes on for as long as it's told, and says what each held at first and at the end |
| `mousetest` | what a mouse's and a touchpad's acceleration is set to, by what the settings say and when they say nothing (Xvfb's own mouse, given libinput's properties); and that a DualShock 4's or DualSense's touchpad moves the pointer only when it's told to, and nobody else's is touched |
| `awaketest` | when the computer counts as left alone: a game controller (a pipe that says what one says) counts when it's played with, not when it trembles or lies still, and hardly wakes the desktop, unplugged and plugged in again too; programs that ask for the screen to stay on (org.freedesktop.ScreenSaver, the portal's backend, logind's inhibitors, on buses of its own) get it until they take it back, leave or crash, through Deskpad and deskpad-notify started again; password managers are told when the lock screen or the screen saver comes and goes, once each time; the screen saver waits its minute, and goes with a button (under five minutes in all) |
| `slidetest` | the desktop's slide show: its list and order, with sanitizers; one picture after another, by hand and by the clock, shuffled, past what isn't a picture, after logging in again, not under a full-screen program; set up in Display Properties; and what other programs change of it; no connection to the X server opened by a thread meanwhile |
| `exptest` | Explorer's windows and the desktop's icons, driven as they're used: a picture put on the desktop, and several into its slide show; several files renamed at once (thousands of times over with sanitizers, too), and that undone; a file's checksums, against `md5sum`, `sha1sum` and `sha256sum`, and the page that shows and compares them; tabs that were closed, opened again; the Preview Pane: what it shows of each kind of file, its width, and an arrow held through many of them; names as long as they get in the copying box and the one that asks whether to replace; and the folder windows open as the session ends, back in the next one: each one's tabs, place, desktop and state, after logging off and after a session cut short, but not a folder that's gone, on a disk that isn't there or that never answers, nor from a broken list, nor when only Deskpad is started again |
| `calctest` | Calculator's Unit Conversion: every unit to and from each other of its kind against what it is by definition, worked out with fractions, and numbers as they're typed in different countries, with sanitizers; then its window: as it's typed, the units the other way round, copied, taken back to the calculator, remembered |
| `desktest` | what's by the clock, used on an X server of its own with time going faster: the Action Center's buttons (what they open, and that only the left button presses them); Keep Awake (no screen saver, screen turned off or standing by while it's on; its icon, tooltip and menu; for an hour; Deskpad started again, the notifications gone); the low disk space warning (which disks are watched, from made-up mount tables, and when it's said, with sanitizers; then said, clicked, not repeated, on disks as full as the test says); the clock's seconds (each in its time, nothing else of the taskbar drawn) and the calendar's week numbers (against Python's, 1601 to 9999; weeks from Sunday, from Monday, right to left); the additional clocks (every time zone at hundreds of moments against Python's, its files broken, with sanitizers; set in Date/Time Properties, then in the clock's tooltip and calendar, as a desktop that is there writes it); and Magnifier's Pick Color (the very pixel pointed at, in corners too, at each text size; given up; RGB and HSL copied; by its hot key, held down too; one window of it at a time) |
| `montest` | two monitors of different heights side by side: the taskbar on the main one alone, at each edge, hidden and with one on each; the Start menu, the calendar, the Action Center and Run opening on its monitor; windows maximized to what's free of each; what programs are told of it; and all of it following when another is made the main one, the screen's size as it was |
| `fulltest` | full-screen windows, with a pretend game: where one is once it's a window again, whatever place, size and limits it asked for meanwhile; and the taskbar under it, always on top or not, with another of its windows in front, and only on its own monitor |
| `flashtest` | a window that wants to be looked at: its taskbar button flashes three times and stays lit till it's gone to or no longer asks, whichever way it asks, with icons alone and with labels |
| `voltest` | what a click on the speaker shows, with a pretend sound server (`fake.c`, in the place of `common/sound.c`): a slider, a Mute box and the balance of the device and of each program, each doing its own; the device it all plays on, and one program's, chosen there; programs that start and stop meanwhile, nothing moving while a slider's held or a list is open; more programs than fit, scrolled to; a name that's cut short; what closes it, and what doesn't; and shown without the speaker. And event sounds, with a pretend player: one at a time, a new one stopping the one before, but not a device's |
| `systest` | System Properties, with a network that's made up (`shim.c`): what General and Network Identification say, as their Copy buttons copy it: by cable, by Wi-Fi, through a bridge, with VPNs, with systemd-resolved, with no network, and with another one while it's looked at; and the Taskbar's Hot Keys button, which opens Keyboard at that page, and its picture of the taskbar, where a long name stays inside its button; and along the names under a Control Panel category, the underline goes from one to the next, never back to the category's |
| `nettest` | what a click on the network's icon and on Bluetooth's shows, with a pretend NetworkManager, BlueZ and UPower on a bus of their own (`netd.c`): connected with a key, with a wrong one, to a saved network, let go of; a VPN, connecting by itself, Wi-Fi and airplane mode; a device connected and its battery, from BlueZ, UPower or the kernel, and each with its kind's picture; one icon's pop-up giving way to the other's, and what closes them |
| `fonttest` | the Fonts folder, with fonts made for it (`makefont.py`): each family and style written in its own letters, one of signs in the program's, the same style in two files said once; the words typed, those looked for, one shown; the user's own deleted, a family or a style alone, and the system's not; one that came meanwhile, and one installed |
| `arctest` | Archives' progress, with a 7-Zip that's slow and says nothing till its end: a large file extracted, and one put in a new archive, seen going on; cancelled, nothing is left behind; and long names cut to their lines |
| `qttest` | what Qt programs are told of their look: started from Run, and from an Explorer that was open before the setting changed; the user's own settings left as they are; what D-Bus and systemd are told, and told to forget as the session ends |
| `polkittest` | the password prompt, with a pretend polkit and helper: a password right and wrong, two requests at once, one called off, one from a program that isn't polkit, PAM's own words shown, two questions one after another, what's typed for one that's called off not answering the next, and polkit restarted under it |
| `greettest` | the login screen, with a pretend LightDM: logging on and who's chosen next time, what's typed before PAM asks, the automatic log on called off by somebody there, PAM turning everybody down at once or asking two things together, somebody who needs no password and the guest let in only when told to, users' pictures that are a pipe, made to crash or to take for ever, a helper that won't end, the keys back in the password box after Shut Down and Accessibility |
| `imtest` | typing with an input method (Chinese, Japanese...) and with accents, on X servers of its own: which one there is told to every program, and what's set already left alone; the one chosen in Keyboard Properties, or none, told and started alone; accents (dead keys) and what an input method types, in Run and the Start menu's search; where its list goes, checked against the caret on the screen (Run, Notepad and its Find, at 150%, right to left); and an input method that hangs, goes and comes back, the desktop never waiting for it. The input method is one of its own (`server.c`); the real fcitx5 is tried too when it's there |
| `pastetest` | the middle button, which pastes what's selected only when Mouse Properties say so: in a program's window behind, in front, and in the one the text is selected in; turned on and off with the desktop running; the click itself, a drag with it, the other buttons and the clipboard as they were; and the Command Prompt |
| `emojitest` | Emoji: its table (with sanitizers), every one of them one picture in every skin tone, and what's found by words, accents or not, in Portuguese and English; then opened with Win+. over a program that says what's typed in it: found, chosen by the keys and by a click, in a skin tone, with Caps Lock on, with Enter held, each gets there whole, alone and once; the keyboard's as it was after; and it goes when it should, nothing typed, and not when it shouldn't, the pointer being where it opens (the clipboard history too); what's copied outlives it; and with two monitors it's whole on one |
| `cleantest` | Disk Cleanup and pacman's downloaded packages, on a made-up system in the work folder: what the window counts (with sanitizers) is what its helper deletes, old versions and the folders downloads leave behind, and nothing else, links out of the cache included; Add/Remove Programs' Clean Cache, which takes those folders and has `paccache` or `pacman` (stand-ins) do the rest; and nothing at all while pacman is at work. It needs neither pacman nor root |
| `ntfstest` | Disk Defragmenter on NTFS (needs `ntfs-3g`): volumes in files, with files of every kind on them, defragmented and optimized in every mode, one after another, with clusters from 512 bytes to 64 KB and nearly full, the MFT in pieces, files at its end, holes, a checksum of everything on them before and after and the volume looked over as `chkdsk` does; then told to stop, killed, not listened to, with the power cut at any writing, and with a disk or a memory that fails; and volumes that mustn't be touched (errors, hibernated, not NTFS) left as they are, and volumes damaged at random, which it mustn't crash on. Its seed is said with what it finds (`NTFSTEST_SEED`); `NTFSTEST_RUNS=50` for more of the unlucky ones |
| `disktest` | Disk Management put to work on two scratch disks (files) at random: disks initialized (GPT and MBR), partitions made, formatted, named, resized, checked, mounted and deleted, and extended partitions with logical drives; after each step the partition table is what's shown, every other partition is the same to the last byte, and the files on the one worked on are all there. Steps fail on purpose, partitions are gone for a moment as the kernel has it, a volume becomes another between a question and its Yes, a logical drive's followed by one in use, an NTFS volume's too full or too damaged to be made smaller (and why is said), UDisks ends; the system's own disk is never asked for. With a pretend UDisks that uses the real programs, as an ordinary user (`e2fsprogs`; and `mtools`, `dosfstools`, `exfatprogs`, `ntfs-3g`, `btrfs-progs`, those that are there); by hand, `disktest.sh BUILD --real` is UDisks itself, as root, on loop devices. `DISKTEST_SEED`, `DISKTEST_STEPS=1000` for more. And Disk Defragmenter's list of volumes, read again when one is mounted or unmounted and not otherwise, the one chosen staying chosen (`listed.c`; where a user may have a mount namespace) |
| `pkgtest` | Add/Remove Programs' list, with a pacman and a yay that only say what they're told to: every package, a group's and every one again, the list narrowed down at each letter by every word typed, and the AUR asked once it's typed; then several ticked and unticked in different searches and applied together, in their order, the AUR's build script shown first; and all of it undone |
| `accesstest` | Shift held for eight seconds or pressed five times: nothing comes of it, unless the shortcut's been turned on, and then it's asked about first |
| `cliptest` | the clipboard history's Edit; in Paint's advanced mode Copy, Cut, Paste, Copy Merged, Free Transform and the arrow keys |
| `texttest` | Copy Text from Screen, with a pretend `tesseract` that writes down how it was called and what picture it got: the part dragged over, grown, gray and dark on light whatever it was; the languages, the interface's and those there are; what it says tidied, copied, said in a notification, and there once the program's gone; nothing found, an error, far too much; given up; asked again while it reads; by its hot key held down, from the editor and from the window closed meanwhile; no `tesseract` or no language; nothing left of the picture. The real one reads three pieces of text too when it's there |
| `warptest` | the engine that scales, turns and slants pictures (`common/warp.c`), against plain sums, with SSE2 and without; and thousands of drags of Free Transform's handles, given up or undone |
| `pivottest` | Sheet's pivot tables refreshed: 300 made as Excel writes them, each against the same table worked out in Python (cells, undo, the parts of the file that's saved); those that must be left alone; 300 broken files, with sanitizers |
| `mmkeys` | Movie Maker's timeline by the keyboard: groups, trims, frames, edges, the loop |
| `paintkeys` | Alt with the mouse in Paint's advanced mode (it isn't taken to move the window), and Help > Keyboard Shortcuts in Paint and Movie Maker |
| `projtest` | Movie Maker's project files and undo |
| `playtest` | Media Player's engine: films whose sound is shorter, late or of an unknown kind play to their end; a one-second sound; no sound card; quick seeks (about a minute) |
| `mmtest` | Movie Maker's reading, writing and playing, with files made by `ffmpeg`; then the same code broken on purpose, which must be caught |
| `fwtest` | Device Manager's firmware versions, read from folders made as the kernel makes them (a board, a processor, a graphics card, disks, USB and Bluetooth devices, broken ones), with sanitizers |
| `firewalltest` | the Firewall window's reading of ufw's listings, on and off (rules in, out and passed on, logged, with comments, IPv6, too many), and of what's typed, with sanitizers; and its helper with a pretend ufw: what each command runs, what it refuses, both protocols or neither, a rule deleted only when it's still that one, the window closed in the middle; and other firewalls that are on, said with ufw there or not |
| `drvtest` | the OpenGL driver's own options (3D Graphics > Advanced), with a made-up driver and EGL, with sanitizers: its answer read whole, cut short at every byte, changed at random and huge; which values are taken; what `games.conf` keeps; and what `deskpad-run` gives a program (nothing the driver doesn't have, `LD_PRELOAD` least of all), the driver crashing, hanging or being somebody else's too |
| `gametest` | 3D Graphics' shortcuts: what a game's says, started as Explorer starts it, with names and commands full of quotes, percent signs and backslashes; its folder and icon; and `deskpad-run` going by its profile, with its name changed too |
| `padstest` | the controller service with controllers that are made up (their files a folder's, the calls to devices answered by a preloaded library, a pretend `pkexec`): what games get, events lost and layouts changed with a button down, rumble, what's told to a DualShock 4 and a DualSense over USB and Bluetooth, several, unplugged and plugged in again, no permission yet, settings that make no sense, wake-ups; the real one hidden, and given back whatever happens; and what the helper that hides them refuses |
| `badfiles` | documents that brought Write, Sheet or Show down once (a watermark, a list with nothing in it, a cell over two billion rows ...), opened in the sanitized build |
| `libtest` | the library most programs share (`libdeskpad.so`): driven with random windows, events, texts and broken files, with sanitizers (what's set is what's read back, nothing left in memory or in the X server); how each program is linked; the library missing, cut short or an older one (the desktop, the lock screen and the Command Prompt come up all the same, the others say why they don't); replaced 40 times under running programs; fifteen programs started at once, some killed |
| `barcheck` | every scroll bar of Write, Show, Folio, Sheet and Paint pressed, held and dragged |

Steps that need a build make it themselves (its line appears too).

## What it needs (Arch package names)

To build Deskpad: what the `PKGBUILD` in `arch/` lists.

For the tests:

| Package | Used by | Without it |
|---|---|---|
| `git`, `python`, `pkgconf` | everything | doesn't run |
| `gcc`, `clang` | `compilers`, and most tests are built with `gcc` or `cc` | `clang`: its line is skipped |
| `gcc14` (optional) | `compilers`, `fxtest` | its line is skipped; `fxtest` uses `gcc` |
| `xorg-server-xvfb` (with XLibre: `xlibre-xserver-xvfb`), `xdotool` | the sweeps, `writetest`, `wallpreview`, `proof`, `mtptest`, `traytest`, `fadetest`, `blinktest`, `shadowtest`, `opentest`, `idletest`, `soaktest`, `mousetest`, `awaketest`, `slidetest`, `desktest`, `fulltest`, `flashtest`, `voltest`, `systest`, `nettest`, `fonttest`, `arctest`, `qttest`, `polkittest`, `greettest`, `montest`, `pkgtest`, `exptest`, `calctest`, `imtest`, `pastetest`, `emojitest`, `accesstest`, `cliptest`, `mmkeys`, `paintkeys`, `badfiles`, `libtest`, `barcheck`, `texttest` | those are skipped |
| `xorg-xprop` | the same: keeps the machine's own autostart programs out of the test session | they'd be started in it |
| `imagemagick` (`import`), `xorg-xdpyinfo` | `wallpreview`, `barcheck`, `flashtest` (`import`) | skipped |
| `xorg-xwininfo` | `soaktest`, `slidetest`, `fulltest`, `voltest`, `nettest`, `qttest`, `desktest`, `montest`, `exptest`, `imtest`, `pastetest`, `emojitest`, `mmkeys`, `texttest` | skipped |
| `7zip` | `arctest` | skipped |
| `xorg-setxkbmap` | `imtest` | skipped |
| `xorg-xmodmap`, `noto-fonts-emoji` | `emojitest` | skipped |
| `xorg-xrandr` | `emojitest`, `montest`, `fulltest` | skipped |
| `fcitx5` with `fcitx5-chinese-addons` (optional) | `imtest`: the real one tried as well | that part is left out, silently |
| the `pt_BR.UTF-8` locale (in `/etc/locale.gen`, then `locale-gen`) | the sweeps, `wallpreview`, `proof`, `mtptest`, `barcheck`, `texttest` | skipped |
| `python-cairocffi` (optional) | `iconcheck` | it doesn't look for pictures cut off at their edge |
| `python-pillow`, `python-numpy` | `wallcheck`, `wallpreview`, `psdtest`, `fxtest`, `mmtest`, `cliptest`, `shadowtest`, `slidetest`, `desktest`, `flashtest`, `systest`, `soaktest`, `nettest`, `fonttest`, `polkittest`, `greettest`, `pkgtest`, `exptest`, `imtest`, `mmkeys`, `paintkeys`, `barcheck`, `texttest` | skipped |
| `xclip` | `soaktest`, `systest`, `calctest`, `cliptest`, `desktest`, `exptest`, `pastetest`, `emojitest`, `texttest` | skipped |
| `tesseract` with `tesseract-data-eng` (optional) | `texttest`: the real one tried as well | that part is left out, silently |
| `binutils` | `libtest` | skipped |
| `libxres` | `soaktest`; `libtest`: counts what's left in the X server | `soaktest` is skipped; in `libtest` that isn't counted |
| `python-scipy` | `fxtest` | skipped |
| `psd-tools` (Python; not in Arch's own repositories: from the AUR, or `pip install --user`) | `psdtest` | skipped |
| `enchant`, and `pt_BR` and `en_US` dictionaries it can use (`hunspell` with `hunspell-en_us` and a `pt_BR` hunspell dictionary; `aspell-pt` and `aspell-en` are taken too, untried) | `proof` | skipped |
| `ffmpeg` (the program and its libraries, with x264, AAC, MP3), `libpulse` | `mmtest`, `playtest` | skipped |
| `pulseaudio` (optional) | `mmtest`: the sound output is played into a null sink of a private server; `playtest`: all but what needs no sound card | that part is left out, silently |
| `dbus`, `systemd-libs` | `soaktest`, `awaketest`, `nettest`, `texttest` (`dbus` alone), and `BUS=1` | those are skipped |

`traytest` is skipped on any machine that has pacman: the tray reads `/var/lib/pacman` itself, and the test would
have to write there. It runs only where there is no pacman and `/var/lib/pacman` can be made (as root).

## How long

About half an hour on two cores (the sweeps take 7 minutes each, `barcheck` 6 to 7, `soaktest` 5, the five builds about 10
together). The builds scale with the cores; the sweeps and `barcheck` are mostly waiting and don't.

## What is here

    run.sh              the entry point: the builds, the session, the steps, the summary
    checks/             the sweep, and the checks that are one file each
    nptest/ syntest/ filetest/ sheettest/ writetest/ comptest/ oratest/ psdtest/ fxtest/ mmfxtest/ mmproj/ mmtest/ playtest/ mtptest/ traytest/
    soaktest/ mousetest/ ntfstest/ disktest/ awaketest/ calctest/ fulltest/ flashtest/ voltest/ systest/ nettest/ fonttest/ arctest/ qttest/ firewalltest/ drvtest/ gametest/ padstest/
                        one test each: its script, and the C program it builds
    barcheck/           the scroll bar check's documents (those that can't be made on the spot), and mkfiles.py
    harness/opened.c    preloaded: tells of connections to the X server opened by a thread
    harness/env.sh      the throwaway session's environment
    harness/home/       its home folder (copied to the work folder each run)
    harness/barhome/    the settings barcheck's coordinates were measured with
    harness/xs/         an X server log for Display's page
    harness/bus/        the private D-Bus buses and the fake services for BUS=1

Nothing built is kept in git. Made in the work folder at each run: the builds, the installed tree and the compiled
translations the session uses, a small fake sysfs, the 20 MB picture and the long text and table for `barcheck`,
the test media for `mmtest`, and every test program.

## Notes

- The window manager of the test session runs alone: the programs it would start by itself (desktop icons, tray
  icons) are replaced by stand-ins that do nothing, so a Deskpad installed on the machine is never mixed in.
  `barcheck` is the exception: there they are the plain build's.
- Every process the session starts carries `DESKPAD_TESTS_MARK` in its environment; when a session ends, whatever is
  left with that mark is ended. Nothing is ever ended by name.
- A few test programs write small files with fixed names in `/tmp` (`/tmp/projtest*.dpv`, `/tmp/projrel*`,
  `/tmp/np-rt-*.txt`, `/tmp/psd*.psd`) and remove them.
- `BUS=1` starts two `dbus-daemon`s on sockets in the work folder and four fake services (logind and power
  profiles, UDisks2, timedated, UPower) built from `harness/bus/*.c`. Without it (the default) nothing answers at the
  session's bus addresses, as on a machine without those services; the machine's real buses are never used either way.
- The system's FFmpeg is used, both the `ffmpeg` program and the libraries Deskpad is built against. `mmtest` writes
  "every format this FFmpeg can write", so what it covers follows the installed version.
- The release check (tarball and PKGBUILD) isn't part of this suite.
