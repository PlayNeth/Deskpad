/* What Qt programs are told of how to look:
 *   - QT_QPA_PLATFORMTHEME=gtk3: Qt's own GTK integration (GTK's fonts, icons and file dialogs, and its colors in the newer ones);
 *   - QT_STYLE_OVERRIDE=Windows: the classic buttons and scroll bars every Qt has in it, when they're asked for (Display > Appearance
 *     > Fonts and Effects). Not with qt5ct or qt6ct: the style's chosen there.
 * What the user has set themselves stays: which are Deskpad's to say is kept in DESKPAD_QT, for the programs of the session (Explorer
 * goes on for all of it, and starts others: it looks at the settings again each time) and for Deskpad started again. */
#include "qtlook.h"
#include "config.h"

#include <stdlib.h>
#include <string.h>

const char *const qtlook_vars[QTLOOK_VARS] = {"QT_QPA_PLATFORMTHEME", "QT_STYLE_OVERRIDE"};
#define OURS "DESKPAD_QT"

void qtlook_begin(void)
{
	char ours[QTLOOK_VARS + 1];
	if (!getenv(OURS)) {
		for (int i = 0; i < QTLOOK_VARS; i++) {
			const char *v = getenv(qtlook_vars[i]);
			ours[i] = v && *v ? '-' : 'y';
		}
		ours[QTLOOK_VARS] = 0;
		setenv(OURS, ours, 1);
	}
	qtlook_apply();
}

int qtlook_ours(int var)
{
	const char *o = getenv(OURS);
	return o && strlen(o) == QTLOOK_VARS && o[var] == 'y';
}

void qtlook_apply(void)
{
	if (!qtlook_ours(0) && !qtlook_ours(1))
		return;
	char path[1024];
	config_path(path, sizeof path, "deskpad.conf");
	Config *c = config_load(path);
	const char *theme = qtlook_ours(0) ? NULL : getenv(qtlook_vars[0]);
	int ct = theme && (!strncmp(theme, "qt5ct", 5) || !strncmp(theme, "qt6ct", 5));
	const char *is[QTLOOK_VARS] = {*config_get(c, "appearance", "gtk_theme", "deskpad-gtk") ? "gtk3" : NULL,
	                               !ct && config_bool(c, "appearance", "qt_classic", 0) ? "Windows" : NULL};
	config_free(c);
	for (int i = 0; i < QTLOOK_VARS; i++) {
		const char *was = getenv(qtlook_vars[i]);
		if (!qtlook_ours(i) || (was && is[i] ? !strcmp(was, is[i]) : was == is[i]))
			continue;
		if (is[i])
			setenv(qtlook_vars[i], is[i], 1);
		else
			unsetenv(qtlook_vars[i]);
	}
}
