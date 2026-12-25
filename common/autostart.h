/* The programs started with the session (the XDG autostart spec): .desktop files in ~/.config/autostart, then
 * in $XDG_CONFIG_DIRS/autostart (/etc/xdg/autostart); one of yours with the same name wins over the
 * system's (so turning a system one off is a copy of it with Hidden=true). Deskpad starts them when the
 * session begins; Control Panel > System > Startup turns them on and off. */
#ifndef DESKPAD_AUTOSTART_H
#define DESKPAD_AUTOSTART_H

typedef struct {
	char id[256], path[1300], name[128], comment[256], exec[2048], icon[128];
	int enabled;         /* (Hidden= isn't true) */
	int other_desktop;   /* OnlyShowIn without Deskpad, or NotShowIn with it: not started here */
	int missing;         /* its program isn't installed */
	int user;            /* the file is yours (~/.config/autostart) */
	int overrides;       /* ...and a system one of the same name is there */
} Autostart;

/* the entries, by name; how many */
int autostart_list(Autostart *out, int max);
/* the enabled ones started (spawn gets a shell line), but those skip says; how many */
int autostart_run(void (*spawn)(const char *cmd), int (*skip)(const Autostart *a));
/* turned on or off, through your own copy; 0 on success */
int autostart_set(const Autostart *a, int on);

#endif
