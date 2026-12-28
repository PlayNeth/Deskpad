/* zones TIMES: how far each zone named in the input is from UTC at each of the times in that file, and whether it's summer time
 * there (common/zone.c), a line a zone, for desktest.py to hold against Python's; the program's own time zone stays as it was.
 * zones break SEED: the files of the zones named, broken in every way, which mustn't bring it down (built with sanitizers) */
#include "util.h"
#include "zone.h"

static long long times[100000];

static void broken(const char *name)
{
	static unsigned char b[1 << 17], was[sizeof b];
	char path[300];
	snprintf(path, sizeof path, "/usr/share/zoneinfo/%s", name);
	FILE *f = fopen(path, "rb");
	size_t n = f ? fread(was, 1, sizeof was, f) : 0;
	if (f)
		fclose(f);
	for (int i = 0; n && i < 3000; i++) {
		size_t len = i % 3 ? n : (size_t)rand() % (n + 1);
		memcpy(b, was, n);
		for (int k = rand() % 6; k--;) {   /* (its head, the rule at its end, or anywhere) */
			size_t at = rand() % 3 ? (size_t)rand() % n : rand() % 2 ? (size_t)rand() % 44 : n - 1 - (size_t)rand() % (n < 40 ? n : 40);
			b[at] = rand() % 3 ? (unsigned char)rand() : (unsigned char)"\n,M/<>-0J9"[rand() % 10];
		}
		unsigned char *tight = malloc(len + 1);   /* (what's read past its end is seen) */
		memcpy(tight, b, len);
		ZoneFile *z = zone_read(tight, len);
		free(tight);
		struct tm tm;
		for (int k = 0; z && k < 8; k++)
			zone_local(z, (time_t)(((long long)rand() << 32 | rand()) >> (rand() % 40)) * (rand() % 2 ? 1 : -1), &tm);
		zone_free(z);
	}
}

int main(int argc, char **argv)
{
	char name[200];
	int n = 0, breaking = argc > 2;
	FILE *f = breaking || argc < 2 ? NULL : fopen(argv[1], "r");
	while (f && n < LEN(times) && fscanf(f, "%lld", &times[n]) == 1)
		n++;
	if (f)
		fclose(f);
	if (breaking)
		srand((unsigned)atoi(argv[2]));
	time_t now = time(NULL);
	struct tm a = *localtime(&now);
	while (scanf("%199s", name) == 1) {
		if (breaking) {
			broken(name);
			continue;
		}
		ZoneFile *z = zone_open(name);
		if (!z) {
			puts("none");
			continue;
		}
		for (int i = 0; i < n; i++) {
			struct tm tm, u;   /* (timegm puts the one it's given in UTC) */
			if (zone_local(z, (time_t)times[i], &tm) || (u = tm, timegm(&u)) - (time_t)times[i] != zone_offset(z, (time_t)times[i], NULL))
				printf("? ");
			else {
				/* (and back: the same moment, or the hour that comes twice) */
				time_t back = zone_when(z, &tm);
				struct tm again;
				zone_local(z, back, &again);
				printf("%ld%s%s ", tm.tm_gmtoff, tm.tm_isdst ? "s" : "", again.tm_hour != tm.tm_hour || again.tm_min != tm.tm_min ? "!" : "");
			}
		}
		putchar('\n');
		zone_free(z);
	}
	struct tm b = *localtime(&now);
	if (memcmp(&a, &b, sizeof a))
		puts("the program's own time is another");
	return 0;
}
