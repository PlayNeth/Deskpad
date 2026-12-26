/* The compilers and tools known to answer --version, by their names. Any other command might do all it does (upload, erase,
   install) on being run at all: it's never run to be asked. */
#ifndef DESKPAD_NOTEPAD_TOOLS_H
#define DESKPAD_NOTEPAD_TOOLS_H

#include "util.h"
#include <string.h>

/* prog: a name, or a path to one. A version after it (gcc-14, python3.13), or what it makes programs for before it
   (x86_64-w64-mingw32-gcc), and it's still that tool; my-gcc and make-backup are somebody's own */
static inline int tool_known(const char *prog)
{
	static const char *const known[] = {
	    "gcc", "g++", "cc", "c++", "clang", "clang++", "tcc", "make", "gmake", "cmake", "ninja", "meson", "python", "pypy",
	    "bash", "zsh", "fish", "shellcheck", "pandoc", "rustc", "cargo", "go", "node", "npm", "deno", "bun", "tsc", "ruby",
	    "perl", "php", "lua", "luajit", "java", "javac", "kotlinc", "scala", "dotnet", "mono", "mcs", "swift", "swiftc", "zig",
	    "nim", "crystal", "ghc", "stack", "cabal", "ocaml", "dune", "elixir", "julia", "Rscript", "octave", "gfortran", "fpc",
	    "dmd", "ldc2", "gdc", "nasm", "yasm", "latexmk", "pdflatex", "xelatex", "lualatex", "typst", "ruff", "mypy", "valac",
	};
	/* (these have it joined on: python3.13; a make2 or a go2 is somebody's own too) */
	static const char *const joined[] = {"python", "pypy", "lua", "php", "perl", "ruby"};
	static const char *const targets[] = {"linux-gnu-", "linux-gnueabihf-", "linux-musl-", "mingw32-", "none-eabi-", "none-elf-"};
	const char *slash = strrchr(prog, '/'), *name = slash ? slash + 1 : prog;
	for (int i = 0; i < LEN(targets); i++) {
		const char *t = strstr(name, targets[i]);
		if (t) {
			name = t + strlen(targets[i]);
			break;
		}
	}
	for (int i = 0; i < LEN(known); i++) {
		size_t n = strlen(known[i]);
		if (strncmp(name, known[i], n))
			continue;
		const char *v = name + n;   /* (what's after it: nothing, or a version) */
		if (*v == '-' && v[1] >= '0' && v[1] <= '9')
			v++;
		else if (*v) {
			int j = 0;
			while (j < LEN(joined) && strcmp(known[i], joined[j]))
				j++;
			if (j == LEN(joined))
				continue;
		}
		if (!v[strspn(v, "0123456789.")])
			return 1;
	}
	return 0;
}

#endif
