/* Input methods: see inputmethod.h */
#include "inputmethod.h"
#include "autostart.h"

#include <stdlib.h>
#include <string.h>

static const char *const ids[IM_CHOICES] = {"auto", "fcitx", "ibus", "none"};

int im_choice(const Config *c)
{
	const char *s = config_get(c, "keyboard", "input_method", "auto");
	for (int i = 0; i < IM_CHOICES; i++)
		if (!strcmp(s, ids[i]))
			return i;
	return IM_AUTO;
}

const char *im_id(int im) { return ids[im]; }

const char *im_title(int im)
{
	return im == IM_FCITX ? config_in_path("fcitx5") || !config_in_path("fcitx") ? "fcitx5" : "fcitx" : ids[im];
}

int im_installed(int im)
{
	return im == IM_FCITX ? config_in_path("fcitx5") || config_in_path("fcitx") : im == IM_IBUS && config_in_path("ibus-daemon");
}

int im_of_command(const char *exec)
{
	return strstr(exec, "fcitx") ? IM_FCITX : strstr(exec, "ibus-daemon") || strstr(exec, "ibus start") ? IM_IBUS : IM_NONE;
}

int im_starts(int im)
{
	Autostart *a = calloc(256, sizeof *a);
	int n = a ? autostart_list(a, 256) : 0, found = 0;
	for (int i = 0; i < n && !found; i++)
		found = a[i].enabled && !a[i].missing && !a[i].other_desktop && im_of_command(a[i].exec) == im;
	free(a);
	return found;
}

int im_find(void)
{
	if (im_starts(IM_FCITX))
		return IM_FCITX;
	return im_starts(IM_IBUS) ? IM_IBUS : im_installed(IM_FCITX) ? IM_FCITX : IM_NONE;
}
