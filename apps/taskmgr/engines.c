/* How busy each graphics card's engines are (video decoding and encoding, and Intel's 3D), as Windows' Task
 * Manager shows them: the kernel counts each DRM client's time on each engine in /proc/<pid>/fdinfo (amdgpu's and
 * i915's in nanoseconds, Xe's in cycles of the engine's clock), and what's added between two samples, over the
 * time between them, is how busy it was. Only the user's own processes can be read: what others (another user's
 * programs, a root X server) do isn't counted. NVIDIA's come from NVML, in stats.c. */
#define _GNU_SOURCE
#include "taskmgr.h"

#include <dirent.h>
#include <limits.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { E_DEC, E_ENC, E_3D, NE };   /* (Intel's: E_DEC its video engine, E_ENC its video enhancement engine) */

/* a client's totals as last read, to take from the next */
typedef struct {
	char pdev[24];
	unsigned long id;
	uint64_t ns[NE], cyc[NE], tot[NE];
	int seen;
} Client;

static Client *clients;
static int nclients, cclients, first = 1;

/* the engines' names, by driver: which of the three each counts toward */
static int engine_of(const char *driver, const char *name)
{
	if (!strcmp(driver, "amdgpu")) {
		if (!strcmp(name, "dec") || !strncmp(name, "dec_", 4) || !strcmp(name, "jpeg"))
			return E_DEC;
		if (!strcmp(name, "enc") || !strncmp(name, "enc_", 4))
			return E_ENC;
		if (!strcmp(name, "gfx") || !strcmp(name, "compute"))
			return E_3D;   /* (only each process's: the card's own is gpu_busy_percent's) */
		return -1;
	}
	if (!strcmp(driver, "i915"))
		return !strcmp(name, "video") ? E_DEC : !strcmp(name, "video-enhance") ? E_ENC : !strcmp(name, "render") ? E_3D : -1;
	if (!strcmp(driver, "xe"))
		return !strcmp(name, "vcs") ? E_DEC : !strcmp(name, "vecs") ? E_ENC : !strcmp(name, "rcs") ? E_3D : -1;
	return -1;
}

static const char *proc_root(void)
{
	const char *r = getuid() != 0 ? getenv("DESKPAD_PROCFS") : NULL;   /* (a copy of one, for trying it out) */
	return r && *r ? r : "/proc";
}

static Client *client(const char *pdev, unsigned long id)
{
	for (int i = 0; i < nclients; i++)
		if (clients[i].id == id && !strcmp(clients[i].pdev, pdev))
			return &clients[i];
	if (nclients == cclients) {
		int c = cclients ? cclients * 2 : 32;
		Client *nc = realloc(clients, (size_t)c * sizeof *nc);
		if (!nc)
			return NULL;
		clients = nc;
		cclients = c;
	}
	Client *k = &clients[nclients++];
	memset(k, 0, sizeof *k);
	snprintf(k->pdev, sizeof k->pdev, "%s", pdev);
	k->id = id;
	k->seen = -1;   /* (new: its totals so far are the base, unless it came after the first sample) */
	return k;
}

/* one DRM file's fdinfo: what's been added since it was last read goes to its card */
static void read_fdinfo(const char *path, pid_t pid, double dt, double add_ns[MAX_GPU][NE],
                        double add_cyc[MAX_GPU][NE], double add_tot[MAX_GPU][NE], int cap[MAX_GPU][NE])
{
	FILE *f = fopen(path, "r");
	if (!f)
		return;
	char line[256], driver[16] = "", pdev[24] = "";
	unsigned long id = 0;
	int have_id = 0;
	uint64_t ns[NE] = {0}, cyc[NE] = {0}, tot[NE] = {0};
	int capacity[NE] = {0};
	char names[24][24];
	uint64_t vals[24];
	int kinds[24], nv = 0;   /* (kinds: 0 ns, 1 cycles, 2 total cycles, 3 capacity; read before the driver may be known) */
	while (fgets(line, sizeof line, f)) {
		char key[64], val[64];
		if (sscanf(line, "%63[^:]: %63s", key, val) != 2)
			continue;
		if (!strcmp(key, "drm-driver"))
			snprintf(driver, sizeof driver, "%.15s", val);
		else if (!strcmp(key, "drm-pdev"))
			snprintf(pdev, sizeof pdev, "%.23s", val);
		else if (!strcmp(key, "drm-client-id"))
			id = strtoul(val, NULL, 10), have_id = 1;
		else if (nv < 24) {
			static const char *const pre[4] = {"drm-engine-capacity-", "drm-engine-", "drm-total-cycles-", "drm-cycles-"};
			static const int kind[4] = {3, 0, 2, 1};
			for (int k = 0; k < 4; k++)
				if (!strncmp(key, pre[k], strlen(pre[k]))) {
					snprintf(names[nv], sizeof names[0], "%.23s", key + strlen(pre[k]));
					vals[nv] = strtoull(val, NULL, 10);
					kinds[nv++] = kind[k];
					break;
				}
		}
	}
	fclose(f);
	if (!have_id || !*pdev)
		return;
	int g = -1;
	for (int i = 0; i < st.ngpu; i++)
		if (!strcmp(st.gpu[i].pci, pdev))
			g = i;
	if (g < 0)
		return;
	for (int i = 0; i < nv; i++) {
		int e = engine_of(driver, names[i]);
		if (e < 0)
			continue;
		switch (kinds[i]) {
		case 0: ns[e] += vals[i]; break;
		case 1: cyc[e] += vals[i]; break;
		case 2: tot[e] = vals[i] > tot[e] ? vals[i] : tot[e]; break;
		default: capacity[e] += (int)vals[i];
		}
	}
	Client *c = client(pdev, id);
	if (!c || c->seen == 1)
		return;   /* (the same client through another file: counted once) */
	int base = c->seen < 0 && first;
	double busiest = base ? -1 : 0;   /* (its process's share of the card: its busiest engine, as Windows shows it) */
	for (int e = 0; e < NE; e++) {
		if (capacity[e] > cap[g][e])
			cap[g][e] = capacity[e];
		if (!base) {
			double dns = ns[e] >= c->ns[e] ? (double)(ns[e] - c->ns[e]) : 0;
			double dcyc = cyc[e] >= c->cyc[e] ? (double)(cyc[e] - c->cyc[e]) : 0;
			double dtot = tot[e] >= c->tot[e] ? (double)(tot[e] - c->tot[e]) : 0;
			add_ns[g][e] += dns;
			add_cyc[g][e] += dcyc;
			if (dtot > add_tot[g][e])
				add_tot[g][e] = dtot;   /* (the engine's clock: the same for every client) */
			int k = capacity[e] > 0 ? capacity[e] : 1;
			double b = dtot > 0 ? 100 * dcyc / (dtot * k) : dt > 0 ? 100 * dns / (dt * 1e9 * k) : 0;
			if (b > busiest)
				busiest = b;
		}
		c->ns[e] = ns[e], c->cyc[e] = cyc[e], c->tot[e] = tot[e];
	}
	c->seen = 1;
	if (busiest >= 0)
		usage_gpu(pid, busiest);
}

void engines_sample(double dt)
{
	static double add_ns[MAX_GPU][NE], add_cyc[MAX_GPU][NE], add_tot[MAX_GPU][NE];
	static int cap[MAX_GPU][NE];
	memset(add_ns, 0, sizeof add_ns);
	memset(add_cyc, 0, sizeof add_cyc);
	memset(add_tot, 0, sizeof add_tot);
	memset(cap, 0, sizeof cap);
	for (int i = 0; i < nclients; i++)
		clients[i].seen = clients[i].seen < 0 ? -1 : 0;
	const char *root = proc_root();
	usage_begin();   /* (the TCP connections' counts, for the descriptors read below) */
	DIR *pd = opendir(root);
	struct dirent *pe;
	while (pd && (pe = readdir(pd))) {
		if (pe->d_name[0] < '1' || pe->d_name[0] > '9')
			continue;
		char p[PATH_MAX];
		snprintf(p, sizeof p, "%s/%s/fd", root, pe->d_name);
		DIR *fd = opendir(p);
		struct dirent *fe;
		while (fd && (fe = readdir(fd))) {
			if (fe->d_name[0] == '.')
				continue;
			char link[PATH_MAX], target[64];
			snprintf(link, sizeof link, "%s/%s/fd/%s", root, pe->d_name, fe->d_name);
			ssize_t k = readlink(link, target, sizeof target - 1);
			if (k <= 0)
				continue;
			target[k] = 0;
			pid_t pid = (pid_t)atoi(pe->d_name);
			if (!strncmp(target, "socket:[", 8)) {
				usage_socket(pid, strtoul(target + 8, NULL, 10));
				continue;
			}
			if (strncmp(target, "/dev/dri/", 9))
				continue;
			snprintf(link, sizeof link, "%s/%s/fdinfo/%s", root, pe->d_name, fe->d_name);
			read_fdinfo(link, pid, dt, add_ns, add_cyc, add_tot, cap);
		}
		if (fd)
			closedir(fd);
	}
	if (pd)
		closedir(pd);
	usage_end();
	int w = 0;   /* (clients gone: forgotten) */
	for (int i = 0; i < nclients; i++)
		if (clients[i].seen)
			clients[w++] = clients[i];
	nclients = w;
	for (int i = 0; i < nclients; i++)
		if (clients[i].seen < 0)
			clients[i].seen = 0;
	int was_first = first;
	first = 0;
	for (int g = 0; g < st.ngpu; g++) {
		Gpu *gp = &st.gpu[g];
		if (gp->nvml || !gp->video)
			continue;   /* (NVML's are read in stats.c) */
		for (int e = 0; e < NE; e++) {
			double busy = -1;
			int c = cap[g][e] > 0 ? cap[g][e] : 1;
			if (add_tot[g][e] > 0)   /* (Xe: the cycles it was busy, of its clock's) */
				busy = 100 * add_cyc[g][e] / (add_tot[g][e] * c);
			else if (dt > 0 && !was_first)
				busy = 100 * add_ns[g][e] / (dt * 1e9 * c);
			if (busy > 100)
				busy = 100;
			if (e == E_DEC)
				gp->vdec = busy;
			else if (e == E_ENC)
				gp->venc = busy;
			else if (busy >= 0 && gp->vendor == GPU_INTEL) {   /* (its 3D engine's time: better than its clock) */
				gp->util = busy;
				gp->util_is_freq = 0;
			}
		}
	}
}

/* the engines a card's driver counts in fdinfo: 1 decoding and encoding, 2 Intel's video and video enhancement */
int engines_kind(const char *driver)
{
	return !strcmp(driver, "amdgpu") ? 1 : !strcmp(driver, "i915") || !strcmp(driver, "xe") ? 2 : 0;
}
