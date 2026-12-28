/* writetest IN [OUT]: a document read as Write reads it, laid out, and what's in it printed: its text, the links, the
   words of its lists' numbers, what would be lost by saving it. OUT: saved again as that kind (by its name).
   writetest chart OUT: a chart whose title and names are 399 letters long, drawn. */
#include "../../apps/works/paper.h"
#include "../../apps/works/plot.h"
#include "../../apps/write/files.h"
#include "../../apps/write/lay.h"
#include "ui.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int chart(const char *out)
{
	Plot p = {.kind = CH_COLUMN, .n = 2, .size = 9, .head = 12, .pen = 1, .ink = 0xff000000u, .grid = 1, .legend = CH_RIGHT,
	          .font = "Liberation Sans"};
	PlotSeries *s = plot_series(&p);
	s->v = calloc(2, sizeof *s->v);
	s->v[0] = 1, s->v[1] = 2;
	p.title = malloc(400), memset(p.title, 'W', 399), p.title[399] = 0;
	s->name = strdup(p.title);
	Paper *q = paper_pdf(out, "t", "t");
	paper_page(q, 400, 300), plot_draw(q, &p, 0, 0, 400, 300, 1);
	return paper_done(q) != 0;
}

int main(int argc, char **argv)
{
	int kind;
	if (argc < 2 || ui_init())
		return 2;
	if (!strcmp(argv[1], "chart"))
		return chart(argv[2]);
	Doc *d = file_load(argv[1], &kind);
	if (!d) {
		puts("not opened");
		return 1;
	}
	lay.edits = -1, lay_out(d);
	Buf o = {0};
	for (int t = 0; t < TEXTS; t++)
		if (margin_there(d, t) && (!t || text_filled(d, t)))
			plain_out(d, &d->text[t], &o);
	fwrite(buf_str(&o), 1, o.n, stdout);
	free(o.p);
	for (int i = 1; i < d->nword; i++)
		printf("word <%s>\n", d->word[i]);
	for (int i = 0; i < d->nlist; i++)
		printf("list <%s> <%s>\n", d->list[i].lv[0].text, d->list[i].lv[8].text);
	for (int i = 0; i < d->ntable; i++) {
		const Table *t = d->table[i];
		printf("table %dx%d align %d head %d line %d color %06x heights", t->rows, t->cols, t->align, t->head, t->line, t->color);
		for (int r = 0; r < t->rows; r++)
			printf(" %d", t->height[r]);
		for (int c = 0; c < t->rows * t->cols; c++)
			printf("%s%d", c ? "" : " places ", t->cell[c].valign);
		puts("");
	}
	printf("kept %d, charts and equations %s, as an .odt %s\n", d->nkept, d->lost & LOST_SHAPES ? "lost" : "all there", file_loses(d, FILE_ODT) & LOST_SHAPES ? "lost" : "all there");
	printf("tables %d, hidden text %s%s\n", d->ntable, d->lost & LOST_UNSEEN ? "lost" : "none", d->broken ? ", damaged" : "");
	const char *e = argc > 2 ? strrchr(argv[2], '.') : NULL;
	int bad = e && file_save(d, argv[2], !strcmp(e, ".odt") ? FILE_ODT : !strcmp(e, ".rtf") ? FILE_RTF : !strcmp(e, ".txt") ? FILE_TXT : FILE_DOCX);
	doc_free(d), lay_free();
	return bad;
}
