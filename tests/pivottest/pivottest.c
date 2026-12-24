/* A workbook opened and done things to, as the words after its name say, without a window: what pivottest.py checks Deskpad
 * Sheet's pivot tables with.
 *   set PLACE TEXT    typed there ("" empties it; 'text is text)     dump PLACE    what's there, a line a row
 *   rows AT N         N rows put into the sheet in sight (N < 0: taken out)
 *   refresh, force    all its pivot tables (force: over what's in their way); refresh PLACE: the one there
 *   undo, redo        save FILE      sheet NAME     time (what the next one takes, in ms) */
#include "../../common/i18n.h"
#include "../../apps/sheet/files.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

/* (pictures aren't its business: the fonts and all they need stay out) */
const char *metafile_kind(const void *data, size_t n) { return (void)data, (void)n, NULL; }
int metafile_size(const void *data, size_t n, int *w, int *h) { return (void)data, (void)n, (void)w, (void)h, 0; }

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return (double)t.tv_sec * 1e3 + (double)t.tv_nsec / 1e6;
}

static void dump(Book *b, int slot, Rect q)
{
	for (int r = q.r0; r <= q.r1; r++)
		for (int c = q.c0; c <= q.c1; c++) {
			Cell k = book_get(b, GC(slot, c), r);
			char s[64];
			if (k.v.t == T_NUM)
				printf("n%s", num_text(k.v.d, s, sizeof s));
			else if (k.v.t == T_STR)
				printf("s%s", b->str[k.v.s]);
			else if (k.v.t == T_BOOL)
				printf("b%u", k.v.s);
			else if (k.v.t == T_ERR)
				printf("e%s", error_text(k.v.s, 0));
			putchar(c == q.c1 ? '\n' : '\t');
		}
}

int main(int argc, char **argv)
{
	int kind, timed = 0, slot;
	double t0;
	Rect q;
	i18n_init();
	Book *b = argc > 1 ? file_load(argv[1], &kind) : NULL;
	if (!b) {
		printf("couldn't be opened\n");
		return 1;
	}
	for (int i = 2; i < argc; i++) {
		const char *w = argv[i], *a = i + 1 < argc ? argv[i + 1] : "", *z = i + 2 < argc ? argv[i + 2] : "";
		t0 = now();
		if (!strcmp(w, "time")) {
			timed = 1;
			continue;
		}
		if (!strcmp(w, "refresh") || !strcmp(w, "force")) {
			int at = -1;
			if (*w == 'r' && strchr(a, '!') && place_parse(b, a, GC(b->active, 0), D_XLSX, &slot, &q))
				at = pivot_at(b, slot, q.r0, q.c0), i++;
			Refreshed r = pivots_refresh(b, at < 0 ? 0 : slot, at, *w == 'f');
			printf("%d done, %d left, %d asks\n%s%s", r.done, r.left, r.asks, r.text.p ? r.text.p : "", r.text.p ? "\n" : "");
			free(r.text.p);
		} else if (!strcmp(w, "undo") || !strcmp(w, "redo"))
			book_undo(b, *w == 'r', &slot, &q);
		else if (!strcmp(w, "save"))
			printf("%s", file_save(b, a, FILE_XLSX) ? "couldn't be saved\n" : ""), i++;
		else if (!strcmp(w, "sheet"))
			b->active = book_find_tab(b, a, strlen(a)), i++;
		else if (!strcmp(w, "rows"))
			edit_begin(b, "rows"), edit_insert(b, b->active, 1, atoi(a), atoi(z)), edit_end(b), i += 2;
		else if (!strcmp(w, "lost"))
			printf("%u\n", file_loses(b, FILE_XLSX));
		else if ((!strcmp(w, "dump") || !strcmp(w, "set")) && place_parse(b, a, GC(b->active, 0), D_XLSX, &slot, &q)) {
			if (*w == 'd')
				dump(b, slot, q), i++;
			else {
				Val v = {0};
				char f[128];
				if (*z && (*z == '\'' || !parse_typed(b, z, &v, f, sizeof f)))
					v = val_str(b, z + (*z == '\''), strlen(z) - (*z == '\''));
				edit_begin(b, "set"), edit_value(b, GC(slot, q.c0), q.r0, v), edit_end(b), i += 2;
			}
		} else {
			printf("what's \"%s\"?\n", w);
			return 2;
		}
		if (timed)
			printf("%s: %.0f ms\n", w, now() - t0), timed = 0;
	}
	book_free(b);
	return 0;
}
