/* fwtest FOLDER...: what Device Manager reads of each one's firmware, "NAME = line | line" */
#include "firmware.h"
#include "hwinfo.h"
#include <stdio.h>
#include <locale.h>
#include <string.h>

int ui_language_rtl(void) { return 0; }

int main(int argc, char **argv)
{
	setlocale(LC_TIME, "");
	for (int i = 1; i < argc; i++) {
		static char l[FW_MAX][FW_LINE];
		int n = firmware_read(argv[i], l, FW_MAX);
		printf("%s =", strrchr(argv[i], '/') + 1);
		for (int k = 0; k < n; k++)
			printf("%s%s", k ? " | " : " ", l[k]);
		n = firmware_read(argv[i], l, 1);
		printf("%s\n", n > 1 ? " (more than asked for)" : "");
	}
}
