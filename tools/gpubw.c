// How fast the GPU of the Galaxy S7 / S7 Edge (Exynos 8890) moves data at each
// RAM speed. The speeds take turns, so heat is the same for all of them.
//   gpubw <rounds> <MHz>:<uV>:<way>[:<requests>[:<crossbar>[:<bus>]]] ...
//   gpubw 10 1539:0:0 1950:831250:1 1794:0:0:64    compared with 1794 MHz stock
// way 1: the GPU's way to the RAM runs like the bus instead of at 800 MHz.
// requests: how many the GPU may have open at each port, stock 32 (test 6 kernel).
// crossbar: 400, 468, 528 (stock) or 624 MHz. bus: 936 (stock) to 1040 MHz, a
// faster one also speeds up crossbar 468 and 624 (test 7 kernel).
// Below 1794 MHz: one of Samsung's own levels. Everything is stock at the end.
#define _GNU_SOURCE
#include <EGL/egl.h>
#include <GLES3/gl31.h>
#include <fcntl.h>
#include <signal.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define MB (1024UL * 1024)
#define BUF (64 * MB)
#define ITEMS (BUF / 64)		/* one work item moves 64 bytes */
#define MAXS 8
#define MAXR 40
#define KNOB "/sys/kernel/insomniac/"
#define GPU "/sys/devices/14ac0000.mali/"
#define GPU_MIN "/sys/kernel/gpu/gpu_min_clock"
#define RAM_MAX "/sys/class/devfreq/17000010.devfreq_mif/max_freq"

enum { READ, LINES, SPREAD, WRITE, COPY, KINDS, FILL = KINDS, CHECK, PROGS };
static const char *names[] = { "read, every byte   ", "read, 1 of 4       ", "read, all over     ",
	"write              ", "copy               " };
/* 64 byte lines of the RAM that one work item moves */
static const int lines[PROGS] = { 1, 8, 8, 1, 1, 1, 1 };
static const char *body[PROGS] = {
	[READ] = "uvec4 v=a[i]^a[i+1u]^a[i+2u]^a[i+3u]; if(v==uvec4(k)) c[0]=1u;",
	/* only 16 bytes of each line are used, but the RAM has to deliver all 64 */
	[LINES] = "uint n=i*8u; uvec4 v=a[n]^a[n+4u]^a[n+8u]^a[n+12u]^a[n+16u]^a[n+20u]^a[n+24u]^a[n+28u];"
		"if(v==uvec4(k)) c[0]=1u;",
	/* the same amount in a jumbled order, so the RAM has to open a new row nearly every time */
	[SPREAD] = "uint n=i*2u, v=k; for(uint j=0u;j<8u;j++) v^=a[(((n+j)*0x9e3779b1u+k*977u)&LAST)*4u].x;"
		"if(v==k) c[0]=1u;",
	[WRITE] = "uvec4 v=uvec4(i,k,i,k); b[i]=v; b[i+1u]=v; b[i+2u]=v; b[i+3u]=v;",
	[COPY] = "b[i]=a[i]; b[i+1u]=a[i+1u]; b[i+2u]=a[i+2u]; b[i+3u]=a[i+3u];",
	[FILL] = "for(uint n=i;n<i+4u;n++) b[n]=f(n);",
	[CHECK] = ("for(uint n=i;n<i+4u;n++){ uvec4 x=a[n]^f(n);"
		"if(x!=uvec4(0)){ atomicAdd(c[1],1u); atomicOr(c[2],x.x|x.y|x.z|x.w); } }"),
};
static GLuint prog[PROGS], uk[PROGS], src, dst, cnt;

static double now(void)
{
	struct timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t);
	return t.tv_sec + t.tv_nsec * 1e-9;
}
static const char *path(const char *p)
{
	static char b[4][256];
	static int n;
	const char *r = getenv("S7_ROOT");
	n = (n + 1) & 3;
	snprintf(b[n], 256, "%s%s", r ? r : "", p);
	return b[n];
}
static int put(const char *p, const char *text)
{
	int fd = open(path(p), O_WRONLY | O_TRUNC), ok;

	if (fd < 0)
		return -1;
	ok = write(fd, text, strlen(text)) == (ssize_t)strlen(text);
	close(fd);
	return ok ? 0 : -1;
}
static int get(const char *p, char *b, size_t size)
{
	int fd = open(path(p), O_RDONLY), r = fd < 0 ? -1 : read(fd, b, size - 1);

	if (fd >= 0)
		close(fd);
	b[r > 0 ? r : 0] = 0;
	return r;
}
static int hold(const char *p, int v)
{
	int fd = open(path(p), O_RDWR);

	return fd >= 0 && write(fd, &v, 4) == 4 ? 0 : -1;	/* open: that holds it */
}

/************************ speeds ************************/
struct speed { int mhz, uv, way, req, xbar, bus; };
static int has_req, has_xbar;
static int set(const struct speed *s)
{
	char b[32];

	if (has_req) {
		snprintf(b, sizeof(b), "%d\n", s->req ? s->req : 32);
		if (put(KNOB "gpu_requests", b))
			return -1;
	}
	if (has_xbar) {
		snprintf(b, sizeof(b), "%d\n", s->xbar ? s->xbar : 528);
		if (put(KNOB "crossbar", b))
			return -1;
	}
	if (s->mhz < 1794) {
		snprintf(b, sizeof(b), "%d000\n", s->mhz);
		return put(RAM_MAX, b);
	}
	if (put(RAM_MAX, "1794000\n"))
		return -1;
	snprintf(b, sizeof(b), "%d %d\n", s->mhz, s->uv);
	if (put(KNOB "ram", s->uv ? b : "stock\n"))
		return -1;
	snprintf(b, sizeof(b), "%d %d\n", s->bus ? s->bus : 936, s->way);
	return put(KNOB "bus", b);
}
static void finish(void)
{
	set(&(struct speed){ .mhz = 1794 });
	put(GPU_MIN, "0\n");
}
static void quit(int sig)
{
	finish();
	_exit(128 + sig);
}
static void state(char *out, size_t size)
{
	char b[768], *p, *q, req[40];
	int n[3];

	get(KNOB "gpu_requests", req, sizeof(req));
	get(KNOB "ram", b, sizeof(b));
	p = strstr(b, "now: ");
	q = p ? strstr(p + 5, "\nbus: ") : 0;
	snprintf(out, size, "%.*s, bus %.*s", p ? (int)strcspn(p + 5, "\n") : 1, p ? p + 5 : "?",
		 q ? (int)strcspn(q + 6, "\n") : 1, q ? q + 6 : "?");
	p = strstr(b, "crossbar: ");
	p = p ? strstr(p, "now: ") : 0;
	if (p)
		snprintf(out + strlen(out), size - strlen(out), "\n    crossbar: %.*s", (int)strcspn(p + 5, "\n"), p + 5);
	/* what the hardware holds at both ports */
	if (sscanf(req, "%d %d %d", &n[0], &n[1], &n[2]) == 3)
		snprintf(out + strlen(out), size - strlen(out), "\n    GPU's open requests: %d and %d", n[1], n[2]);
}

/************************ GPU ************************/
static int fail(const char *what, int code)
{
	printf("  GPU: %s (%x)\n", what, code);
	return 1;
}
static int gl_start(void)
{
	static const EGLint ca[] = { EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_RENDERABLE_TYPE, 0x40, EGL_NONE };
	static const EGLint pa[] = { EGL_WIDTH, 16, EGL_HEIGHT, 16, EGL_NONE };
	static const EGLint xa[] = { 0x3098, 3, 0x30FB, 1, EGL_NONE };
	static const char *head =
		"#version 310 es\nprecision highp float; precision highp int;\n"
		"layout(local_size_x=128) in; uniform uint k;\n"
		"layout(std430,binding=0) %s buffer A{uvec4 a[];};\n"
		"layout(std430,binding=1) %s buffer B{uvec4 b[];};\n"
		"layout(std430,binding=2) buffer C{uint c[];};\n"
		"#define LAST %uu\n"
		"uvec4 f(uint n){ uvec4 x=uvec4(n)*uvec4(0x9e3779b1u,0x85ebca77u,0xc2b2ae3du,0x27d4eb2fu); return x^(x>>15); }\n"
		"void main(){ uint i=gl_GlobalInvocationID.x*4u; %s }\n";
	EGLDisplay d = eglGetDisplay(EGL_DEFAULT_DISPLAY);
	EGLConfig c;
	EGLContext x;
	EGLSurface s;
	EGLint n = 0;
	GLuint *bufs[] = { &src, &dst, &cnt };
	char text[2400], log[200];

	if (d == EGL_NO_DISPLAY || !eglInitialize(d, 0, 0))
		return fail("no display", eglGetError());
	eglBindAPI(EGL_OPENGL_ES_API);
	if (!eglChooseConfig(d, ca, &c, 1, &n) || n < 1)
		return fail("no configuration", eglGetError());
	s = eglCreatePbufferSurface(d, c, pa);
	x = eglCreateContext(d, c, EGL_NO_CONTEXT, xa);
	if (x == EGL_NO_CONTEXT || !eglMakeCurrent(d, s, s, x))
		return fail("no OpenGL ES 3.1", eglGetError());
	for (int i = 0; i < PROGS; i++) {
		GLuint sh = glCreateShader(GL_COMPUTE_SHADER);
		const char *t = text;
		GLint ok;

		snprintf(text, sizeof(text), head, "readonly", "writeonly", (unsigned int)ITEMS - 1, body[i]);
		glShaderSource(sh, 1, &t, 0);
		glCompileShader(sh);
		prog[i] = glCreateProgram();
		glAttachShader(prog[i], sh);
		glLinkProgram(prog[i]);
		glGetProgramiv(prog[i], GL_LINK_STATUS, &ok);
		if (!ok) {
			glGetShaderInfoLog(sh, sizeof(log), 0, log);
			return printf("  %s\n", log), fail("program", i);
		}
		uk[i] = glGetUniformLocation(prog[i], "k");
	}
	for (int i = 0; i < 3; i++) {
		glGenBuffers(1, bufs[i]);
		glBindBuffer(GL_SHADER_STORAGE_BUFFER, *bufs[i]);
		glBufferData(GL_SHADER_STORAGE_BUFFER, i < 2 ? BUF : 16, 0, GL_DYNAMIC_COPY);
	}
	n = glGetError();
	return n ? fail("no memory", n) : 0;
}
static int seen_clock;
/* runs one program over the whole buffer n times, returns seconds, < 0: hung */
static double work(int k, int n, GLuint a, GLuint b)
{
	static unsigned int seed;
	char t[32];
	GLsync f;
	GLenum r = GL_TIMEOUT_EXPIRED;
	double t0;

	glFinish();
	glUseProgram(prog[k]);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 0, a);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 1, b);
	glBindBufferBase(GL_SHADER_STORAGE_BUFFER, 2, cnt);
	t0 = now();
	for (int i = 0; i < n; i++) {
		glUniform1ui(uk[k], ++seed);
		glDispatchCompute(ITEMS / 128 / lines[k], 1, 1);
		glMemoryBarrier(GL_SHADER_STORAGE_BARRIER_BIT);
	}
	f = glFenceSync(GL_SYNC_GPU_COMMANDS_COMPLETE, 0);
	glFlush();
	if (n > 4 && get(GPU "clock", t, sizeof(t)) > 0)
		seen_clock = atoi(t) ? atoi(t) : seen_clock;	/* 0: it was asleep */
	for (int i = 0; i < 100 && r == GL_TIMEOUT_EXPIRED; i++)
		r = glClientWaitSync(f, GL_SYNC_FLUSH_COMMANDS_BIT, 100000000);
	glDeleteSync(f);
	if (r != GL_ALREADY_SIGNALED && r != GL_CONDITION_SATISFIED)
		return -1;
	return now() - t0;
}
static int loops[KINDS];
static double speed(int k)
{
	double t = work(k, loops[k], src, dst);

	return t <= 0 ? -1 : (double)BUF * loops[k] * (k == COPY ? 2 : 1) / t / 1e9;
}
/* number of wrong 16 byte pieces, -1: hung */
static long wrong(GLuint what, uint32_t *bits)
{
	static const uint32_t zero[4];
	uint32_t *p, r = 0;

	glBindBuffer(GL_SHADER_STORAGE_BUFFER, cnt);
	glBufferSubData(GL_SHADER_STORAGE_BUFFER, 0, 16, zero);
	if (work(CHECK, 1, what, dst == what ? src : dst) < 0)
		return -1;
	glMemoryBarrier(GL_BUFFER_UPDATE_BARRIER_BIT);
	glBindBuffer(GL_SHADER_STORAGE_BUFFER, cnt);
	p = glMapBufferRange(GL_SHADER_STORAGE_BUFFER, 0, 16, GL_MAP_READ_BIT);
	if (!p)
		return -1;
	r = p[1];
	*bits |= p[2];
	glUnmapBuffer(GL_SHADER_STORAGE_BUFFER);
	return r;
}

static int cmp(const void *a, const void *b)
{
	double x = *(const double *)a, y = *(const double *)b;
	return x < y ? -1 : x > y;
}
static double at(const double *v, int n, double q)
{
	double s[MAXR], x = q * (n - 1);
	int i = x;
	memcpy(s, v, n * sizeof(*s));
	qsort(s, n, sizeof(*s), cmp);
	return i + 1 < n ? s[i] + (x - i) * (s[i + 1] - s[i]) : s[i];
}

int main(int argc, char **argv)
{
	static double v[MAXS][KINDS][MAXR], d[MAXR];
	static struct speed want[MAXS] = { { .mhz = 1794 } };
	static char seen[MAXS][400];
	static long bad[MAXS];
	static uint32_t bits[MAXS];
	static int lo[MAXS], hi[MAXS];
	int rounds = argc > 1 ? atoi(argv[1]) : 0, ns = 1;
	char max[32];

	setvbuf(stdout, 0, _IOLBF, 0);
	if (argc < 3 || argc - 1 > MAXS || rounds < 4 || rounds > MAXR)
		return puts("gpubw <rounds, 4 to 40> <MHz>:<uV>:<way 0|1>[:<requests>[:<crossbar>[:<bus>]]] [up to 7]"), 1;
	for (int i = 2; i < argc; i++, ns++)
		if (sscanf(argv[i], "%d:%d:%d:%d:%d:%d", &want[ns].mhz, &want[ns].uv, &want[ns].way,
			   &want[ns].req, &want[ns].xbar, &want[ns].bus) < 3)
			return printf("not a speed: %s\n", argv[i]), 1;
	has_req = access(path(KNOB "gpu_requests"), W_OK) == 0;
	has_xbar = access(path(KNOB "crossbar"), W_OK) == 0;
	for (int i = 1; i < ns; i++) {
		if (want[i].req && !has_req)
			return puts("The open requests need the Insomniac test 6 kernel."), 1;
		if (want[i].xbar && !has_xbar)
			return puts("The crossbar needs the Insomniac test 7 kernel."), 1;
	}

	if (hold("/dev/bus_throughput", 1794000) || set(&want[0]))
		return puts("This needs root and the Insomniac test 5 kernel."), 1;
	atexit(finish);
	signal(SIGINT, quit);
	signal(SIGTERM, quit);
	signal(SIGHUP, quit);
	signal(SIGPIPE, quit);
	hold("/dev/cluster0_freq_min", 1274000);
	hold("/dev/device_throughput", 690000);
	/* the GPU stays at the speed that is chosen in the app */
	if (get(GPU "max_clock", max, sizeof(max)) > 0)
		put(GPU_MIN, max);
	if (gl_start())
		return 1;

	/* as many runs as fit in a quarter of a second */
	work(FILL, 1, dst, src);
	for (int k = 0; k < KINDS; k++) {
		double t;

		work(k, 2, src, dst);
		t = work(k, 4, src, dst);
		if (t <= 0)
			return fail("no answer", k);
		loops[k] = t < 0.005 ? 200 : 0.25 / (t / 4) + 1;
	}
	for (int i = 0; i < ns; i++)
		lo[i] = 99999;
	for (int r = 0; r < rounds; r++)
		for (int j = 0; j < ns; j++) {
			int s = (r + j) % ns;		/* takes turns at going first */
			long w1, w2;

			if (set(&want[s]))
				return puts("  the kernel refused it"), 1;
			usleep(50000);
			work(FILL, 1, dst, src);
			for (int k = 0; k < KINDS; k++) {
				v[s][k][r] = speed(k);
				if (v[s][k][r] < 0)
					return state(seen[s], sizeof(seen[s])),
						printf("  %s\n", seen[s]), fail("no answer", k);
				lo[s] = seen_clock < lo[s] ? seen_clock : lo[s];
				hi[s] = seen_clock > hi[s] ? seen_clock : hi[s];
			}
			w1 = wrong(src, &bits[s]);
			w2 = wrong(dst, &bits[s]);
			if (w1 < 0 || w2 < 0)
				return fail("no answer", CHECK);
			bad[s] += w1 + w2;
			state(seen[s], sizeof(seen[s]));
		}

	for (int s = 0; s < ns; s++) {
		printf("  RAM %d, %s\n    GPU at %d to %d MHz, wrong data: %ld", want[s].mhz, seen[s], lo[s], hi[s], bad[s]);
		if (bad[s])
			printf(" (bits %08x)", bits[s]);
		puts("");
		for (int k = 0; k < KINDS; k++) {
			printf("    %s %6.2f GB/s", names[k], at(v[s][k], rounds, .5));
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
