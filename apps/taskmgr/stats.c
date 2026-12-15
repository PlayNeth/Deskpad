/* What the Performance tab shows, sampled: the processors (/proc/stat, cpufreq), memory (/proc/meminfo), the
 * disks (/proc/diskstats), the network adapters (/sys/class/net; Wi-Fi's network from NetworkManager) and the
 * graphics cards (amdgpu's and Intel's files in /sys/class/drm; NVIDIA's through NVML, when its driver is in). */
#define _GNU_SOURCE
#include "taskmgr.h"
#include "bus.h"

#include <dirent.h>
#include <dlfcn.h>
#include <emmintrin.h>
#include <ifaddrs.h>
#include <limits.h>
#include <net/if.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

Stats st;

/* ---------- small helpers ---------- */

void hist_push(Hist *h, float v)
{
	h->v[h->head] = v;
	h->head = (h->head + 1) % HIST;
	if (h->n < HIST)
		h->n++;
}

float hist_at(const Hist *h, int i)
{
	return h->v[(h->head - h->n + i + HIST) % HIST];
}

float hist_last(const Hist *h)
{
	return h->n ? h->v[(h->head + HIST - 1) % HIST] : 0;
}

/* (the kept samples are v[0..n) whether or not the ring has wrapped: it fills from 0) */
float hist_max(const Hist *h)
{
	int i = 0, n = h->n;
	__m128 m = _mm_setzero_ps();
	for (; i + 4 <= n; i += 4)
		m = _mm_max_ps(m, _mm_loadu_ps(h->v + i));
	m = _mm_max_ps(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(1, 0, 3, 2)));
	m = _mm_max_ps(m, _mm_shuffle_ps(m, m, _MM_SHUFFLE(2, 3, 0, 1)));
	float r = _mm_cvtss_f32(m);
	for (; i < n; i++)
		if (h->v[i] > r)
			r = h->v[i];
	return r;
}

double now_sec(void)
{
	struct timespec ts;
	clock_gettime(CLOCK_MONOTONIC, &ts);
	return (double)ts.tv_sec + ts.tv_nsec / 1e9;
}

const char *sys_path(char *out, size_t n, const char *fmt, ...)
{
	static const char *root;
	if (!root) {
		root = getenv("DESKPAD_SYSFS");
		if (!root)
			root = "";
	}
	char rel[PATH_MAX];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(rel, sizeof rel, fmt, ap);
	va_end(ap);
	snprintf(out, n, "%s%s", root, rel);
	return out;
}

int read_text(const char *path, char *out, size_t n)
{
	FILE *f = fopen(path, "r");
	if (!f)
		return -1;
	if (!fgets(out, (int)n, f)) {
		fclose(f);
		return -1;
	}
	fclose(f);
	size_t l = strlen(out);
	while (l && (out[l - 1] == '\n' || out[l - 1] == ' ' || out[l - 1] == '\t'))
		out[--l] = 0;
	return 0;
}

long long read_ll(const char *path, long long fallback)
{
	char t[64];
	if (read_text(path, t, sizeof t))
		return fallback;
	char *end;
	long long v = strtoll(t, &end, 10);
	return end == t ? fallback : v;
}

static void link_base(const char *path, char *out, size_t n)
{
	char t[PATH_MAX];
	ssize_t l = readlink(path, t, sizeof t - 1);
	if (l <= 0) {
		*out = 0;
		return;
	}
	t[l] = 0;
	const char *b = strrchr(t, '/');
	b = b ? b + 1 : t;
	size_t bl = strlen(b);
	if (bl >= n)
		bl = n - 1;
	memcpy(out, b, bl);
	out[bl] = 0;
}

/* ---------- the processors ---------- */

static void cpu_static(void)
{
	Cpu *c = &st.cpu;
	char p[PATH_MAX], line[512];
	FILE *f = fopen("/proc/cpuinfo", "r");
	if (f) {
		while (fgets(line, sizeof line, f)) {
			char *colon = strchr(line, ':');
			if (!colon || *c->model)
				continue;
			if (!strncmp(line, "model name", 10) || !strncmp(line, "Model\t", 6) || !strncmp(line, "cpu model", 9)) {
				char *v = colon + 1;
				while (*v == ' ')
					v++;
				v[strcspn(v, "\n")] = 0;
				snprintf(c->model, sizeof c->model, "%s", v);
			}
		}
		fclose(f);
	}
	/* the cores and sockets: each processor's place, from the topology */
	int core_ids[MAX_CPU], pkg_ids[MAX_CPU], ncores = 0, npkg = 0;
	for (int i = 0; i < MAX_CPU; i++) {
		long long pk = read_ll(sys_path(p, sizeof p, "/sys/devices/system/cpu/cpu%d/topology/physical_package_id", i), -2);
		long long co = read_ll(sys_path(p, sizeof p, "/sys/devices/system/cpu/cpu%d/topology/core_id", i), -2);
		if (pk == -2 || co == -2)
			continue;
		int key = (int)(pk * 4096 + co), k;
		for (k = 0; k < ncores && core_ids[k] != key; k++)
			;
		if (k == ncores)
			core_ids[ncores++] = key;
		for (k = 0; k < npkg && pkg_ids[k] != (int)pk; k++)
			;
		if (k == npkg)
			pkg_ids[npkg++] = (int)pk;
	}
	c->cores = ncores;
	c->sockets = npkg;
	long long mx = read_ll(sys_path(p, sizeof p, "/sys/devices/system/cpu/cpu0/cpufreq/cpuinfo_max_freq"), 0);
	c->max_mhz = mx > 0 ? mx / 1000.0 : 0;
}

static void cpu_sample(void)
{
	Cpu *c = &st.cpu;
	FILE *f = fopen("/proc/stat", "r");
	if (!f)
		return;
	char line[512];
	int n = 0;
	while (fgets(line, sizeof line, f)) {
		if (strncmp(line, "cpu", 3))
			break;
		int idx = 0;   /* (0: all of them; i + 1: cpu i) */
		char *p = line + 3;
		if (*p != ' ') {
			idx = atoi(p) + 1;
			if (idx > MAX_CPU)
				continue;
		}
		p += strcspn(p, " ");
		unsigned long long v[8] = {0};
		sscanf(p, "%llu %llu %llu %llu %llu %llu %llu %llu", &v[0], &v[1], &v[2], &v[3], &v[4], &v[5], &v[6], &v[7]);
		uint64_t idle = v[3] + v[4], busy = v[0] + v[1] + v[2] + v[5] + v[6] + v[7], all = idle + busy;
		uint64_t da = all - c->prev_all[idx], db = busy - c->prev_busy[idx];
		double pct = c->prev_all[idx] && da ? 100.0 * (double)db / (double)da : 0;
		if (pct > 100)
			pct = 100;
		c->prev_all[idx] = all;
		c->prev_busy[idx] = busy;
		if (!idx)
			c->total = pct;
		else {
			c->core[idx - 1] = pct;
			if (idx > n)
				n = idx;
		}
	}
	fclose(f);
	c->n = n;
	hist_push(&c->total_h, (float)c->total);
	for (int i = 0; i < n; i++)
		hist_push(&c->core_h[i], (float)c->core[i]);
	/* how fast: the processors' average */
	char p[PATH_MAX];
	double sum = 0;
	int k = 0;
	for (int i = 0; i < n; i++) {
		long long khz = read_ll(sys_path(p, sizeof p, "/sys/devices/system/cpu/cpu%d/cpufreq/scaling_cur_freq", i), -1);
		if (khz > 0)
			sum += khz / 1000.0, k++;
	}
	if (!k && (f = fopen("/proc/cpuinfo", "r"))) {   /* (no cpufreq: what the kernel last measured) */
		while (fgets(line, sizeof line, f))
			if (!strncmp(line, "cpu MHz", 7) && strchr(line, ':'))
				sum += atof(strchr(line, ':') + 1), k++;
		fclose(f);
	}
	c->mhz = k ? sum / k : 0;
	f = fopen("/proc/loadavg", "r");
	if (f) {
		double a, b, d;
		int run, total;
		if (fscanf(f, "%lf %lf %lf %d/%d", &a, &b, &d, &run, &total) == 5)
			c->threads = total;
		fclose(f);
	}
	f = fopen("/proc/uptime", "r");
	if (f) {
		if (fscanf(f, "%lf", &c->uptime) != 1)
			c->uptime = 0;
		fclose(f);
	}
	c->temp_mc = sensors_cpu_temp();
}

/* ---------- memory ---------- */

/* the modules' speed and kind, once: what udev read from the firmware's tables (systemd's dmi_memory_id; the
   tables themselves are root's to read). The speed they're run at when it's told, else the one they're made for;
   the slowest, when they differ: they all run at that */
static void mem_static(void)
{
	Mem *m = &st.mem;
	const char *dir = getenv("DESKPAD_UDEV_DATA");
	char p[PATH_MAX], line[256];
	snprintf(p, sizeof p, "%s/+dmi:id", dir && *dir ? dir : "/run/udev/data");
	FILE *f = fopen(p, "r");
	if (!f)
		return;
	enum { MAXDEV = 64 };
	int rated[MAXDEV] = {0}, run[MAXDEV] = {0};
	while (fgets(line, sizeof line, f)) {
		unsigned i;
		int at = 0, v = 0;
		if (sscanf(line, "E:MEMORY_DEVICE_%u_%n", &i, &at) < 1 || !at || i >= MAXDEV)
			continue;
		const char *k = line + at;
		if (sscanf(k, "CONFIGURED_SPEED_MTS=%d", &v) == 1)
			run[i] = v;
		else if (sscanf(k, "SPEED_MTS=%d", &v) == 1)
			rated[i] = v;
		else if (!strncmp(k, "TYPE=", 5) && !*m->type && strncmp(k + 5, "Unknown", 7) && strncmp(k + 5, "Other", 5))
			snprintf(m->type, sizeof m->type, "%.*s", (int)strcspn(k + 5, "\n"), k + 5);
	}
	fclose(f);
	for (int i = 0; i < MAXDEV; i++) {
		int v = run[i] > 0 ? run[i] : rated[i];
		if (v > 0 && (!m->speed_mts || v < m->speed_mts))
			m->speed_mts = v;
	}
}

static void mem_sample(void)
{
	Mem *m = &st.mem;
	FILE *f = fopen("/proc/meminfo", "r");
	if (!f)
		return;
	char line[256], key[64];
	unsigned long long kb;
	int have_avail = 0;
	m->slab = 0;
	while (fgets(line, sizeof line, f)) {
		if (sscanf(line, "%63[^:]: %llu", key, &kb) != 2)
			continue;
		uint64_t b = (uint64_t)kb * 1024;
		if (!strcmp(key, "MemTotal")) m->total = b;
		else if (!strcmp(key, "MemFree")) m->free = b;
		else if (!strcmp(key, "MemAvailable")) m->avail = b, have_avail = 1;
		else if (!strcmp(key, "Buffers")) m->buffers = b;
		else if (!strcmp(key, "Cached")) m->cached = b;
		else if (!strcmp(key, "Dirty")) m->dirty = b;
		else if (!strcmp(key, "Shmem")) m->shmem = b;
		else if (!strcmp(key, "SReclaimable")) m->slab = b;
		else if (!strcmp(key, "SwapTotal")) m->swap_total = b;
		else if (!strcmp(key, "SwapFree")) m->swap_free = b;
		else if (!strcmp(key, "Committed_AS")) m->commit = b;
		else if (!strcmp(key, "CommitLimit")) m->commit_limit = b;
	}
	fclose(f);
	if (!have_avail)   /* (kernels before 3.14) */
		m->avail = m->free + m->buffers + m->cached;
	if (m->avail > m->total)
		m->avail = m->total;
	hist_push(&m->used_h, m->total ? (float)(100.0 * (double)(m->total - m->avail) / (double)m->total) : 0);
}

/* ---------- disks ---------- */

static int disk_wanted(const char *name)
{
	static const char *const skip[] = {"loop", "ram", "zram", "fd", "dm-", "sr", "nbd", "md"};
	for (size_t i = 0; i < sizeof skip / sizeof *skip; i++)
		if (!strncmp(name, skip[i], strlen(skip[i])))
			return 0;
	return 1;
}

static Disk *disk_get(const char *name)
{
	for (int i = 0; i < st.ndisk; i++)
		if (!strcmp(st.disk[i].name, name))
			return &st.disk[i];
	if (st.ndisk == MAX_DISK)
		return NULL;
	Disk *d = &st.disk[st.ndisk++];
	memset(d, 0, sizeof *d);
	snprintf(d->name, sizeof d->name, "%.31s", name);
	char p[PATH_MAX], t[128];
	d->size = (uint64_t)read_ll(sys_path(p, sizeof p, "/sys/block/%s/size", name), 0) * 512;
	d->rotational = read_ll(sys_path(p, sizeof p, "/sys/block/%s/queue/rotational", name), 0) == 1;
	d->removable = read_ll(sys_path(p, sizeof p, "/sys/block/%s/removable", name), 0) == 1;
	d->nvme = !strncmp(name, "nvme", 4);
	char vendor[64] = "";
	if (read_text(sys_path(p, sizeof p, "/sys/block/%s/device/vendor", name), vendor, sizeof vendor) == 0 &&
	    (!strncmp(vendor, "ATA", 3) || !strncmp(vendor, "0x", 2)))
		*vendor = 0;   /* (SATA disks all say "ATA": no maker) */
	if (read_text(sys_path(p, sizeof p, "/sys/block/%s/device/model", name), t, sizeof t) == 0 ||
	    read_text(sys_path(p, sizeof p, "/sys/block/%s/device/name", name), t, sizeof t) == 0)
		snprintf(d->model, sizeof d->model, "%.40s%s%.80s", vendor, *vendor ? " " : "", t);
	return d;
}

/* which folders each disk's partitions are mounted on ("/, /home") */
static void disk_mounts(void)
{
	for (int i = 0; i < st.ndisk; i++)
		st.disk[i].mounts[0] = 0;
	FILE *f = fopen("/proc/mounts", "r");
	if (!f)
		return;
	char dev[256], dir[256], p[PATH_MAX], t[PATH_MAX];
	while (fscanf(f, "%255s %255s %*[^\n]\n", dev, dir) == 2) {
		if (strncmp(dev, "/dev/", 5))
			continue;
		const char *part = dev + 5;
		char parent[64];
		snprintf(parent, sizeof parent, "%.63s", part);
		/* a partition: its disk is the folder above it in /sys/class/block */
		ssize_t l = readlink(sys_path(p, sizeof p, "/sys/class/block/%s", part), t, sizeof t - 1);
		if (l > 0) {
			t[l] = 0;
			char *s = strrchr(t, '/');
			if (s && access(sys_path(p, sizeof p, "/sys/class/block/%s/partition", part), F_OK) == 0) {
				*s = 0;
				char *b = strrchr(t, '/');
				snprintf(parent, sizeof parent, "%.63s", b ? b + 1 : t);
			}
		}
		for (int i = 0; i < st.ndisk; i++) {
			Disk *d = &st.disk[i];
			if (strcmp(d->name, parent))
				continue;
			size_t used = strlen(d->mounts);
			if (used + strlen(dir) + 3 < sizeof d->mounts)
				snprintf(d->mounts + used, sizeof d->mounts - used, "%s%s", used ? ", " : "", dir);
		}
	}
	fclose(f);
}

static void disk_sample(double dt)
{
	FILE *f = fopen("/proc/diskstats", "r");
	if (!f)
		return;
	for (int i = 0; i < st.ndisk; i++)
		st.disk[i].seen = 0;
	char line[512], name[64], p[PATH_MAX];
	while (fgets(line, sizeof line, f)) {
		unsigned long long v[11] = {0};
		if (sscanf(line, "%*u %*u %63s %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu %llu", name, &v[0], &v[1], &v[2],
		           &v[3], &v[4], &v[5], &v[6], &v[7], &v[8], &v[9], &v[10]) < 11)
			continue;
		if (!disk_wanted(name) || access(sys_path(p, sizeof p, "/sys/block/%s", name), F_OK))
			continue;
		Disk *d = disk_get(name);
		if (!d || !d->size)
			continue;
		d->seen = 1;
		uint64_t rd = v[2], wr = v[6], io = v[9], rw = v[3] + v[7], ios = v[0] + v[4];
		if (d->have_prev && dt > 0) {
			uint64_t drd = rd >= d->rd_sec ? rd - d->rd_sec : 0;
			uint64_t dwr = wr >= d->wr_sec ? wr - d->wr_sec : 0;
			uint64_t dio_ms = io >= d->io_ms ? io - d->io_ms : 0;
			uint64_t drw = rw >= d->rw_ms ? rw - d->rw_ms : 0;
			uint64_t dio = ios >= d->ios ? ios - d->ios : 0;
			d->rbps = (double)drd * 512 / dt;
			d->wbps = (double)dwr * 512 / dt;
			d->active = (double)dio_ms / (dt * 10);
			if (d->active > 100)
				d->active = 100;
			d->resp_ms = dio ? (double)drw / (double)dio : 0;
		}
		d->rd_sec = rd, d->wr_sec = wr, d->io_ms = io, d->rw_ms = rw, d->ios = ios, d->have_prev = 1;
		hist_push(&d->act_h, (float)d->active);
		hist_push(&d->rd_h, (float)d->rbps);
		hist_push(&d->wr_h, (float)d->wbps);
	}
	fclose(f);
	for (int i = 0; i < st.ndisk; i++)   /* (one taken out: gone from the list) */
		if (!st.disk[i].seen) {
			memmove(&st.disk[i], &st.disk[i + 1], (size_t)(st.ndisk - i - 1) * sizeof *st.disk);
			st.ndisk--, i--;
		}
}

/* ---------- network adapters ---------- */

static NetIf *net_get(const char *name)
{
	for (int i = 0; i < st.nnet; i++)
		if (!strcmp(st.net[i].name, name))
			return &st.net[i];
	if (st.nnet == MAX_NET)
		return NULL;
	NetIf *n = &st.net[st.nnet++];
	memset(n, 0, sizeof *n);
	snprintf(n->name, sizeof n->name, "%s", name);
	n->signal = n->freq_mhz = n->bitrate_kbps = n->nm_signal = -1;
	return n;
}

/* Ethernet, then Wi-Fi, then VPNs, as Windows lists them; by name within each */
static int net_order(const void *a, const void *b)
{
	const NetIf *x = a, *y = b;
	int kx = x->vpn * 2 + x->wireless, ky = y->vpn * 2 + y->wireless;
	return kx != ky ? kx - ky : strcmp(x->name, y->name);
}

/* Wi-Fi: the network it's on, from NetworkManager (every few seconds: it changes seldom) */
static void wifi_nm(NetIf *n)
{
	sd_bus *bus = bus_system();
	n->ssid[0] = 0;
	n->freq_mhz = n->bitrate_kbps = n->nm_signal = -1;
	if (!bus)
		return;
	sd_bus_error err = SD_BUS_ERROR_NULL;
	sd_bus_message *r = NULL;
	const char *dev = NULL, *ap = NULL;
	char devp[256] = "", app[256] = "";
	if (sd_bus_call_method(bus, "org.freedesktop.NetworkManager", "/org/freedesktop/NetworkManager",
	                       "org.freedesktop.NetworkManager", "GetDeviceByIpIface", &err, &r, "s", n->name) < 0 ||
	    sd_bus_message_read(r, "o", &dev) < 0) {
		sd_bus_error_free(&err);
		sd_bus_message_unref(r);
		return;
	}
	snprintf(devp, sizeof devp, "%s", dev);
	r = sd_bus_message_unref(r);
	const char *wl = "org.freedesktop.NetworkManager.Device.Wireless", *api = "org.freedesktop.NetworkManager.AccessPoint";
	uint32_t u = 0;
	if (sd_bus_get_property_trivial(bus, "org.freedesktop.NetworkManager", devp, wl, "Bitrate", &err, 'u', &u) >= 0)
		n->bitrate_kbps = (int)u;
	sd_bus_error_free(&err);
	if (sd_bus_get_property(bus, "org.freedesktop.NetworkManager", devp, wl, "ActiveAccessPoint", &err, &r, "o") < 0 ||
	    sd_bus_message_read(r, "o", &ap) < 0 || !ap || !strcmp(ap, "/")) {
		sd_bus_error_free(&err);
		sd_bus_message_unref(r);
		return;
	}
	snprintf(app, sizeof app, "%s", ap);
	r = sd_bus_message_unref(r);
	const void *ssid;
	size_t len;
	if (sd_bus_get_property(bus, "org.freedesktop.NetworkManager", app, api, "Ssid", &err, &r, "ay") >= 0 &&
	    sd_bus_message_read_array(r, 'y', &ssid, &len) >= 0)
		snprintf(n->ssid, sizeof n->ssid, "%.*s", (int)(len < 32 ? len : 32), (const char *)ssid);
	sd_bus_error_free(&err);
	r = sd_bus_message_unref(r);
	if (sd_bus_get_property_trivial(bus, "org.freedesktop.NetworkManager", app, api, "Frequency", &err, 'u', &u) >= 0)
		n->freq_mhz = (int)u;
	sd_bus_error_free(&err);
	uint8_t s = 0;
	if (sd_bus_get_property_trivial(bus, "org.freedesktop.NetworkManager", app, api, "Strength", &err, 'y', &s) >= 0)
		n->nm_signal = s;
	sd_bus_error_free(&err);
}

static void net_addresses(void)
{
	for (int i = 0; i < st.nnet; i++)
		st.net[i].ipv4[0] = st.net[i].ipv6[0] = 0;
	struct ifaddrs *ifa, *a;
	if (getifaddrs(&ifa))
		return;
	for (a = ifa; a; a = a->ifa_next) {
		if (!a->ifa_addr)
			continue;
		NetIf *n = NULL;
		for (int i = 0; i < st.nnet; i++)
			if (!strcmp(st.net[i].name, a->ifa_name))
				n = &st.net[i];
		if (!n)
			continue;
		char t[INET6_ADDRSTRLEN];
		if (a->ifa_addr->sa_family == AF_INET && !*n->ipv4 &&
		    inet_ntop(AF_INET, &((struct sockaddr_in *)a->ifa_addr)->sin_addr, t, sizeof t))
			snprintf(n->ipv4, sizeof n->ipv4, "%s", t);
		else if (a->ifa_addr->sa_family == AF_INET6 &&
		         inet_ntop(AF_INET6, &((struct sockaddr_in6 *)a->ifa_addr)->sin6_addr, t, sizeof t)) {
			/* (a global address first: the link-local one only when there's nothing else) */
			int local = !strncmp(t, "fe80", 4);
			if (!*n->ipv6 || (!local && !strncmp(n->ipv6, "fe80", 4)))
				snprintf(n->ipv6, sizeof n->ipv6, "%s", t);
		}
	}
	freeifaddrs(ifa);
}

static void net_sample(double dt, int slow)
{
	char p[PATH_MAX], t[256];
	for (int i = 0; i < st.nnet; i++)
		st.net[i].seen = 0;
	DIR *dir = opendir(sys_path(p, sizeof p, "/sys/class/net"));
	if (dir) {
		struct dirent *de;
		while ((de = readdir(dir))) {
			const char *nm = de->d_name;
			if (*nm == '.' || !strcmp(nm, "lo") || strlen(nm) >= 32)
				continue;
			/* the adapters (a device behind them) and VPNs (tun, WireGuard, PPP); not bridges and the like */
			int phys = access(sys_path(p, sizeof p, "/sys/class/net/%s/device", nm), F_OK) == 0;
			int tun = access(sys_path(p, sizeof p, "/sys/class/net/%s/tun_flags", nm), F_OK) == 0;
			int wg = 0;
			FILE *u = fopen(sys_path(p, sizeof p, "/sys/class/net/%s/uevent", nm), "r");
			if (u) {
				while (fgets(t, sizeof t, u))
					if (!strncmp(t, "DEVTYPE=wireguard", 17))
						wg = 1;
				fclose(u);
			}
			int vpn = tun || wg || !strncmp(nm, "ppp", 3);
			if (!phys && !vpn)
				continue;
			NetIf *n = net_get(nm);
			if (!n)
				continue;
			n->seen = 1;
			n->vpn = vpn && !phys;
			n->wireless = access(sys_path(p, sizeof p, "/sys/class/net/%s/wireless", nm), F_OK) == 0 ||
			              access(sys_path(p, sizeof p, "/sys/class/net/%s/phy80211", nm), F_OK) == 0;
			char op[32] = "";
			read_text(sys_path(p, sizeof p, "/sys/class/net/%s/operstate", nm), op, sizeof op);
			n->up = !strcmp(op, "up") || (n->vpn && !strcmp(op, "unknown"));
			long long sp = read_ll(sys_path(p, sizeof p, "/sys/class/net/%s/speed", nm), -1);
			n->speed_mbps = n->up && sp > 0 && sp < 10000000 ? (int)sp : 0;
			long long rx = read_ll(sys_path(p, sizeof p, "/sys/class/net/%s/statistics/rx_bytes", nm), -1);
			long long tx = read_ll(sys_path(p, sizeof p, "/sys/class/net/%s/statistics/tx_bytes", nm), -1);
			if (rx >= 0 && tx >= 0) {   /* (not read: the last counts kept, so the next rate isn't a leap) */
				if (n->have_prev && dt > 0) {   /* (counts that went back: the adapter was reset) */
					n->rxbps = (uint64_t)rx >= n->rx ? (double)((uint64_t)rx - n->rx) * 8 / dt : 0;
					n->txbps = (uint64_t)tx >= n->tx ? (double)((uint64_t)tx - n->tx) * 8 / dt : 0;
				}
				n->rx = (uint64_t)rx, n->tx = (uint64_t)tx, n->have_prev = 1;
			}
			hist_push(&n->rx_h, (float)n->rxbps);
			hist_push(&n->tx_h, (float)n->txbps);
			if (!*n->mac)
				read_text(sys_path(p, sizeof p, "/sys/class/net/%s/address", nm), n->mac, sizeof n->mac);
			if (!*n->driver)
				link_base(sys_path(p, sizeof p, "/sys/class/net/%s/device/driver", nm), n->driver, sizeof n->driver);
		}
		closedir(dir);
	}
	for (int i = 0; i < st.nnet; i++)
		if (!st.net[i].seen) {
			memmove(&st.net[i], &st.net[i + 1], (size_t)(st.nnet - i - 1) * sizeof *st.net);
			st.nnet--, i--;
		}
	qsort(st.net, (size_t)st.nnet, sizeof *st.net, net_order);
	/* Wi-Fi's signal: /proc/net/wireless ("wlan0: 0000   54.  -56. ...": the link's quality, of 70) */
	for (int i = 0; i < st.nnet; i++)
		if (st.net[i].wireless)
			st.net[i].signal = -1;
	FILE *f = fopen(sys_path(p, sizeof p, "/proc/net/wireless"), "r");
	if (f) {
		while (fgets(t, sizeof t, f)) {
			char nm[64];
			float q;
			if (sscanf(t, " %63[^:]: %*x %f", nm, &q) != 2)
				continue;
			for (int i = 0; i < st.nnet; i++)
				if (!strcmp(st.net[i].name, nm) && st.net[i].up)
					st.net[i].signal = q >= 70 ? 100 : q <= 0 ? 0 : (int)(q * 100 / 70);
		}
		fclose(f);
	}
	if (slow) {
		net_addresses();
		for (int i = 0; i < st.nnet; i++)
			if (st.net[i].wireless) {
				if (st.net[i].up)
					wifi_nm(&st.net[i]);
				else
					st.net[i].ssid[0] = 0, st.net[i].nm_signal = -1;
			}
	}
	for (int i = 0; i < st.nnet; i++)
		if (st.net[i].wireless && st.net[i].signal < 0 && st.net[i].up)
			st.net[i].signal = st.net[i].nm_signal;
}

/* ---------- graphics cards ---------- */

/* the card's name from pci.ids: "AMD Radeon RX 6800 XT" out of "Navi 21 [Radeon RX 6800/6800 XT / 6900 XT]" */
static void pci_name(unsigned vendor, unsigned device, char *out, size_t n)
{
	static const char *const files[] = {"/usr/share/hwdata/pci.ids", "/usr/share/misc/pci.ids", "/usr/share/pci.ids"};
	const char *maker = vendor == 0x1002 ? "AMD" : vendor == 0x8086 ? "Intel" : vendor == 0x10de ? "NVIDIA" : "";
	snprintf(out, n, "%s%sGPU (%04x:%04x)", maker, *maker ? " " : "", vendor, device);
	for (size_t k = 0; k < sizeof files / sizeof *files; k++) {
		FILE *f = fopen(files[k], "r");
		if (!f)
			continue;
		char line[512], want_v[8], want_d[8];
		snprintf(want_v, sizeof want_v, "%04x", vendor & 0xffff);
		snprintf(want_d, sizeof want_d, "\t%04x", device & 0xffff);
		int in = 0;
		while (fgets(line, sizeof line, f)) {
			if (line[0] != '\t' && line[0] != '#') {
				if (in)
					break;
				in = !strncmp(line, want_v, 4) && line[4] == ' ';
				continue;
			}
			if (!in || strncmp(line, want_d, 5) || line[5] != ' ')
				continue;
			char *nm = line + 6;
			while (*nm == ' ')
				nm++;
			nm[strcspn(nm, "\n")] = 0;
			char *lb = strchr(nm, '['), *rb = lb ? strchr(lb, ']') : NULL;
			if (lb && rb && rb > lb + 1)
				snprintf(out, n, "%s%s%.*s", maker, *maker ? " " : "", (int)(rb - lb - 1), lb + 1);
			else
				snprintf(out, n, "%s%s%.120s", maker, *maker ? " " : "", nm);
			break;
		}
		fclose(f);
		return;
	}
}

/* NVML (libnvidia-ml, the NVIDIA driver's): opened at run time, so nothing needs it to build or run */
typedef struct { unsigned gpu, memory; } NvUtil;
typedef struct { unsigned long long total, free, used; } NvMem;
static struct {
	void *lib;
	int (*init)(void), (*count)(unsigned *), (*handle)(unsigned, void **), (*name)(void *, char *, unsigned);
	int (*util)(void *, NvUtil *), (*mem)(void *, NvMem *), (*temp)(void *, int, unsigned *);
	int (*power)(void *, unsigned *), (*clock)(void *, int, unsigned *), (*maxclock)(void *, int, unsigned *);
	int (*fan)(void *, unsigned *), (*driver)(char *, unsigned);
	int (*dec)(void *, unsigned *, unsigned *), (*enc)(void *, unsigned *, unsigned *);
} nv;

static void nvml_open(void)
{
	nv.lib = dlopen("libnvidia-ml.so.1", RTLD_LAZY | RTLD_LOCAL);
	if (!nv.lib)
		return;
#define NV(f, s) *(void **)&nv.f = dlsym(nv.lib, s)
	NV(init, "nvmlInit_v2");
	NV(count, "nvmlDeviceGetCount_v2");
	NV(handle, "nvmlDeviceGetHandleByIndex_v2");
	NV(name, "nvmlDeviceGetName");
	NV(util, "nvmlDeviceGetUtilizationRates");
	NV(mem, "nvmlDeviceGetMemoryInfo");
	NV(temp, "nvmlDeviceGetTemperature");
	NV(power, "nvmlDeviceGetPowerUsage");
	NV(clock, "nvmlDeviceGetClockInfo");
	NV(maxclock, "nvmlDeviceGetMaxClockInfo");
	NV(fan, "nvmlDeviceGetFanSpeed");
	NV(driver, "nvmlSystemGetDriverVersion");
	NV(dec, "nvmlDeviceGetDecoderUtilization");
	NV(enc, "nvmlDeviceGetEncoderUtilization");
#undef NV
	if (!nv.init || !nv.count || !nv.handle || nv.init() != 0) {
		dlclose(nv.lib);
		memset(&nv, 0, sizeof nv);
	}
}

static void gpu_find(void)
{
	char p[PATH_MAX], t[64];
	nvml_open();
	unsigned nn = 0;
	if (nv.lib && nv.count(&nn) == 0)
		for (unsigned i = 0; i < nn && st.ngpu < MAX_GPU; i++) {
			void *h;
			if (nv.handle(i, &h) != 0)
				continue;
			Gpu *g = &st.gpu[st.ngpu++];
			memset(g, 0, sizeof *g);
			g->vendor = GPU_NVIDIA;
			g->nvml = h;
			snprintf(g->driver, sizeof g->driver, "nvidia");
			g->video = nv.dec && nv.enc ? 1 : 0;
			if (!nv.name || nv.name(h, g->name, sizeof g->name) != 0)
				snprintf(g->name, sizeof g->name, "NVIDIA GPU %u", i);
		}
	DIR *dir = opendir(sys_path(p, sizeof p, "/sys/class/drm"));
	if (!dir)
		return;
	struct dirent *de;
	char names[MAX_GPU][16];
	int nc = 0;
	while ((de = readdir(dir)) && nc < MAX_GPU) {   /* ("card0", not its outputs: "card0-HDMI-A-1") */
		const char *s = de->d_name;
		if (strncmp(s, "card", 4) || !s[4] || strspn(s + 4, "0123456789") != strlen(s + 4))
			continue;
		snprintf(names[nc++], sizeof names[0], "%.15s", s);
	}
	closedir(dir);
	qsort(names, (size_t)nc, sizeof names[0], (int (*)(const void *, const void *))strcmp);
	for (int k = 0; k < nc && st.ngpu < MAX_GPU; k++) {
		const char *s = names[k];
		unsigned v = (unsigned)strtoul(read_text(sys_path(p, sizeof p, "/sys/class/drm/%s/device/vendor", s), t, sizeof t) ? "0"
		                                                                                                                : t, NULL, 16);
		unsigned d = (unsigned)strtoul(read_text(sys_path(p, sizeof p, "/sys/class/drm/%s/device/device", s), t, sizeof t) ? "0"
		                                                                                                                : t, NULL, 16);
		if (!v || (v == 0x10de && nv.lib))   /* (NVIDIA's: NVML has them, with more to say) */
			continue;
		Gpu *g = &st.gpu[st.ngpu++];
		memset(g, 0, sizeof *g);
		snprintf(g->card, sizeof g->card, "%.15s", s);
		g->vendor = v == 0x1002 ? GPU_AMD : v == 0x8086 ? GPU_INTEL : v == 0x10de ? GPU_NVIDIA : GPU_OTHER;
		link_base(sys_path(p, sizeof p, "/sys/class/drm/%s/device/driver", s), g->driver, sizeof g->driver);
		link_base(sys_path(p, sizeof p, "/sys/class/drm/%s/device", s), g->pci, sizeof g->pci);
		if (!strcmp(g->driver, "simple-framebuffer") || !strcmp(g->driver, "simpledrm") || !*g->driver) {
			st.ngpu--;   /* (the firmware's framebuffer: not a card) */
			continue;
		}
		pci_name(v, d, g->name, sizeof g->name);
		g->video = engines_kind(g->driver);
	}
}

/* the first hwmon folder of a card's device */
static int gpu_hwmon(const Gpu *g, char *out, size_t n)
{
	char p[PATH_MAX];
	DIR *dir = opendir(sys_path(p, sizeof p, "/sys/class/drm/%s/device/hwmon", g->card));
	if (!dir)
		return -1;
	struct dirent *de;
	int found = -1;
	while ((de = readdir(dir)))
		if (!strncmp(de->d_name, "hwmon", 5)) {
			snprintf(out, n, "%.3000s/%.255s", p, de->d_name);
			found = 0;
			break;
		}
	closedir(dir);
	return found;
}

static void gpu_sample(double dt)
{
	char p[PATH_MAX], hw[PATH_MAX - 64], t[256];
	for (int i = 0; i < st.ngpu; i++) {
		Gpu *g = &st.gpu[i];
		g->util = -1;
		g->temp_mc = INT32_MIN;
		g->power_w = -1;
		g->fan_pct = -1;
		/* (the clock last read, held through a few samples that have none: a card that gates its clock when
		   it's idle reads nothing for a moment, and the row would come and go) */
		static int clock_was[32], clock_age[32];
		int held = i < 32 && clock_age[i] < 5 ? clock_was[i] : 0;
		g->freq_mhz = 0;
		g->vdec = g->venc = -1;
		if (g->nvml) {
			NvUtil u;
			NvMem m;
			unsigned v;
			if (nv.util && nv.util(g->nvml, &u) == 0)
				g->util = u.gpu;
			if (nv.mem && nv.mem(g->nvml, &m) == 0)
				g->vram_used = m.used, g->vram_total = m.total;
			if (nv.temp && nv.temp(g->nvml, 0, &v) == 0)
				g->temp_mc = (int)v * 1000;
			if (nv.power && nv.power(g->nvml, &v) == 0)
				g->power_w = v / 1000.0;
			if (nv.clock && nv.clock(g->nvml, 0, &v) == 0)
				g->freq_mhz = (int)v;
			if (nv.maxclock && !g->freq_max_mhz && nv.maxclock(g->nvml, 0, &v) == 0)
				g->freq_max_mhz = (int)v;
			if (nv.fan && nv.fan(g->nvml, &v) == 0)
				g->fan_pct = (int)v;
			unsigned period;
			if (nv.dec && nv.dec(g->nvml, &v, &period) == 0)
				g->vdec = v;
			if (nv.enc && nv.enc(g->nvml, &v, &period) == 0)
				g->venc = v;
		} else {
			const char *c = g->card;
			long long b = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/device/gpu_busy_percent", c), -1);
			if (b >= 0)
				g->util = (double)b;
			long long vu = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/device/mem_info_vram_used", c), -1);
			long long vt = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/device/mem_info_vram_total", c), -1);
			long long gu = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/device/mem_info_gtt_used", c), -1);
			long long gt = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/device/mem_info_gtt_total", c), -1);
			if (vt > 0)
				g->vram_used = (uint64_t)(vu > 0 ? vu : 0), g->vram_total = (uint64_t)vt;
			if (gt > 0)
				g->gtt_used = (uint64_t)(gu > 0 ? gu : 0), g->gtt_total = (uint64_t)gt;
			if (gpu_hwmon(g, hw, sizeof hw) == 0) {
				long long tv = read_ll((snprintf(p, sizeof p, "%s/temp1_input", hw), p), INT32_MIN);
				if (tv != INT32_MIN)
					g->temp_mc = (int)tv;
				long long pw = read_ll((snprintf(p, sizeof p, "%s/power1_average", hw), p), -1);
				if (pw < 0)
					pw = read_ll((snprintf(p, sizeof p, "%s/power1_input", hw), p), -1);
				if (pw >= 0)
					g->power_w = pw / 1e6;
				long long fr = read_ll((snprintf(p, sizeof p, "%s/freq1_input", hw), p), -1);
				if (fr > 0)
					g->freq_mhz = (int)(fr / 1000000);
				long long fan = read_ll((snprintf(p, sizeof p, "%s/fan1_input", hw), p), -1);
				long long fmax = read_ll((snprintf(p, sizeof p, "%s/fan1_max", hw), p), -1);
				if (fan >= 0 && fmax > 0)
					g->fan_pct = (int)(fan * 100 / fmax);
			}
			if (!g->freq_mhz) {   /* amdgpu without hwmon's frequency: the level marked in pp_dpm_sclk */
				/* (only the marked level is taken. The table's highest isn't the card's limit: it's the top power
				   level's nominal clock, which the real clock goes past, and shown as "of 1900" it misled) */
				FILE *f = fopen(sys_path(p, sizeof p, "/sys/class/drm/%s/device/pp_dpm_sclk", c), "r");
				if (f) {
					int lv, mhz;
					while (fgets(t, sizeof t, f))
						if (sscanf(t, "%d: %dMhz", &lv, &mhz) == 2 && strchr(t, '*'))
							g->freq_mhz = mhz;
					fclose(f);
				}
			}
			if (g->vendor == GPU_INTEL) {   /* i915's files on the card, Xe's under its first tile */
				long long a = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/gt_act_freq_mhz", c), -1);
				long long m = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/gt_RP0_freq_mhz", c), -1);
				if (a < 0) {
					a = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/device/tile0/gt0/freq0/act_freq", c), -1);
					m = read_ll(sys_path(p, sizeof p, "/sys/class/drm/%s/device/tile0/gt0/freq0/rp0_freq", c), -1);
				}
				if (a >= 0)
					g->freq_mhz = (int)a;
				if (m > 0)
					g->freq_max_mhz = (int)m;
				if (g->util < 0 && a >= 0 && m > 0) {
					g->util = a * 100.0 / m;
					g->util_is_freq = 1;
				}
			}
		}
		if (i < 32) {
			if (g->freq_mhz > 0)
				clock_was[i] = g->freq_mhz, clock_age[i] = 0;
			else {
				clock_age[i]++;
				g->freq_mhz = held;
			}
		}
	}
	engines_sample(dt);   /* (the video engines', and Intel's 3D: from the clients' fdinfo) */
	for (int i = 0; i < st.ngpu; i++) {
		Gpu *g = &st.gpu[i];
		hist_push(&g->util_h, (float)(g->util < 0 ? 0 : g->util > 100 ? 100 : g->util));
		hist_push(&g->vdec_h, (float)(g->vdec < 0 ? 0 : g->vdec));
		hist_push(&g->venc_h, (float)(g->venc < 0 ? 0 : g->venc));
		hist_push(&g->mem_h, g->vram_total ? (float)(100.0 * (double)g->vram_used / (double)g->vram_total) : 0);
	}
}

/* ---------- all of it ---------- */

void stats_sample(void)
{
	static int started, ticks;
	double t = now_sec(), dt = st.last_t ? t - st.last_t : 0;
	if (!started) {
		started = 1;
		cpu_static();
		mem_static();
		gpu_find();
	}
	st.last_t = t;
	gpu_sample(dt);
	sensors_sample();
	cpu_sample();
	mem_sample();
	int slow = ticks++ % 5 == 0;   /* (what changes seldom: every fifth time) */
	disk_sample(dt);
	if (slow)
		disk_mounts();
	net_sample(dt, slow);
}
