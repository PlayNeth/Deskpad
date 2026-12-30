/* A .docx written. */
#include "../show/art.h"
#include "../works/plotfile.h"
#include "lay.h"
#include "kept.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- written ---------- */

#define W "http://schemas.openxmlformats.org/wordprocessingml/2006/main"
#define R "http://schemas.openxmlformats.org/officeDocument/2006/relationships"
static const char decl[] = "<?xml version=\"1.0\" encoding=\"UTF-8\" standalone=\"yes\"?>\n";

static void onoff(ZipOut *z, unsigned now, unsigned was, unsigned bit, const char *n)
{
	if ((now ^ was) & bit)
		zip_printf(z, "<w:%s%s/>", n, now & bit ? "" : " w:val=\"0\"");
}

/* what a look has that `was` hasn't (NULL: all of it) */
static void look_out(ZipOut *z, const Look *l, const Look *was)
{
	static const Look none = {.color = AUTO_COLOR, .back = AUTO_COLOR};
	int all = !was;
	was = was ? was : &none;
	if (all || strcmp(l->font, was->font)) {
		zip_put(z, "<w:rFonts"), zip_attr(z, "w:ascii", l->font), zip_attr(z, "w:hAnsi", l->font), zip_attr(z, "w:cs", l->font), zip_attr(z, "w:eastAsia", l->font), zip_put(z, "/>");
	}
	if ((l->flags ^ was->flags) & L_BOLD)
		onoff(z, l->flags, was->flags, L_BOLD, "b"), onoff(z, l->flags, was->flags, L_BOLD, "bCs");
	if ((l->flags ^ was->flags) & L_ITALIC)
		onoff(z, l->flags, was->flags, L_ITALIC, "i"), onoff(z, l->flags, was->flags, L_ITALIC, "iCs");
	onoff(z, l->flags, was->flags, L_CAPS, "caps"), onoff(z, l->flags, was->flags, L_SMALL, "smallCaps"), onoff(z, l->flags, was->flags, L_STRIKE, "strike");
	if (l->color != was->color) {
		if (l->color == AUTO_COLOR)
			zip_put(z, "<w:color w:val=\"auto\"/>");
		else
			zip_printf(z, "<w:color w:val=\"%06X\"/>", l->color);
	}
	if (all || l->size != was->size)
		zip_printf(z, "<w:sz w:val=\"%d\"/><w:szCs w:val=\"%d\"/>", l->size, l->size);
	if ((l->flags ^ was->flags) & L_UNDER)
		zip_printf(z, "<w:u w:val=\"%s\"/>", l->flags & L_UNDER ? "single" : "none");
	if (l->back != was->back)
		zip_printf(z, l->back == AUTO_COLOR ? "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"auto\"/>" : "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", l->back);
	if ((l->flags ^ was->flags) & (L_SUP | L_SUB))
		zip_printf(z, "<w:vertAlign w:val=\"%s\"/>", l->flags & L_SUP ? "superscript" : l->flags & L_SUB ? "subscript" : "baseline");
}

static void set_out(ZipOut *z, const Set *s, const Set *was, int outline)
{
	static const Set none = {.line = 240, .fill = AUTO_COLOR, .rule = AUTO_COLOR};
	static const char *const al[] = {"start", "center", "end", "both"}, *const rule[] = {"auto", "exact", "atLeast"}, *const kind[] = {"left", "center", "right", "decimal"};
	int style = !was;
	was = was ? was : &none;
	if (s->keep != was->keep)
		zip_printf(z, "<w:keepNext w:val=\"%d\"/>", s->keep);
	if (s->whole != was->whole)
		zip_printf(z, "<w:keepLines w:val=\"%d\"/>", s->whole);
	if (s->breaks != was->breaks)
		zip_printf(z, "<w:pageBreakBefore w:val=\"%d\"/>", s->breaks);
	if (s->list != was->list || (s->list && s->level != was->level))
		zip_printf(z, "<w:numPr><w:ilvl w:val=\"%d\"/><w:numId w:val=\"%d\"/></w:numPr>", s->level, s->list);
	if (s->rule != was->rule)
		zip_printf(z, s->rule == AUTO_COLOR ? "<w:pBdr><w:bottom w:val=\"nil\"/></w:pBdr>" : "<w:pBdr><w:bottom w:val=\"single\" w:sz=\"6\" w:space=\"1\" w:color=\"%06X\"/></w:pBdr>", s->rule);
	if (s->fill != was->fill)
		zip_printf(z, s->fill == AUTO_COLOR ? "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"auto\"/>" : "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", s->fill);
	if (s->ntab != was->ntab || memcmp(s->tab, was->tab, sizeof s->tab)) {
		zip_put(z, "<w:tabs>");
		for (int i = 0; i < was->ntab; i++)
			zip_printf(z, "<w:tab w:val=\"clear\" w:pos=\"%d\"/>", was->tab[i].at);
		for (int i = 0; i < s->ntab; i++)
			zip_printf(z, "<w:tab w:val=\"%s\"%s w:pos=\"%d\"/>", kind[s->tab[i].kind], s->tab[i].dots ? " w:leader=\"dot\"" : "", s->tab[i].at);
		zip_put(z, "</w:tabs>");
	}
	if (s->rtl != was->rtl)
		zip_printf(z, "<w:bidi w:val=\"%d\"/>", s->rtl);
	if (s->before != was->before || s->after != was->after || s->line != was->line || s->spacing != was->spacing)
		zip_printf(z, "<w:spacing w:before=\"%d\" w:after=\"%d\" w:line=\"%d\" w:lineRule=\"%s\"/>", s->before, s->after, s->line, rule[s->spacing]);
	if (s->left != was->left || s->right != was->right || s->first != was->first || s->list != was->list || s->level != was->level)
		zip_printf(z, "<w:ind w:left=\"%d\" w:right=\"%d\" w:%s=\"%d\"/>", s->left, s->right, s->first < 0 ? "hanging" : "firstLine", abs(s->first));
	if (s->tight != was->tight)
		zip_printf(z, "<w:contextualSpacing w:val=\"%d\"/>", s->tight);
	if (s->align != was->align)
		zip_printf(z, "<w:jc w:val=\"%s\"/>", al[s->align]);
	if (style && outline)
		zip_printf(z, "<w:outlineLvl w:val=\"%d\"/>", outline - 1);
}

static const char *const style_word[] = {"Normal", "Title", "Subtitle", "heading 1", "heading 2", "heading 3", "heading 4", "Quote"};

static void styles_out(ZipOut *z, const Doc *d)
{
	zip_begin(z, "word/styles.xml", 1);
	zip_printf(z, "%s<w:styles xmlns:w=\"" W "\"><w:docDefaults><w:rPrDefault><w:rPr>", decl);
	look_out(z, &d->style[ST_NORMAL].look, NULL);
	zip_put(z, "</w:rPr></w:rPrDefault><w:pPrDefault/></w:docDefaults>");
	for (int i = 0; i < d->nstyle; i++) {
		const Style *s = &d->style[i];
		zip_printf(z, "<w:style w:type=\"paragraph\"%s%s", i ? "" : " w:default=\"1\"", i >= ST_OWN ? " w:customStyle=\"1\"" : ""), zip_attr(z, "w:styleId", s->id), zip_put(z, "><w:name");
		zip_attr(z, "w:val", i < ST_OWN ? style_word[i] : s->name), zip_put(z, "/>");
		if (i)
			zip_put(z, "<w:basedOn"), zip_attr(z, "w:val", d->style[ST_NORMAL].id), zip_put(z, "/><w:next"), zip_attr(z, "w:val", d->style[s->outline || i <= ST_SUBTITLE ? ST_NORMAL : i].id), zip_put(z, "/>");
		zip_put(z, "<w:qFormat/><w:pPr>");
		set_out(z, &s->set, i ? &d->style[ST_NORMAL].set : NULL, i ? 0 : s->outline);
		if (i && s->outline)
			zip_printf(z, "<w:outlineLvl w:val=\"%d\"/>", s->outline - 1);
		zip_put(z, "</w:pPr><w:rPr>");
		look_out(z, &s->look, i ? &d->style[ST_NORMAL].look : NULL);
		zip_put(z, "</w:rPr></w:style>");
	}
	if (d->nnote)
		zip_put(z, "<w:style w:type=\"character\" w:styleId=\"NoteNumber\"><w:name w:val=\"footnote reference\"/><w:rPr><w:vertAlign w:val=\"superscript\"/></w:rPr></w:style>");
	zip_put(z, "<w:style w:type=\"table\" w:default=\"1\" w:styleId=\"TableNormal\"><w:name w:val=\"Normal Table\"/><w:tblPr><w:tblInd w:w=\"0\" w:type=\"dxa\"/><w:tblCellMar><w:top w:w=\"0\" w:type=\"dxa\"/><w:left w:w=\"108\" w:type=\"dxa\"/>"
	           "<w:bottom w:w=\"0\" w:type=\"dxa\"/><w:right w:w=\"108\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr></w:style></w:styles>");
}

static void numbering_out(ZipOut *z, const Doc *d)
{
	static const char *const fmt[] = {"bullet", "decimal", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman", "none"};
	zip_begin(z, "word/numbering.xml", 1);
	zip_printf(z, "%s<w:numbering xmlns:w=\"" W "\">", decl);
	for (int i = 0; i < d->nlist; i++) {
		zip_printf(z, "<w:abstractNum w:abstractNumId=\"%d\"><w:multiLevelType w:val=\"multilevel\"/>", i);
		for (int k = 0; k < 9; k++) {
			const ListLevel *v = &d->list[i].lv[k];
			zip_printf(z, "<w:lvl w:ilvl=\"%d\"><w:start w:val=\"%d\"/><w:numFmt w:val=\"%s\"/><w:lvlText", k, v->from, fmt[v->kind]), zip_attr(z, "w:val", v->text);
			zip_printf(z, "/><w:lvlJc w:val=\"left\"/><w:pPr><w:ind w:left=\"%d\" w:%s=\"%d\"/></w:pPr></w:lvl>", v->left, v->hang < 0 ? "firstLine" : "hanging", abs(v->hang));
		}
		zip_put(z, "</w:abstractNum>");
	}
	for (int i = 0; i < d->nlist; i++)
		zip_printf(z, "<w:num w:numId=\"%d\"><w:abstractNumId w:val=\"%d\"/></w:num>", i + 1, i);
	zip_put(z, "</w:numbering>");
}

static void run_open(ZipOut *z, const Look *l, const Look *was)
{
	zip_put(z, l->field >= FIELD_NOTE ? "<w:r><w:rPr><w:rStyle w:val=\"NoteNumber\"/>" : "<w:r><w:rPr>"), look_out(z, l, was), zip_put(z, "</w:rPr>");
}

static int npicture, nested, noting, nrev;   /* (nested: we're in a shape's text; noting: in a note's; nrev: how many changes have been told of) */
static void rev_tag(ZipOut *z, const Doc *d, uint16_t rev, const char *end)   /* (end: "" or, with nothing in it, "/") */
{
	const Revision *r = &d->rev[rev - 1];
	zip_printf(z, "<w:%s w:id=\"%d\"", r->gone ? "del" : "ins", 1000 + nrev++), zip_attr(z, "w:author", *r->who ? r->who : "?");
	if (time_said(r->when))
		zip_printf(z, " w:date=\"%.19sZ\"", r->when);
	zip_printf(z, "%s>", end);
}
static void text_out(ZipOut *z, const Doc *d, int text);

static void words_out(ZipOut *z, const Doc *d, int text)   /* (only its letters, in a run that's open: Word has no text box in another) */
{
	const Text *t = &d->text[text];
	for (int i = 0; i < t->n; i++) {
		const Para *p = &t->p[i];
		if (i)
			zip_put(z, "<w:br/>");
		for (int a = 0, k; a < p->n; a = k) {
			for (k = a; k < p->n && p->t[k] != '\t' && p->t[k] != '\n' && strncmp(p->t + k, OBJECT, 3); k++)
				;
			if (k > a)
				zip_put(z, "<w:t xml:space=\"preserve\">"), zip_text(z, p->t + a, (size_t)(k - a)), zip_put(z, "</w:t>");
			else
				k += p->t[k] == '\t' || p->t[k] == '\n' ? 1 : 3;
		}
	}
}

/* a shape, in a run that's open */
static void drawn_out(ZipOut *z, const Doc *d, int drawn)
{
	static const char *const h[] = {"page", "margin", "column", "character", "leftMargin", "rightMargin"}, *const v[] = {"page", "margin", "paragraph", "line", "topMargin", "bottomMargin"};
	static const char *const he[] = {"", "left", "center", "right"}, *const ve[] = {"", "top", "center", "bottom"}, *const sides[] = {"bothSides", "left", "right", "largest"}, *const an[] = {"t", "ctr", "b"};
#define E(v) lround((v) * EMU)
	const Drawn *w = d->drawn[drawn - 1];
	const Shape *s = w->s;
	char t[96], pic[24];
	int in = w->go == IN_LINE, id = ++npicture;
	double tall = s->fit == FIT_GROW ? drawn_tall((Doc *)d, drawn) : s->h;
	if (nested && w->text) {
		words_out(z, d, w->text), zip_put(z, "</w:r>");
		return;
	}
	zip_put(z, w->kept ? "<w:drawing>" : "<mc:AlternateContent><mc:Choice Requires=\"wps\"><w:drawing>");
	if (in)
		zip_put(z, "<wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\">");
	else {
		zip_printf(z, "<wp:anchor distT=\"%ld\" distB=\"%ld\" distL=\"%ld\" distR=\"%ld\" simplePos=\"0\" relativeHeight=\"%d\" behindDoc=\"%d\" locked=\"0\" layoutInCell=\"1\" allowOverlap=\"1\"><wp:simplePos x=\"0\" y=\"0\"/>", E(w->room[1]), E(w->room[3]), E(w->room[0]), E(w->room[2]), w->z < 0 ? w->z + 2000000000 : w->z, w->go == BEHIND);
		zip_printf(z, "<wp:positionH relativeFrom=\"%s\">", h[w->hof]);
		w->hat ? zip_printf(z, "<wp:align>%s</wp:align>", he[w->hat]) : zip_printf(z, "<wp:posOffset>%ld</wp:posOffset>", E(s->x));
		zip_printf(z, "</wp:positionH><wp:positionV relativeFrom=\"%s\">", v[w->vof]);
		w->vat ? zip_printf(z, "<wp:align>%s</wp:align>", ve[w->vat]) : zip_printf(z, "<wp:posOffset>%ld</wp:posOffset>", E(s->y));
		zip_put(z, "</wp:positionV>");
	}
	zip_printf(z, "<wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:effectExtent l=\"0\" t=\"0\" r=\"0\" b=\"0\"/>", E(s->w), E(tall));
	if (w->go == AROUND)
		zip_printf(z, "<wp:wrapSquare wrapText=\"%s\"/>", sides[w->side]);
	else if (!in)
		zip_put(z, w->go == ABOVE_BELOW ? "<wp:wrapTopAndBottom/>" : "<wp:wrapNone/>");
	snprintf(t, sizeof t, *s->name ? "%s" : "%.60s %d", *s->name ? s->name : w->kept ? "Object" : s->kind == SH_LINE ? "Line" : w->text ? "Text Box" : "Shape", id);
	zip_printf(z, "<wp:docPr id=\"%d\"", id), zip_attr(z, "name", t);
	if (s->alt)
		zip_attr(z, "descr", s->alt);
	if (w->kept) {   /* (as it came, in the place and of the size it has now) */
		zip_put(z, "/><wp:cNvGraphicFramePr/><a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\">"), kept_out(z, d, w->kept);
		zip_printf(z, "</a:graphic></wp:%s></w:drawing></w:r>", in ? "inline" : "anchor");
		return;
	}
	zip_put(z, "/><wp:cNvGraphicFramePr/><a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:graphicData uri=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\"><wps:wsp>");
	zip_put(z, s->kind == SH_LINE ? "<wps:cNvCnPr/>" : w->text && !strcmp(s->geom, "rect") ? "<wps:cNvSpPr txBox=\"1\"/>" : "<wps:cNvSpPr/>");
	zip_put(z, "<wps:spPr><a:xfrm");
	if (fabs(s->turn) > 0.001)
		zip_printf(z, " rot=\"%ld\"", lround(s->turn * 60000));
	zip_printf(z, "%s%s><a:off x=\"0\" y=\"0\"/><a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm>", s->flipx ? " flipH=\"1\"" : "", s->flipy ? " flipV=\"1\"" : "", E(s->w), E(tall));
	art_outline_out(z, s);
	snprintf(pic, sizeof pic, "pic%d", s->fill.pic);
	if (s->fill.kind == PAINT_PIC && !s->fill.pic)
		zip_put(z, "<a:noFill/>");
	else if (s->fill.kind == PAINT_PIC && (s->crop[0] > 0 || s->crop[1] > 0 || s->crop[2] > 0 || s->crop[3] > 0))
		zip_printf(z, "<a:blipFill><a:blip r:embed=\"%s\"/><a:srcRect l=\"%ld\" t=\"%ld\" r=\"%ld\" b=\"%ld\"/><a:stretch><a:fillRect/></a:stretch></a:blipFill>", pic, lround(s->crop[0] * 1e5), lround(s->crop[1] * 1e5), lround(s->crop[2] * 1e5), lround(s->crop[3] * 1e5));
	else if (s->kind != SH_LINE)
		art_fill_out(z, &s->fill, pic);
	art_line_out(z, s);
	if (s->shadow)
		zip_put(z, "<a:effectLst><a:outerShdw blurRad=\"50800\" dist=\"38100\" dir=\"2700000\" algn=\"tl\" rotWithShape=\"0\"><a:srgbClr val=\"000000\"><a:alpha val=\"40000\"/></a:srgbClr></a:outerShdw></a:effectLst>");
	zip_put(z, "</wps:spPr>");
	if (w->text)
		zip_put(z, "<wps:txbx><w:txbxContent>"), nested++, text_out(z, d, w->text), nested--, zip_put(z, "</w:txbxContent></wps:txbx>");
	zip_printf(z, "<wps:bodyPr rot=\"0\" vert=\"horz\" wrap=\"%s\" lIns=\"%ld\" tIns=\"%ld\" rIns=\"%ld\" bIns=\"%ld\" anchor=\"%s\" anchorCtr=\"0\">%s</wps:bodyPr>", s->wrap ? "square" : "none", E(s->in[0]), E(s->in[1]), E(s->in[2]), E(s->in[3]), an[s->valign > 2 ? 0 : s->valign], s->fit == FIT_GROW ? "<a:spAutoFit/>" : "<a:noAutofit/>");
	zip_printf(z, "</wps:wsp></a:graphicData></a:graphic></wp:%s></w:drawing></mc:Choice></mc:AlternateContent></w:r>", in ? "inline" : "anchor");
#undef E
}

/* a note's number, or the mark its text begins with, in a run that's open */
static void note_out(ZipOut *z, const Doc *d, const Look *l)
{
	const Footnote *o = l->note ? &d->note[l->note - 1] : NULL;
	const char *own = o && *o->own ? o->own : NULL, *k = o && o->end ? "end" : "foot";
	if (o && l->field == FIELD_NOTE && !noting)
		zip_printf(z, "<w:%snoteReference%s w:id=\"%d\"/>", k, own ? " w:customMarkFollows=\"1\"" : "", l->note);
	else if (o && !own && noting)
		zip_printf(z, "<w:%snoteRef/>", k);
	if (own)
		zip_put(z, "<w:t xml:space=\"preserve\">"), zip_text(z, own, strlen(own)), zip_put(z, "</w:t>");
	zip_put(z, "</w:r>");
}

static void words_para(ZipOut *z, const Doc *d, const Para *p)   /* (one with no table in it) */
{
	static const char *const what[] = {"", "PAGE", "NUMPAGES", "DATE", "TIME", "FILENAME", "TITLE"};
	const Set *s = &d->set[p->set];
	const Style *st = &d->style[s->style < d->nstyle ? s->style : 0];
	uint32_t link = 0;
	uint16_t rev = 0;
	zip_put(z, "<w:p><w:pPr>");
	if (s->style)
		zip_put(z, "<w:pStyle"), zip_attr(z, "w:val", st->id), zip_put(z, "/>");
	set_out(z, s, &st->set, 0);
	zip_put(z, "<w:rPr>");
	if (p->rev)
		rev_tag(z, d, p->rev, "/");
	look_out(z, &d->look[p->look], &st->look), zip_put(z, "</w:rPr></w:pPr>");
	for (int r = 0, a = 0; r < p->nrun; a = p->run[r++].end) {
		const Look *l = &d->look[p->run[r].look];
		int e = p->run[r].end;
		if (rev && (l->link != link || l->rev != rev))
			zip_put(z, rev_gone(d, rev) ? "</w:del>" : "</w:ins>"), rev = 0;
		if (l->link != link) {
			if (link)
				zip_put(z, "</w:hyperlink>");
			link = l->link;
			if (link && *d->word[link] == '#')
				zip_put(z, "<w:hyperlink"), zip_attr(z, "w:anchor", d->word[link] + 1), zip_put(z, ">");
			else if (link)
				zip_printf(z, "<w:hyperlink r:id=\"link%u\">", link);
		}
		if (l->rev && !rev)
			rev_tag(z, d, rev = l->rev, "");
		const int gone = rev_gone(d, rev);
		for (int i = a; i < e;) {
			int k = i;
			if (l->field == FIELD_SUM && !strncmp(p->t + i, OBJECT, 3)) {   /* (it isn't in a run) */
				if (l->kept)
					kept_out(z, d, l->kept);
				i += 3;
				continue;
			}
			run_open(z, l, &st->look);
			if (!strncmp(p->t + i, OBJECT, 3) && (l->pic || l->field || l->drawn)) {
				if (l->drawn)
					drawn_out(z, d, l->drawn);
				else if (l->field >= FIELD_NOTE)
					note_out(z, d, l);
				else if (l->field) {
					zip_put(z, "<w:fldChar w:fldCharType=\"begin\"/></w:r>"), run_open(z, l, &st->look);
					zip_printf(z, "<w:%s xml:space=\"preserve\"> %s </w:%s></w:r>", gone ? "delInstrText" : "instrText", what[l->field], gone ? "delInstrText" : "instrText"), run_open(z, l, &st->look);
					zip_put(z, "<w:fldChar w:fldCharType=\"separate\"/></w:r>"), run_open(z, l, &st->look);
					zip_put(z, gone ? "<w:delText>1</w:delText></w:r>" : "<w:t>1</w:t></w:r>"), run_open(z, l, &st->look);
					zip_put(z, "<w:fldChar w:fldCharType=\"end\"/></w:r>");
				} else if (l->kept)
					kept_out(z, d, l->kept), zip_put(z, "</w:r>");
				else {
					long cx = (long)l->pw * 635, cy = (long)l->ph * 635;
					npicture++;
					zip_printf(z, "<w:drawing><wp:inline distT=\"0\" distB=\"0\" distL=\"0\" distR=\"0\"><wp:extent cx=\"%ld\" cy=\"%ld\"/><wp:docPr id=\"%d\" name=\"Picture %d\"/>", cx, cy, npicture, npicture);
					zip_printf(z, "<a:graphic xmlns:a=\"http://schemas.openxmlformats.org/drawingml/2006/main\"><a:graphicData uri=\"http://schemas.openxmlformats.org/drawingml/2006/picture\"><pic:pic xmlns:pic=\"http://schemas.openxmlformats.org/drawingml/2006/picture\">"
					              "<pic:nvPicPr><pic:cNvPr id=\"%d\" name=\"Picture %d\"/><pic:cNvPicPr/></pic:nvPicPr><pic:blipFill><a:blip r:embed=\"pic%d\"/><a:stretch><a:fillRect/></a:stretch></pic:blipFill><pic:spPr><a:xfrm><a:off x=\"0\" y=\"0\"/>"
					              "<a:ext cx=\"%ld\" cy=\"%ld\"/></a:xfrm><a:prstGeom prst=\"rect\"><a:avLst/></a:prstGeom></pic:spPr></pic:pic></a:graphicData></a:graphic></wp:inline></w:drawing></w:r>", npicture, npicture, l->pic, cx, cy);
				}
				i += 3;
				continue;
			}
			if (p->t[i] == '\t' || p->t[i] == '\n') {
				zip_put(z, p->t[i] == '\t' ? "<w:tab/></w:r>" : "<w:br/></w:r>"), i++;
				continue;
			}
			while (k < e && p->t[k] != '\t' && p->t[k] != '\n' && (k == i || strncmp(p->t + k, OBJECT, 3)))
				k++;
			zip_put(z, gone ? "<w:delText xml:space=\"preserve\">" : "<w:t xml:space=\"preserve\">"), zip_text(z, p->t + i, (size_t)(k - i)), zip_put(z, gone ? "</w:delText></w:r>" : "</w:t></w:r>");
			i = k;
		}
	}
	if (rev)
		zip_put(z, rev_gone(d, rev) ? "</w:del>" : "</w:ins>");
	zip_put(z, link ? "</w:hyperlink></w:p>" : "</w:p>");
}

static void part_out(ZipOut *z, const Doc *d, const Para *p, int a, int b)
{
	Para q = para_copy(p);
	q.rev = b < q.n ? 0 : q.rev;
	para_cut(&q, b, q.n), para_cut(&q, 0, a);
	words_para(z, d, &q), para_free(&q);
}

/* a paragraph: what's before a table in it, the table, and what's after. 1: a table was the last of it */
static int para_out(ZipOut *z, const Doc *d, const Para *p)
{
	int a = 0, k = cells_from(d, p, 0);
	if (k < 0)
		words_para(z, d, p);
	for (; k >= 0; a = k + 3, k = cells_from(d, p, a)) {
		if (k > a)
			part_out(z, d, p, a, k);
		text_out(z, d, d->drawn[d->look[para_look_at(p, k)].drawn - 1]->text);
	}
	if (a && a < p->n)
		part_out(z, d, p, a, p->n);
	return a && a == p->n;
}

static void text_out(ZipOut *z, const Doc *d, int text)
{
	const Text *b = &d->text[text];
	static const char *const jc[] = {"left", "center", "right", "left"}, *const va[] = {"top", "center", "bottom"};
	for (int i = 0; i < b->n;) {
		const Para *p = &b->p[i];
		if (!p->table) {
			if (para_out(z, d, p) && (i + 1 == b->n || b->p[i + 1].table))
				zip_put(z, "<w:p/>");
			i++;
			continue;
		}
		const Table *t = d->table[p->table - 1];
		int id = p->table;
		int32_t sum = 0;
		for (int c = 0; c < t->cols; c++)
			sum += t->width[c];
		zip_printf(z, "<w:tbl><w:tblPr><w:tblW w:w=\"%d\" w:type=\"dxa\"/><w:jc w:val=\"%s\"/>", sum, jc[t->align]);
		zip_put(z, "<w:tblBorders>");
		static const char *const side[] = {"top", "left", "bottom", "right", "insideH", "insideV"};
		for (int k = 0; k < 6; k++)
			if (t->line)
				zip_printf(z, "<w:%s w:val=\"single\" w:sz=\"%d\" w:space=\"0\" w:color=\"%06X\"/>", side[k], t->line, t->color);
			else
				zip_printf(z, "<w:%s w:val=\"nil\"/>", side[k]);
		zip_printf(z, "</w:tblBorders><w:tblLayout w:type=\"fixed\"/><w:tblCellMar><w:left w:w=\"%d\" w:type=\"dxa\"/><w:right w:w=\"%d\" w:type=\"dxa\"/></w:tblCellMar></w:tblPr><w:tblGrid>", t->pad, t->pad);
		for (int c = 0; c < t->cols; c++)
			zip_printf(z, "<w:gridCol w:w=\"%d\"/>", t->width[c]);
		zip_put(z, "</w:tblGrid>");
		for (int r = 0; r < t->rows; r++) {
			zip_put(z, "<w:tr><w:trPr>");
			if (t->height[r])
				zip_printf(z, "<w:trHeight w:val=\"%d\"/>", t->height[r]);
			zip_put(z, t->head && !r ? "<w:tblHeader/></w:trPr>" : "</w:trPr>");
			for (int c = 0; c < t->cols; c++) {
				const CellLook *k = cell_of(t, r, c);
				if (k->gone == 1)
					continue;
				int32_t w = 0;
				for (int q = c; q < t->cols && q < c + k->across; q++)
					w += t->width[q];
				zip_printf(z, "<w:tc><w:tcPr><w:tcW w:w=\"%d\" w:type=\"dxa\"/>", w);
				if (k->across > 1)
					zip_printf(z, "<w:gridSpan w:val=\"%d\"/>", k->across);
				if (k->down > 1 || k->gone == 2)
					zip_put(z, k->gone ? "<w:vMerge/>" : "<w:vMerge w:val=\"restart\"/>");
				if (k->fill != AUTO_COLOR)
					zip_printf(z, "<w:shd w:val=\"clear\" w:color=\"auto\" w:fill=\"%06X\"/>", k->fill);
				zip_printf(z, "<w:vAlign w:val=\"%s\"/></w:tcPr>", va[k->valign % 3]);
				int any = 0;
				for (; i < b->n && b->p[i].table == id && b->p[i].row == r && b->p[i].col == c; i++)
					any = !para_out(z, d, &b->p[i]);
				zip_put(z, any ? "</w:tc>" : "<w:p/></w:tc>");   /* (a cell ends with a paragraph, always) */
			}
			zip_put(z, "</w:tr>");
		}
		zip_put(z, "</w:tbl>");
		while (i < b->n && b->p[i].table == id)   /* (none are left; were one, it'd go round for ever) */
			i++;
	}
}

static const char *const margin[] = {"footer", "header"};   /* (by a text's number: header1.xml is what's on most pages, 2 the first's, 3 the even ones') */
static const char *const notes_part[] = {"footnotes", "endnotes"};
static void numbers_out(ZipOut *z, const Doc *d, const int *nnote, int all)   /* (how the notes are numbered; all: and what's between them and the text) */
{
	static const char *const fmt[] = {"decimal", "decimal", "lowerLetter", "upperLetter", "lowerRoman", "upperRoman", "decimal"};
	for (int i = 0; i < 2; i++)
		if (nnote[i])
			zip_printf(z, "<w:%snotePr><w:numFmt w:val=\"%s\"/>%s</w:%snotePr>", i ? "end" : "foot", fmt[d->notes[i]], !all ? "" : i ? "<w:endnote w:id=\"-1\"/><w:endnote w:id=\"0\"/>" : "<w:footnote w:id=\"-1\"/><w:footnote w:id=\"0\"/>", i ? "end" : "foot");
}
static int margin_kept(const Doc *d, int t) { return text_filled(d, t) && margin_there(d, t); }

static void rels_out(ZipOut *z, const Doc *d, const char *name, int body, const int *nnote, const uint8_t *pic, const uint8_t *word, const uint8_t *kept)
{
	zip_begin(z, name, 1);
	zip_printf(z, "%s<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\">", decl);
	if (body) {
		zip_put(z, "<Relationship Id=\"s1\" Type=\"" R "/styles\" Target=\"styles.xml\"/><Relationship Id=\"s2\" Type=\"" R "/numbering\" Target=\"numbering.xml\"/><Relationship Id=\"s3\" Type=\"" R "/settings\" Target=\"settings.xml\"/>");
		for (int t = HEADER; t < TEXTS; t++)
			if (margin_kept(d, t))
				zip_printf(z, "<Relationship Id=\"%c%d\" Type=\"" R "/%s\" Target=\"%s%d.xml\"/>", t & 1 ? 'h' : 'f', (t + 1) / 2, margin[t & 1], margin[t & 1], (t + 1) / 2);
		for (int i = 0; i < 2; i++)
			if (nnote[i])
				zip_printf(z, "<Relationship Id=\"n%d\" Type=\"" R "/%s\" Target=\"%s.xml\"/>", i, notes_part[i], notes_part[i]);
	}
	for (int i = 0; i < d->npic; i++)
		if (pic[i])
			zip_printf(z, "<Relationship Id=\"pic%d\" Type=\"" R "/image\" Target=\"media/image%d.%s\"/>", i + 1, i + 1, d->pic[i].kind);
	for (int i = 1; i < d->nword; i++)
		if (word[i] && *d->word[i] != '#')
			zip_printf(z, "<Relationship Id=\"link%d\" Type=\"" R "/hyperlink\" TargetMode=\"External\"", i), zip_attr(z, "Target", d->word[i]), zip_put(z, "/>");
	kept_rels_out(z, d, kept);
	zip_put(z, "</Relationships>");
}

static void part_begin(ZipOut *z, const Doc *d, const char *part)   /* (its first tag, with all the names it may use) */
{
	zip_printf(z, "%s<w:%s xmlns:w=\"" W "\" xmlns:r=\"" R "\" xmlns:wp=\"http://schemas.openxmlformats.org/drawingml/2006/wordprocessingDrawing\"%s>", decl, part, d->ndrawn ? " xmlns:mc=\"http://schemas.openxmlformats.org/markup-compatibility/2006\" xmlns:wps=\"http://schemas.microsoft.com/office/word/2010/wordprocessingShape\"" : "");
}

int docx_save(Doc *d, const char *path)
{
	ZipOut *z = zip_make(path);
	if (!z)
		return -1;
	npicture = nested = noting = nrev = 0;
	int nnote[2], *note[2] = {notes_used(d, 0, &nnote[0]), notes_used(d, 1, &nnote[1])};
	uint8_t *pic = calloc((size_t)d->npic + 1, 1), *word = calloc((size_t)d->nword + 1, 1), *kept = calloc((size_t)d->nkept + 1, 1), *there = calloc((size_t)d->nkept + 1, 1);   /* (there: in one of its parts) */
	if (!pic || !word || !kept || !there)
		abort();
	used_in(d, pic, word);
	for (int t = 0; t < TEXTS; t++)
		(void)(!t || margin_kept(d, t) ? kept_in(d, t, kept) : 0);
	zip_begin(z, "[Content_Types].xml", 1);
	zip_printf(z, "%s<Types xmlns=\"http://schemas.openxmlformats.org/package/2006/content-types\"><Default Extension=\"rels\" ContentType=\"application/vnd.openxmlformats-package.relationships+xml\"/><Default Extension=\"xml\" ContentType=\"application/xml\"/>"
	              PIC_TYPES, decl);
	static const char wm[] = "application/vnd.openxmlformats-officedocument.wordprocessingml.";
	zip_printf(z, "<Override PartName=\"/word/document.xml\" ContentType=\"%sdocument.main+xml\"/><Override PartName=\"/word/styles.xml\" ContentType=\"%sstyles+xml\"/><Override PartName=\"/word/numbering.xml\" ContentType=\"%snumbering+xml\"/>"
	              "<Override PartName=\"/word/settings.xml\" ContentType=\"%ssettings+xml\"/>", wm, wm, wm, wm);
	for (int t = HEADER; t < TEXTS; t++)
		if (margin_kept(d, t))
			zip_printf(z, "<Override PartName=\"/word/%s%d.xml\" ContentType=\"%s%s+xml\"/>", margin[t & 1], (t + 1) / 2, wm, margin[t & 1]);
	for (int i = 0; i < 2; i++)
		if (nnote[i])
			zip_printf(z, "<Override PartName=\"/word/%s.xml\" ContentType=\"%s%s+xml\"/>", notes_part[i], wm, notes_part[i]);
	kept_types_out(z, d, kept);
	zip_put(z, "<Override PartName=\"/docProps/core.xml\" ContentType=\"application/vnd.openxmlformats-package.core-properties+xml\"/></Types>");
	zip_begin(z, "_rels/.rels", 1);
	zip_printf(z, "%s<Relationships xmlns=\"http://schemas.openxmlformats.org/package/2006/relationships\"><Relationship Id=\"r1\" Type=\"" R "/officeDocument\" Target=\"word/document.xml\"/>"
	              "<Relationship Id=\"r2\" Type=\"http://schemas.openxmlformats.org/package/2006/relationships/metadata/core-properties\" Target=\"docProps/core.xml\"/></Relationships>", decl);
	zip_begin(z, "docProps/core.xml", 1);
	zip_printf(z, "%s<cp:coreProperties xmlns:cp=\"http://schemas.openxmlformats.org/package/2006/metadata/core-properties\" xmlns:dc=\"http://purl.org/dc/elements/1.1/\" xmlns:dcterms=\"http://purl.org/dc/terms/\" xmlns:xsi=\"http://www.w3.org/2001/XMLSchema-instance\"><dc:title>", decl);
	zip_text(z, d->title, strlen(d->title)), zip_put(z, "</dc:title>");
	if (*d->author)
		zip_put(z, "<dc:creator>"), zip_text(z, d->author, strlen(d->author)), zip_put(z, "</dc:creator>");
	if (time_said(d->made))
		zip_printf(z, "<dcterms:created xsi:type=\"dcterms:W3CDTF\">%.19sZ</dcterms:created>", d->made);
	zip_put(z, "</cp:coreProperties>");
	for (int i = 0; i < TEXTS; i++) {
		char name[64];
		const char *part = !i ? "document" : i & 1 ? "hdr" : "ftr";
		if (i && !margin_kept(d, i))
			continue;
		snprintf(name, sizeof name, i ? "word/_rels/%s%d.xml.rels" : "word/_rels/document.xml.rels", margin[i & 1], (i + 1) / 2);
		memset(there, 0, (size_t)d->nkept + 1), (void)kept_here(d, i, there);
		rels_out(z, d, name, i == BODY, nnote, pic, word, there);
		snprintf(name, sizeof name, i ? "word/%s%d.xml" : "word/document.xml", margin[i & 1], (i + 1) / 2);
		zip_begin(z, name, 1);
		part_begin(z, d, part), zip_put(z, i ? "" : "<w:body>");
		text_out(z, d, i);
		if (i == BODY) {
			const Sheet *g = &d->page;
			zip_put(z, "<w:sectPr>");
			static const char *const type[] = {"default", "first", "even"};
			for (int t = HEADER; t < TEXTS; t++)
				if (margin_kept(d, t))
					zip_printf(z, "<w:%sReference w:type=\"%s\" r:id=\"%c%d\"/>", margin[t & 1], type[(t - 1) / 2], t & 1 ? 'h' : 'f', (t + 1) / 2);
			numbers_out(z, d, nnote, 0);
			zip_printf(z, "<w:pgSz w:w=\"%.0f\" w:h=\"%.0f\"%s/><w:pgMar w:top=\"%.0f\" w:right=\"%.0f\" w:bottom=\"%.0f\" w:left=\"%.0f\" w:header=\"%.0f\" w:footer=\"%.0f\" w:gutter=\"0\"/>%s</w:sectPr></w:body>", g->w * 20, g->h * 20,
			           g->w > g->h ? " w:orient=\"landscape\"" : "", g->top * 20, g->right * 20, g->bottom * 20, g->left * 20, g->head * 20, g->foot * 20, g->other_first ? "<w:titlePg/>" : "");
		}
		zip_printf(z, "</w:%s>", part);
	}
	for (int i = 0; i < 2; i++) {
		char name[64];
		if (!nnote[i])
			continue;
		snprintf(name, sizeof name, "word/_rels/%s.xml.rels", notes_part[i]);
		memset(there, 0, (size_t)d->nkept + 1);
		for (int k = 0; k < nnote[i]; k++)
			(void)kept_here(d, d->note[note[i][k] - 1].text, there);
		rels_out(z, d, name, 0, nnote, pic, word, there);
		snprintf(name, sizeof name, "word/%s.xml", notes_part[i]), zip_begin(z, name, 1);
		part_begin(z, d, notes_part[i]);
		static const char *const bar[] = {"separator", "continuationSeparator"};
		for (int k = 0; k < 2; k++)   /* (the lines above them) */
			zip_printf(z, "<w:%snote w:type=\"%s\" w:id=\"%d\"><w:p><w:pPr><w:spacing w:after=\"0\" w:line=\"240\" w:lineRule=\"auto\"/></w:pPr><w:r><w:%s/></w:r></w:p></w:%snote>", i ? "end" : "foot", bar[k], k - 1, bar[k], i ? "end" : "foot");
		noting = 1;
		for (int k = 0; k < nnote[i]; k++)
			zip_printf(z, "<w:%snote w:id=\"%d\">", i ? "end" : "foot", note[i][k]), text_out(z, d, d->note[note[i][k] - 1].text), zip_printf(z, "</w:%snote>", i ? "end" : "foot");
		noting = 0;
		zip_printf(z, "</w:%s>", notes_part[i]);
	}
	styles_out(z, d), numbering_out(z, d);
	zip_begin(z, "word/settings.xml", 1);
	zip_printf(z, "%s<w:settings xmlns:w=\"" W "\">%s<w:defaultTabStop w:val=\"720\"/>%s", decl, d->tracking ? "<w:trackRevisions/>" : "", d->page.other_even ? "<w:evenAndOddHeaders/>" : "");
	numbers_out(z, d, nnote, 1);
	zip_printf(z, "<w:compat>%s<w:compatSetting w:name=\"compatibilityMode\" w:uri=\"http://schemas.microsoft.com/office/word\" w:val=\"15\"/></w:compat></w:settings>", d->adds ? "<w:doNotUseHTMLParagraphAutoSpacing/>" : "");
	for (int i = 0; i < d->npic; i++) {
		char name[64];
		if (!pic[i])
			continue;
		snprintf(name, sizeof name, "word/media/image%d.%s", i + 1, d->pic[i].kind);
		zip_begin(z, name, 0), zip_write(z, d->pic[i].data, d->pic[i].n);
	}
	kept_parts_out(z, d, kept);
	free(pic), free(word), free(kept), free(there), free(note[0]), free(note[1]);
	return zip_make_end(z);
}
