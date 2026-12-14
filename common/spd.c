#include "spd.h"

#include <stdio.h>
#include <string.h>

/* the makers met most on memory, by their JEDEC number (JEP106: the bank, counted from 1, and the code with its
 * parity bit) */
static const struct { unsigned char bank, code; const char *name; } makers[] = {
	{1, 0x2c, "Micron"}, {1, 0xad, "SK hynix"}, {1, 0xce, "Samsung"}, {2, 0x98, "Kingston"}, {3, 0x9e, "Corsair"},
	{4, 0x0b, "Nanya"},  {5, 0xcb, "ADATA"},    {5, 0xcd, "G.Skill"}, {5, 0xef, "Team Group"}, {6, 0x9b, "Crucial"},
};

static void maker_name(unsigned char cont, unsigned char code, char *out, size_t n)
{
	*out = 0;
	for (size_t i = 0; i < sizeof makers / sizeof *makers; i++)
		if (makers[i].bank == (cont & 0x7f) + 1 && makers[i].code == code)
			snprintf(out, n, "%s", makers[i].name);
}

/* the part number: printable ASCII, padded with spaces */
static void part_text(const unsigned char *b, int len, char *out, size_t n)
{
	size_t k = 0;
	for (int i = 0; i < len && k + 1 < n; i++)
		if (b[i] >= 0x20 && b[i] < 0x7f)
			out[k++] = (char)b[i];
	while (k && out[k - 1] == ' ')
		k--;
	out[k] = 0;
}

static int bcd(unsigned char v)
{
	return (v >> 4) < 10 && (v & 15) < 10 ? (v >> 4) * 10 + (v & 15) : 0;
}

/* who, what and when: the same fields in DDR4 and DDR5, at different places */
static void made(const unsigned char *id, const unsigned char *part, int part_len, const unsigned char *chips,
                 SpdInfo *o)
{
	maker_name(id[0], id[1], o->maker, sizeof o->maker);
	maker_name(chips[0], chips[1], o->chips, sizeof o->chips);
	part_text(part, part_len, o->part, sizeof o->part);
	if (id[3] || id[4]) {   /* (the year's two digits and the week, in BCD) */
		o->year = 2000 + bcd(id[3]);
		o->week = bcd(id[4]);
		if (o->week < 1 || o->week > 53)
			o->year = o->week = 0;
	}
	snprintf(o->serial, sizeof o->serial, "%02X%02X%02X%02X", id[5], id[6], id[7], id[8]);
}

/* a clock period as the speed it's known by: the nearest 33.33 MT/s (750 ps: DDR4-2666, 625 ps: 3200) */
static int speed_of(int tck_ps)
{
	return (60000 + tck_ps / 2) / tck_ps * 100 / 3;
}

static const char *kind_name(int type)
{
	static const char *const names[] = {"", "RDIMM", "UDIMM", "SO-DIMM", "LRDIMM"};
	return type >= 1 && type <= 4 ? names[type] : "";
}

/* ----- DDR4 ----- */

/* a time in clock cycles, as JEDEC rounds it for DDR4 (a cycle's 2.6% short of the next still counts as it) */
static int cycles4(int t_ps, int tck_ps)
{
	return t_ps > 0 ? (int)(((long long)t_ps * 1000 / tck_ps + 974) / 1000) : 0;
}

/* a time kept in eighths of a nanosecond, with its correction in picoseconds (a signed byte) */
static int mtb(unsigned v, unsigned char fine)
{
	return (int)v * 125 + (signed char)fine;
}

static unsigned crc16(const unsigned char *b, int n)
{
	unsigned crc = 0;
	for (int i = 0; i < n; i++) {
		crc ^= (unsigned)b[i] << 8;
		for (int k = 0; k < 8; k++)
			crc = crc & 0x8000 ? (crc << 1) ^ 0x1021 : crc << 1;
	}
	return crc & 0xffff;
}

static int ddr4(const unsigned char *b, size_t n, SpdInfo *o)
{
	if (n < 384 || crc16(b, 126) != (b[126] | (unsigned)b[127] << 8))
		return 0;
	if ((b[17] & 15) != 0)   /* (the timebases: only 125 ps and 1 ps are defined) */
		return 0;
	o->ddr = 4;
	snprintf(o->kind, sizeof o->kind, "%s", kind_name(b[3] & 15));
	o->ranks = ((b[12] >> 3) & 7) + 1;
	int die = b[4] & 15, width = 4 << (b[12] & 7), bus = 8 << (b[13] & 7);
	if (die <= 9 && (b[12] & 7) <= 3 && (b[13] & 7) <= 3) {
		/* (a chip's megabits from 256 up, an eighth of that in bytes, times the chips a rank needs) */
		o->bytes = (32ull << 20 << die) * (unsigned)(bus / width) * (unsigned)o->ranks;
		if ((b[6] & 3) == 2)   /* (3DS: several dies to a chip) */
			o->bytes *= (unsigned)((b[6] >> 4) & 7) + 1;
	}
	made(b + 320, b + 329, 20, b + 350, o);

	SpdProfile *p = &o->prof[o->nprof];
	int tck = mtb(b[18], b[125]);
	if (tck >= 200 && tck <= 2000) {
		snprintf(p->name, sizeof p->name, "JEDEC");
		p->mts = speed_of(tck);
		p->millivolts = 1200;
		p->cl = cycles4(mtb(b[24], b[123]), tck);
		p->trcd = cycles4(mtb(b[25], b[122]), tck);
		p->trp = cycles4(mtb(b[26], b[121]), tck);
		p->tras = cycles4(mtb((b[27] & 15u) << 8 | b[28], 0), tck);
		p->trc = cycles4(mtb((b[27] & 0xf0u) << 4 | b[29], b[120]), tck);
		p->trfc1 = cycles4(mtb(b[30] | (unsigned)b[31] << 8, 0), tck);
		p->trfc2 = cycles4(mtb(b[32] | (unsigned)b[33] << 8, 0), tck);
		p->trfc4 = cycles4(mtb(b[34] | (unsigned)b[35] << 8, 0), tck);
		p->tfaw = cycles4(mtb((b[36] & 15u) << 8 | b[37], 0), tck);
		p->trrd_s = cycles4(mtb(b[38], b[119]), tck);
		p->trrd_l = cycles4(mtb(b[39], b[118]), tck);
		p->tccd_l = cycles4(mtb(b[40], b[117]), tck);
		p->twr = cycles4(mtb((b[41] & 15u) << 8 | b[42], 0), tck);
		p->twtr_s = cycles4(mtb((b[43] & 15u) << 8 | b[44], 0), tck);
		p->twtr_l = cycles4(mtb((b[43] & 0xf0u) << 4 | b[45], 0), tck);
		o->nprof++;
	}
	/* XMP 2.0: up to two faster profiles the maker tested, each with its voltage */
	if (n >= 487 && b[384] == 0x0c && b[385] == 0x4a)
		for (int i = 0; i < 2; i++) {
			const unsigned char *x = b + 393 + 47 * i;
			tck = mtb(x[3], x[38]);
			if (!(b[386] & (1 << i)) || tck < 200 || tck > 2000)
				continue;
			p = &o->prof[o->nprof++];
			snprintf(p->name, sizeof p->name, "XMP %d", i + 1);
			p->mts = speed_of(tck);
			p->millivolts = (x[0] >> 7) * 1000 + (x[0] & 0x7f) * 10;
			p->cl = cycles4(mtb(x[8], x[37]), tck);
			p->trcd = cycles4(mtb(x[9], x[36]), tck);
			p->trp = cycles4(mtb(x[10], x[35]), tck);
			p->tras = cycles4(mtb((x[11] & 15u) << 8 | x[12], 0), tck);
			p->trc = cycles4(mtb((x[11] & 0xf0u) << 4 | x[13], x[34]), tck);
			p->trfc1 = cycles4(mtb(x[14] | (unsigned)x[15] << 8, 0), tck);
			p->trfc2 = cycles4(mtb(x[16] | (unsigned)x[17] << 8, 0), tck);
			p->trfc4 = cycles4(mtb(x[18] | (unsigned)x[19] << 8, 0), tck);
			p->tfaw = cycles4(mtb((x[20] & 15u) << 8 | x[21], 0), tck);
			p->trrd_s = cycles4(mtb(x[22], x[33]), tck);
			p->trrd_l = cycles4(mtb(x[23], x[32]), tck);
		}
	return o->nprof > 0;
}

/* ----- DDR5 ----- */

/* DDR5 keeps its times whole, in picoseconds, and rounds them down (after 0.3% off, for what's lost keeping the
 * clock's period in whole picoseconds) */
static int cycles5(int t_ps, int tck_ps)
{
	return t_ps > 0 ? (int)(((long long)t_ps * 997 / tck_ps + 1000) / 1000) : 0;
}

static int le16(const unsigned char *b)
{
	return b[0] | b[1] << 8;
}

static int ddr5(const unsigned char *b, size_t n, SpdInfo *o)
{
	if (n < 554)
		return 0;
	int tck = le16(b + 20);
	if (tck < 150 || tck > 1000 || !le16(b + 30))
		return 0;
	o->ddr = 5;
	snprintf(o->kind, sizeof o->kind, "%s", kind_name(b[3] & 15));
	o->ranks = ((b[234] >> 3) & 7) + 1;
	made(b + 512, b + 521, 30, b + 552, o);
	SpdProfile *p = &o->prof[o->nprof++];
	snprintf(p->name, sizeof p->name, "JEDEC");
	p->mts = speed_of(tck);
	p->millivolts = (b[16] >> 4) == 0 ? 1100 : 0;
	p->cl = cycles5(le16(b + 30), tck);
	p->trcd = cycles5(le16(b + 32), tck);
	p->trp = cycles5(le16(b + 34), tck);
	p->tras = cycles5(le16(b + 36), tck);
	p->trc = cycles5(le16(b + 38), tck);
	p->twr = cycles5(le16(b + 40), tck);
	p->trfc1 = cycles5(le16(b + 42) * 1000, tck);   /* (these three in nanoseconds) */
	p->trfc2 = cycles5(le16(b + 44) * 1000, tck);
	p->trrd_l = cycles5(le16(b + 70), tck);
	p->tccd_l = cycles5(le16(b + 73), tck);
	p->tfaw = cycles5(le16(b + 82), tck);
	p->trtp = cycles5(le16(b + 91), tck);
	/* (each of these has a least count of cycles of its own, whatever the time comes to) */
	if (p->trrd_l < b[72])
		p->trrd_l = b[72];
	if (p->tccd_l < b[75])
		p->tccd_l = b[75];
	if (p->tfaw < b[84])
		p->tfaw = b[84];
	if (p->trtp < b[93])
		p->trtp = b[93];
	return 1;
}

int spd_decode(const unsigned char *b, size_t n, SpdInfo *out)
{
	memset(out, 0, sizeof *out);
	if (n < 4)
		return 0;
	return b[2] == 0x0c ? ddr4(b, n, out) : b[2] == 0x12 ? ddr5(b, n, out) : 0;
}
