// Compares two RAM speeds of the Galaxy S7 / S7 Edge (Exynos 8890).
//   ramcmp <MHz> <uV> [rounds]
//   ramcmp 1539 0 [rounds]     against one of Samsung's own slower levels
// Switches between stock and the given speed in every round, with the same
// memory pages and with all other clocks held, and prints the median change.
// A single run of ramcheck is not fit for that: from run to run its memory
// lies elsewhere in the RAM and the small cores run at other speeds.
#define _GNU_SOURCE
#include <fcntl.h>
#include <pthread.h>
#include <sched.h>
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
#define NT 8
#define MAXR 40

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
static int bus;						/* asks for a level */
static int ram(const char *text)
{
	int level = 1794000, fd;

	if (strncmp(text, "level ", 6) == 0) {
		level = atoi(text + 6) * 1000;
		return write(bus, &level, 4) == 4 ? 0 : -1;
	}
	if (write(bus, &level, 4) != 4)
		return -1;
	fd = open(path("/sys/kernel/insomniac/ram"), O_WRONLY);
	int ok = fd >= 0 && write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	if (fd >= 0)
		close(fd);
	return ok ? 0 : -1;
}
static void state(char *out, size_t size)
{
	char b[512], *p;
	int fd = open(path("/sys/kernel/insomniac/ram"), O_RDONLY);
	int r = fd < 0 ? 0 : read(fd, b, sizeof(b) - 1);

	if (fd >= 0)
		close(fd);
	b[r > 0 ? r : 0] = 0;
	p = strstr(b, "now: ");
	snprintf(out, size, "%s", p ? p + 5 : "?");
	out[strcspn(out, "\n")] = 0;
}

int main(int argc, char **argv)
{
	static double v[2][KINDS][MAXR], d[MAXR];
	char want[2][64] = { "stock\n" }, seen[2][160];
	int rounds = argc > 3 ? atoi(argv[3]) : 12;
	uint32_t n = CHN / 64, *perm;

	if (argc < 3 || rounds < 4 || rounds > MAXR)
		return puts("ramcmp <MHz> <uV> [rounds, 4 to 40]"), 1;
	if (atoi(argv[1]) < 1794)
		snprintf(want[1], sizeof(want[1]), "level %s\n", argv[1]);
	else
		snprintf(want[1], sizeof(want[1]), "%s %s\n", argv[1], argv[2]);

	hold("/dev/cpu_online_min", 8);
	hold("/dev/cluster1_freq_max", 1872000);
	hold("/dev/cluster1_freq_min", 1872000);
	hold("/dev/cluster0_freq_max", 1274000);
	hold("/dev/cluster0_freq_min", 1274000);
	hold("/dev/device_throughput", 690000);
	bus = open(path("/dev/bus_throughput"), O_RDWR);
	if (bus < 0 || ram("stock\n"))
		return puts("This needs root and the Insomniac kernel."), 1;
	sleep(2);
	for (int i = 0; i < NT; i++)
		if (pin(i) == 0)
			cpus[ncpu++] = i;
	printf("  %d cores:", ncpu);
	for (int i = 0; i < ncpu; i++)
		printf(" %d", cpus[i]);
	puts("");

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
		for (int k = 0; k < 2; k++) {
			int s = (r + k) & 1;		/* takes turns at going first */

			if (ram(want[s]))
				return ram("stock\n"), puts("The kernel refused it"), 1;
			usleep(60000);
			v[s][READ][r] = bandwidth(READ, 0.25);
			v[s][WRITE][r] = bandwidth(WRITE, 0.25);
			v[s][COPY][r] = bandwidth(COPY, 0.25);
			v[s][DELAY][r] = latency(0.15);
			state(seen[s], sizeof(seen[s]));
		}
	ram("stock\n");

	printf("  stock: %s\n  new:   %s\n", seen[0], seen[1]);
	for (int k = 0; k < KINDS; k++) {
		for (int r = 0; r < rounds; r++)
			d[r] = (v[1][k][r] / v[0][k][r] - 1) * 100;
		printf("  %s %7.2f -> %7.2f %s  %+.1f %% (half of the rounds: %+.1f to %+.1f %%)\n",
			names[k], at(v[0][k], rounds, .5), at(v[1][k], rounds, .5), units[k],
			at(d, rounds, .5), at(d, rounds, .25), at(d, rounds, .75));
	}
	return 0;
}
