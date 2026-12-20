/* The Control Panel's applets: their names, ids (deskpad-control <id>), descriptions, glyphs, what opens them, and
 * the theme icon the Start menu's search shows them with. One list, for the Control Panel and the search alike:
 * DESKPAD_APPLETS(X) calls X(name, id, description, glyph, open, icon) for each (a user leaves out what it doesn't
 * have: the Start menu has no glyphs nor openers). Alphabetical in English; shown sorted by translated name. */
#ifndef DESKPAD_APPLETS_H
#define DESKPAD_APPLETS_H

#define DESKPAD_APPLETS(X) \
    X(N_("3D Graphics"), "graphics", N_("Per-game graphics settings for Mesa drivers: overrides, FreeSync, post-processing and MSAA."), G_GRAPHICS, graphics_applet_open, "video-display") \
    X(N_("Accessibility Options"), "access", N_("Make the keyboard, the mouse and the screen easier to use: StickyKeys, MouseKeys, text size and High Contrast."), G_THEME, access_applet_open, "preferences-desktop-accessibility") \
    X(N_("Add/Remove Programs"), "programs", N_("Install new programs, remove the ones you don't use, and install updates."), G_THEME, programs_applet_open, "deskpad-programs") \
    X(N_("Administrative Tools"), "admin", N_("Look after the computer: its devices, services, log and disks, and what's running."), G_THEME, admin_applet_open, "deskpad-admin") \
    X(N_("Bluetooth Devices"), "bluetooth", N_("Pair, connect and remove Bluetooth devices: headphones, mice, keyboards, controllers and phones."), G_BLUETOOTH, bluetooth_applet_open, "bluetooth") \
    X(N_("Date/Time"), "datetime", N_("Set the date, the time and the time zone, and how the clock keeps time."), G_DATETIME, datetime_applet_open, "preferences-system-time") \
    X(N_("Display"), "display", N_("Change the look of your desktop: background, screen saver, colors, screen resolution and refresh rate."), G_DISPLAY, display_applet_open, "preferences-desktop-display") \
    X(N_("Firewall"), "firewall", N_("Turn the firewall on or off, and choose which connections get through."), G_THEME, firewall_applet_open, "deskpad-firewall") \
    X(N_("Folder Options"), "folders", N_("Choose which program opens each type of file, and how folders show their contents."), G_FOLDER, folders_applet_open, "folder") \
    X(N_("Fonts"), "fonts", N_("See the fonts installed on the computer, install new ones and remove your own."), G_THEME, fonts_applet_open, "deskpad-fonts") \
    X(N_("Game Controllers"), "controllers", N_("Set up DualShock 4 and DualSense controllers: light bar, buttons, gyro aiming and per-game layouts."), G_CONTROLLER, controllers_applet_open, "input-gaming") \
    X(N_("Keyboard"), "keyboard", N_("Change your keyboard layout, the character repeat rate and the cursor blink rate."), G_KEYBOARD, keyboard_applet_open, "preferences-desktop-keyboard") \
    X(N_("Mouse"), "mouse", N_("Change your mouse and touchpad settings: buttons, double-click speed, pointers and pointer speed."), G_MOUSE, mouse_applet_open, "preferences-desktop-peripherals") \
    X(N_("Network Connections"), "network", N_("See your wired and wireless connections, connect to wireless networks, and check a connection's status."), G_NETWORK, network_applet_open, "preferences-system-network") \
    X(N_("Power Options"), "power", N_("Choose when the computer and the screen go to sleep, and what the power buttons do."), G_POWER, power_applet_open, "preferences-system-power") \
    X(N_("Printers"), "printers", N_("Add, remove and manage printers, set the default printer and view print queues."), G_PRINTERS, printers_applet_open, "printer") \
    X(N_("Regional Options"), "regional", N_("Choose your language, and how numbers, currency, times and dates are shown."), G_REGIONAL, regional_applet_open, "preferences-desktop-locale") \
    X(N_("Scheduled Tasks"), "tasks", N_("Schedule programs and scripts to run automatically on a timer or at login."), G_TASKS, tasks_applet_open, "appointment-soon") \
    X(N_("Security Center"), "security", N_("Scan files for viruses with ClamAV, and keep its definitions up to date."), G_THEME, security_applet_open, "deskpad-security") \
    X(N_("Sounds and Multimedia"), "sounds", N_("Choose your sound devices, and the sounds played for events."), G_SOUNDS, sounds_applet_open, "preferences-desktop-sound") \
    X(N_("System"), "system", N_("See information about your computer, and change hardware, X server and startup settings."), G_SYSTEM, system_applet_open, "computer") \
    X(N_("Taskbar and Start Menu"), "taskbar", N_("Change the taskbar, the Start menu and Quick Launch, and which programs get a Windows title bar."), G_TASKBAR, taskbar_applet_open, "preferences-system") \
    X(N_("Users and Passwords"), "users", N_("Add and remove users, and change passwords and account pictures."), G_USERS, users_applet_open, "system-users")

#endif
