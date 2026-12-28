// Compares RAM speeds of the Galaxy S7 / S7 Edge (Exynos 8890) with stock.
//   ramcmp <rounds> <MHz>:<uV>[:<bus MHz>[:<crossbar MHz>]] ...
//   ramcmp 12 1539:0 1872:875000     1539 and 1716 are Samsung's own levels
//   ramcmp 12 1794:0:988             stock RAM, faster bus between CPU and RAM
// Goes through all speeds in every round, with the same memory pages and with
// all other clocks held, and prints the median change against stock.
// AutoSMP switches cores off by load, so it is paused during the test.
// A single run of ramcheck is not fit for that: from run to run its memory
// lies elsewhere in the RAM and the small cores run at other speeds.
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/mman.h>
#include <time.h>
#include <unistd.h>

#define MB (1024UL * 1024)
#define SPD (24 * MB)
#define CHN (64 * MB)
#ifndef NT
#define NT 8
#endif
#define MAXR 40
#define MAXS 6
#define ASMP "/sys/module/autosmp/parameters/enabled"

enum { READ, WRITE, COPY, DELAY, KINDS };
static const char *const names[KINDS] = { "read ", "write", "copy ", "delay" };
static const char *const units[KINDS] = { "GB/s", "GB/s", "GB/s", "ns" };

static char *buf[NT];
static uint32_t *chain;
static volatile int go, stop, kind;
static int cpus[NT], ncpu;
static uint64_t done[NT];

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}
static int pin(int cpu)
{
	cpu_set_t s;
	CPU_ZERO(&s);
	CPU_SET(cpu, &s);
	return sched_setaffinity(0, sizeof(s), &s);
}
static const char *path(const char *p)
{
	static char b[256];
	const char *r = getenv("S7_ROOT");
	snprintf(b, sizeof(b), "%s%s", r ? r : "", p);
	return b;
}

static inline void rd(const char *p, size_t n)
{
	const char *e = p + n;
	__asm__ volatile(
		"1: ldp q0,q1,[%0]\n ldp q2,q3,[%0,#32]\n"
		"prfm pldl1strm,[%0,#512]\n"
		"add %0,%0,#64\n cmp %0,%1\n b.lo 1b\n"
		: "+r"(p) : "r"(e) : "v0", "v1", "v2", "v3", "cc", "memory");
}
static inline void cp(char *d, const char *p, size_t n)
{
	const char *e = p + n;
	__asm__ volatile(
		"1: ldp q0,q1,[%0]\n ldp q2,q3,[%0,#32]\n"
		"prfm pldl1strm,[%0,#512]\n"
		"stp q0,q1,[%1]\n stp q2,q3,[%1,#32]\n"
		"add %0,%0,#64\n add %1,%1,#64\n cmp %0,%2\n b.lo 1b\n"
		: "+r"(p), "+r"(d) : "r"(e) : "v0", "v1", "v2", "v3", "cc", "memory");
}
static inline void wr(char *d, size_t n)
{
	const char *e = d + n;
	__asm__ volatile(
		"1: stp q0,q1,[%0]\n stp q0,q1,[%0,#32]\n"
		"add %0,%0,#64\n cmp %0,%1\n b.lo 1b\n"
		: "+r"(d) : "r"(e) : "cc", "memory");
}
static void *worker(void *a)
{
	long id = (long)a;
	size_t half = SPD / 2;

	pin(cpus[id]);
	while (!go)
		;
	while (!stop)
		for (size_t o = 0; o < SPD && !stop; o += MB) {
			if (kind == READ)
				rd(buf[id] + o, MB);
			else if (kind == WRITE)
				wr(buf[id] + o, MB);
			else
				cp(buf[id] + (o + half) % SPD, buf[id] + o, MB);
			done[id] += MB;
		}
	return 0;
}
static double bandwidth(int k, double sec)
{
	pthread_t t[NT];
	uint64_t s = 0;
	double a, b;

	go = stop = 0;
	kind = k;
	memset(done, 0, sizeof(done));
	for (long i = 0; i < ncpu; i++)
		pthread_create(&t[i], 0, worker, (void *)i);
	usleep(30000);
	a = now();
	go = 1;
	usleep(sec * 1e6);
	stop = 1;
	b = now();
	for (int i = 0; i < ncpu; i++)
		pthread_join(t[i], 0), s += done[i];
	return s / (b - a) / 1e9;
}
static double latency(double sec)
{
	static uint32_t p;
	long n = 0;
	double a = now(), b;

	pin(cpus[ncpu - 1]);
	do {
		for (int i = 0; i < 20000; i++)
			p = chain[p * 16UL];
		n += 20000;
		b = now();
	} while (b - a < sec);
	return (b - a) / n * 1e9;
}

static int cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}
static double at(const double *v, int n, double q)	/* sorts a copy */
{
	double s[MAXR], x = q * (n - 1);
	int i = x;
	memcpy(s, v, n * sizeof(*s));
	qsort(s, n, sizeof(*s), cmp);
	return i + 1 < n ? s[i] + (x - i) * (s[i + 1] - s[i]) : s[i];
}

static int hold(const char *p, int v)
{
	int fd = open(path(p), O_RDWR);
	if (fd < 0 || write(fd, &v, 4) != 4)
		return printf("  can't hold %s\n", p), -1;
	return 0;					/* stays open: that holds it */
}
static int put(const char *p, const char *text)
{
	int fd = open(path(p), O_WRONLY), ok;

	if (fd < 0)
		return -1;
	ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	close(fd);
	return ok ? 0 : -1;
}
#define KNOB "/sys/kernel/insomniac/"
struct speed { int mhz, uv, bus, xbar; };
static int qos;						/* asks for a level */
static int set(const struct speed *s)
{
	int own = s->mhz >= 1794, level = own ? 1794000 : s->mhz * 1000;
	char b[32] = "stock\n";

	if (write(qos, &level, 4) != 4)
		return -1;
	if (!own)					/* one of Samsung's levels */
		return 0;
	if (access(path(KNOB "crossbar"), F_OK) == 0) {
		char x[16];

		snprintf(x, sizeof(x), "%d\n", s->xbar);
		if (put(KNOB "crossbar", x))
			return -1;
	} else if (s->xbar != 528) {
		return -1;
	}
	if (s->uv)
		snprintf(b, sizeof(b), "%d %d\n", s->mhz, s->uv);
	if (put(KNOB "ram", b))
		return -1;
	if (access(path(KNOB "bus"), F_OK))		/* test 1 has no bus knob */
		return s->bus == 936 ? 0 : -1;
	snprintf(b, sizeof(b), "%d 0\n", s->bus);
	return put(KNOB "bus", b);
}
static void state(char *out, size_t size)
{
	char b[768], *p, *x;
	int fd = open(path(KNOB "ram"), O_RDONLY);
	int r = fd < 0 ? 0 : read(fd, b, sizeof(b) - 1);

	if (fd >= 0)
		close(fd);
	b[r > 0 ? r : 0] = 0;
	p = strstr(b, "now: ");
	snprintf(out, size, "%s", p ? p + 5 : "?");
	out[strcspn(out, "\n")] = 0;
	x = strstr(b, "crossbar: ");
	x = x ? strstr(x, "now: ") : 0;
	p = p ? strstr(p + 5, "now: ") : 0;
	if (p) {
		size_t n = strlen(out);

		p[strcspn(p, ",\n")] = 0;
		snprintf(out + n, size - n, ", bus %s", p + 5);
		n = strlen(out);
		if (x)
			snprintf(out + n, size - n, ", crossbar %.*s", (int)strcspn(x + 5, ","), x + 5);
	}
}

static int asmp_was_on;
static void finish(void)
{
	set(&(struct speed){ 1794, 0, 936, 528 });
	if (asmp_was_on)
		put(ASMP, "1");
}
static void quit(int sig)
{
	finish();
	_exit(128 + sig);
}
static void all_cores_on(void)
{
	char b[4] = "", p[64];
	int fd = open(path(ASMP), O_RDONLY);

	if (fd >= 0) {
		asmp_was_on = read(fd, b, 1) == 1 && (b[0] == 'Y' || b[0] == '1');
		close(fd);
	}
	if (asmp_was_on)
		put(ASMP, "0");				/* switches all cores on */
	for (int i = 1; i < NT; i++) {
		snprintf(p, sizeof(p), "/sys/devices/system/cpu/cpu%d/online", i);
		put(p, "1");
	}
}
static int cores(void)					/* lists the usable ones */
{
	ncpu = 0;
	for (int i = 0; i < NT; i++)
		if (pin(i) == 0)
			cpus[ncpu++] = i;
	return ncpu;
}

int main(int argc, char **argv)
{
	static double v[MAXS][KINDS][MAXR], d[MAXR];
	static struct speed want[MAXS] = { { 1794, 0, 936, 528 } };
	static char seen[MAXS][240];
	int rounds = argc > 1 ? atoi(argv[1]) : 0, ns = 1;
	uint32_t n = CHN / 64, *perm;

	if (argc < 3 || argc - 1 > MAXS || rounds < 4 || rounds > MAXR)
		return puts("ramcmp <rounds, 4 to 40> <MHz>:<uV>[:<bus MHz>[:<crossbar MHz>]] [up to 5 speeds]"), 1;
	for (int i = 2; i < argc; i++, ns++) {
		want[ns].bus = 936;
		want[ns].xbar = 528;
		if (sscanf(argv[i], "%d:%d:%d:%d", &want[ns].mhz, &want[ns].uv, &want[ns].bus, &want[ns].xbar) < 2)
			return printf("not a speed: %s\n", argv[i]), 1;
	}

	qos = open(path("/dev/bus_throughput"), O_RDWR);
	if (qos < 0 || set(&want[0]))
		return puts("This needs root and the Insomniac kernel."), 1;
	atexit(finish);
	signal(SIGINT, quit);
	signal(SIGTERM, quit);
	signal(SIGHUP, quit);
	all_cores_on();
	hold("/dev/cluster1_freq_max", 1872000);
	hold("/dev/cluster1_freq_min", 1872000);
	hold("/dev/cluster0_freq_max", 1274000);
	hold("/dev/cluster0_freq_min", 1274000);
	hold("/dev/device_throughput", 690000);
	sleep(2);
	printf("  %d cores:", cores());
	for (int i = 0; i < ncpu; i++)
		printf(" %d", cpus[i]);
	puts("");
	if (ncpu < NT)
		return puts("  not all 8 cores are on, so I measured nothing"), 1;

	for (int i = 0; i < NT; i++) {
		buf[i] = mmap(0, SPD, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
		if (buf[i] == MAP_FAILED)
			return puts("Not enough free memory"), 1;
		memset(buf[i], i + 1, SPD);
	}
	chain = mmap(0, CHN, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	perm = malloc(n * 4UL);
	if (chain == MAP_FAILED || !perm)
		return puts("Not enough free memory"), 1;
	for (uint32_t i = 0; i < n; i++)
		perm[i] = i;
	srand(1);
	for (uint32_t i = n - 1; i > 0; i--) {
		uint32_t j = (((uint32_t)rand() << 8) ^ rand()) % i, t = perm[i];
		perm[i] = perm[j];
		perm[j] = t;
	}
	for (uint32_t i = 0; i < n; i++)
		chain[perm[i] * 16UL] = perm[(i + 1) % n];
	free(perm);

	bandwidth(READ, 0.3);				/* warm up */
	for (int r = 0; r < rounds; r++)
		for (int k = 0; k < ns; k++) {
			int s = (r + k) % ns;		/* takes turns at going first */

			if (set(&want[s]))
				return puts("The kernel refused it"), 1;
			usleep(60000);
			v[s][READ][r] = bandwidth(READ, 0.25);
			v[s][WRITE][r] = bandwidth(WRITE, 0.25);
			v[s][COPY][r] = bandwidth(COPY, 0.25);
			v[s][DELAY][r] = latency(0.15);
			state(seen[s], sizeof(seen[s]));
		}
	if (cores() < NT)
		puts("  WARNING: some cores went off during the test");

	for (int s = 0; s < ns; s++) {
		printf("  %s\n", seen[s]);
		for (int k = 0; k < KINDS; k++) {
			printf("    %s %7.2f %s", names[k], at(v[s][k], rounds, .5), units[k]);
			for (int r = 0; r < rounds; r++)
				d[r] = (v[s][k][r] / v[0][k][r] - 1) * 100;
			if (s)
				printf("  %+5.1f %%  (half of the rounds: %+.1f to %+.1f)",
					at(d, rounds, .5), at(d, rounds, .25), at(d, rounds, .75));
			puts("");
		}
	}
	return 0;
}
