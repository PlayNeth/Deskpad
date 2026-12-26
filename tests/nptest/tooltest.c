/* Which commands Notepad's developer mode may run with --version, to show it: known tools, and nothing of the user's own.
   Prints problems only. */
#include "tools.h"
#include <stdio.h>

int main(void)
{
	static const char *const yes[] = {"gcc", "gcc-14", "g++", "/usr/bin/g++-14.2", "clang", "clang++", "clang++-21", "python3",
	                                  "python3.13", "python", "x86_64-w64-mingw32-gcc", "i686-w64-mingw32-g++",
	                                  "aarch64-linux-gnu-gcc-14", "arm-none-eabi-gcc", "make", "cc", "go", "/home/me/.cargo/bin/rustc",
	                                  "lua5.4", "perl"};
	static const char *const no[] = {"", "/", "deploy", "~/bin/deploy", "/home/me/bin/build", "build.sh", "make-backup", "makeinstall",
	                                 "my-gcc", "gcc-wrapper", "gcc-", "gcc.sh", "gccx", "python3-reset", "xmake", "goto", "go-live",
	                                 "node_modules", "mingw32-", "wipe-linux-gnu-disk", "make.old", "ccleaner", "make2", "go2", "cc1", "gcc."};
	int bad = 0;
	for (int i = 0; i < LEN(yes); i++)
		if (!tool_known(yes[i]))
			bad++, printf("tools: %s isn't asked its version\n", yes[i]);
	for (int i = 0; i < LEN(no); i++)
		if (tool_known(no[i]))
			bad++, printf("tools: %s would be run with --version\n", no[i]);
	return bad != 0;
}
