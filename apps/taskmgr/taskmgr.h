/* Task Manager: the programs and processes running, how busy the computer is (processor, memory, disks, network
 * adapters, graphics cards) and its sensors, as Windows' Task Manager shows them. */
#ifndef DESKPAD_TASKMGR_H
#define DESKPAD_TASKMGR_H

#include "i18n.h"
#include "ui.h"

#include <stdint.h>
#include <sys/types.h>

/* ---- the history the graphs draw: the last HIST samples, oldest first ---- */
#define HIST 100

typedef struct {
	float v[HIST];
	int head, n;   /* (a ring: the next one goes at head) */
} Hist;

void hist_push(Hist *h, float v);
float hist_at(const Hist *h, int i);   /* i: 0 the oldest kept .. n - 1 the newest */
float hist_last(const Hist *h);
float hist_max(const Hist *h);         /* (SSE2: four at a time) */

/* ---- what's sampled (stats.c) ---- */
#define MAX_CPU 256
#define MAX_DISK 16
#define MAX_NET 16
#define MAX_GPU 8

typedef struct {
	int n;                        /* logical processors */
	int cores, sockets;
	char model[128];
	double total, core[MAX_CPU];  /* busy, 0..100 */
	double mhz, max_mhz;          /* (0: not known) */
	int temp_mc;                  /* the package's temperature (INT32_MIN: none) */
	Hist total_h, core_h[MAX_CPU];
	uint64_t prev_busy[MAX_CPU + 1], prev_all[MAX_CPU + 1];   /* (the last /proc/stat: [0] all of them) */
	int threads;                  /* (/proc/loadavg's) */
	double uptime;
} Cpu;

typedef struct {
	uint64_t total, avail, free, cached, buffers, dirty, shmem, slab, swap_total, swap_free, commit, commit_limit;
	Hist used_h;   /* % in use */
	int speed_mts;                /* the modules' speed as they're run, MT/s (0: not known) */
	char type[16];                /* "DDR4" ("": not known) */
} Mem;

typedef struct {
	char name[32], model[128], mounts[160];
	uint64_t size;
	int rotational, removable, nvme;
	uint64_t rd_sec, wr_sec, io_ms, rw_ms, ios;   /* (the last /proc/diskstats) */
	double active, rbps, wbps, resp_ms;
	Hist act_h, rd_h, wr_h;
	int seen, have_prev;
} Disk;

typedef struct {
	char name[32], driver[32], mac[24], ipv4[64], ipv6[128];
	int wireless, vpn, up, speed_mbps;
	uint64_t rx, tx;
	double rxbps, txbps;
	Hist rx_h, tx_h;
	char ssid[64];
	int signal, freq_mhz, bitrate_kbps;   /* (Wi-Fi: -1 when not known) */
	int nm_signal;                        /* (NetworkManager's, for when the kernel gives none) */
	int seen, have_prev;
} NetIf;

enum { GPU_OTHER, GPU_AMD, GPU_INTEL, GPU_NVIDIA };

typedef struct {
	char name[128], driver[32], card[16], pci[24];
	int vendor;                     /* GPU_* */
	double util;                    /* 0..100 (-1: not known) */
	uint64_t vram_used, vram_total, gtt_used, gtt_total;
	int temp_mc, freq_mhz, freq_max_mhz, fan_pct;   /* (INT32_MIN / 0 / -1: not known) */
	double power_w;                 /* (< 0: not known) */
	int util_is_freq;               /* (Intel: how fast it runs, of its fastest, stands in for how busy) */
	int video;                      /* its video engines: 0 not known, 1 decode and encode, 2 Intel's video and
	                                   video enhancement */
	double vdec, venc;              /* how busy they are, 0..100 (-1: not known) */
	Hist util_h, mem_h, vdec_h, venc_h;
	void *nvml;                     /* (NVIDIA: NVML's handle) */
	int seen;
} Gpu;

typedef struct {
	Cpu cpu;
	Mem mem;
	Disk disk[MAX_DISK];
	int ndisk;
	NetIf net[MAX_NET];
	int nnet;
	Gpu gpu[MAX_GPU];
	int ngpu;
	double last_t;                  /* (when the last sample was taken: monotonic seconds) */
} Stats;

extern Stats st;
void stats_sample(void);
double now_sec(void);
/* /sys, or another root for trying it out on other hardware ($DESKPAD_SYSFS: a copy of one) */
const char *sys_path(char *out, size_t n, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
int read_text(const char *path, char *out, size_t n);   /* the first line, trimmed; 0 when read */
long long read_ll(const char *path, long long fallback);

/* ---- the graphics cards' engines (engines.c): from the DRM clients' fdinfo ---- */
void engines_sample(double dt);
int engines_kind(const char *driver);

/* ---- each process's network traffic (TCP's: the kernel counts no other) and graphics card share (usage.c) ---- */
void usage_begin(void);                          /* (before the descriptors are read: the connections' counts) */
void usage_socket(pid_t pid, unsigned long ino); /* one of its descriptors is that socket */
void usage_gpu(pid_t pid, double pct);           /* one of its DRM clients was that busy */
void usage_end(void);
int usage_net_known(void);                       /* (sock_diag answered) */
void usage_get(pid_t pid, uint64_t *net, double *gpu);   /* bytes since the last sample; % (-1: not known) */

/* ---- processes (procs.c) ---- */
typedef struct {
	pid_t pid, ppid;
	uid_t uid;
	int threads, nice;
	unsigned long long start;     /* (since boot, in ticks: tells a pid that came back) */
	uint64_t ticks;               /* utime + stime */
	double cpu;                   /* % of all the processors */
	uint64_t mem;                 /* private (anonymous) memory in use, bytes */
	uint64_t io;                  /* read from and written to storage, bytes (the user's own: others' can't be read) */
	double disk_bps, net_bps;     /* bytes a second, since the last sample */
	double gpu;                   /* % of its card's busiest engine (-1: not known) */
	int io_known;
	char name[64], user[32];
	char state;
} Proc;

extern Proc *procs;
extern int nprocs;
void procs_sample(double dt);
const Proc *proc_find(pid_t pid);
void procs_page(Widget *tabs, int page);
void procs_layout(int x, int y, int w, int h);
void procs_refresh(void);
void procs_select(pid_t pid);       /* (Applications' "Go To Process") */
void procs_key_delete(void);
void proc_open_location(pid_t pid); /* its program's folder, in Explorer */
void proc_set_affinity(pid_t pid);  /* Set Affinity: which processors it may run on, asked */

/* ---- the Applications tab (apps.c) ---- */
void apps_page(Widget *tabs, int page);
void apps_layout(int x, int y, int w, int h);
void apps_refresh(void);
int apps_event(XEvent *e);
void apps_key_delete(void);

/* ---- the Performance tab (perf.c) ---- */
void perf_page(Widget *tabs, int page);
void perf_layout(int x, int y, int w, int h);
void perf_refresh(void);
extern int cpu_per_core;            /* CPU's graph: one per logical processor */
extern int tiny_footprint;          /* double-click graph/border: hide menu, tabs, status bar */
void taskmgr_toggle_tiny(void);
int perf_key(KeySym sym);           /* Up and Down through the column: 1 when used */

/* ---- the Sensors tab (sensors.c) ---- */
void sensors_page(Widget *tabs, int page);
void sensors_layout(int x, int y, int w, int h);
void sensors_sample(void);
void sensors_refresh(void);
int sensors_cpu_temp(void);         /* the processor's package temperature (m°C; INT32_MIN: none) */

/* ---- shared (main.c) ---- */
extern UiWindow *win;
extern Widget *tabs;
enum { TAB_APPS, TAB_PROCS, TAB_PERF, TAB_SENSORS };
void status_update(void);
void new_task(void);
void launch(char *const argv[]);    /* (not waited for) */
void size_text(char *out, size_t n, double bytes);    /* "1.4 GB" */
void rate_text(char *out, size_t n, double bps);      /* "12.5 Mbps" (bits) */
void graph_draw(Surface *s, int x, int y, int w, int h, const Hist *a, const Hist *b, float top, int grid_tick);
extern unsigned graph_tick;         /* (the grid scrolls with the samples) */
void kill_ask(const pid_t *pids, int n, const char *tree);   /* End Process (tree: its name), asked first */
int minimize_on_use(void);          /* Options > Minimize On Use: Switch To hides Task Manager */
void settings_save(void);           /* (the window's settings, now: a column sorted by, say) */
Widget *apps_list(void);            /* (the lists, for their sorting kept between runs) */
Widget *procs_list(void);

#endif
