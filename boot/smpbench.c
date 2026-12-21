#include <u.h>
#include <libc.h>
#include <tos.h>

enum {
	Maxcpu = 128,
	Page = 4096,
	Chunk = 256,
	Cpu = 0, Null, Heap, Pages, Local, Shared, Meet, Loop, Pipe,
	Read0, Read1, Own, Time, Wake,
};

static struct {
	char *name;
	int n;
} test[] = {
	[Cpu]	"cpu",		40000000,
	[Null]	"null",		200000,
	[Heap]	"malloc",	300000,
	[Pages]	"pages",	16384,
	[Local]	"lock",		4000000,
	[Shared]	"shared",	150000,
	[Meet]	"rendez",	16000,
	[Loop]	"loop",		16000,
	[Pipe]	"pipe",		4000,
	[Read0]	"pread0",	3000,
	[Read1]	"pread1",	3000,
	[Own]	"private",	3000,
	[Time]	"uptime",	3000,
	[Wake]	"wake",		128,
};

static struct {
	long ready, go;
	uvlong start, begin[Maxcpu], end[Maxcpu];
	Lock lk;
	long count;
} *s;

static int wire = 1;

typedef struct Stats Stats;
struct Stats {
	ulong cs, faults;
};

static int
stats(Stats *st)
{
	static char buf[Maxcpu*128];
	char *line[Maxcpu], *f[10];
	int i, n, fd;

	fd = open("/dev/sysstat", OREAD);
	if(fd < 0 || (n = read(fd, buf, sizeof buf-1)) <= 0)
		sysfatal("sysstat: %r");
	close(fd);
	buf[n] = 0;
	n = getfields(buf, line, Maxcpu, 1, "\n");
	st->cs = st->faults = 0;
	for(i = 0; i < n; i++){
		if(tokenize(line[i], f, nelem(f)) != nelem(f))
			sysfatal("bad sysstat");
		st->cs += strtoul(f[1], nil, 10);
		st->faults += strtoul(f[4], nil, 10);
	}
	return n;
}

static void
collect(void)
{
	Waitmsg *w;

	w = wait();
	if(w == nil)
		sysfatal("wait: %r");
	if(w->msg[0])
		sysfatal("worker %d: %s", w->pid, w->msg);
	free(w);
}

static void
gate(long *sem, ulong ms)
{
	switch(tsemacquire(sem, ms)){
	case -1:
		sysfatal("gate: %r");
	case 0:
		sysfatal("worker startup timed out");
	}
}

static void
wirecpu(int cpu)
{
	char path[64];
	int fd;

	snprint(path, sizeof path, "/proc/%d/ctl", getpid());
	fd = open(path, OWRITE);
	if(fd < 0 || fprint(fd, "wired %d", cpu) < 0)
		sysfatal("wire: %r");
	close(fd);
}

static void
meet(int n)
{
	while(n-- > 0)
		if(rendezvous(nil, nil) != nil)
			sysfatal("rendezvous: %r");
}

static void
relay(int what, int n, int *p)
{
	int i;
	uchar b;

	if(what == Meet)
		meet(n);
	else{
		close(p[0]);
		for(i = 0; i < n; i++)
			if(read(p[1], &b, 1) != 1 || write(p[1], &b, 1) != 1)
				sysfatal("relay: %r");
	}
	exits(nil);
}

static void
transfer(int w, int r, uchar b, int n)
{
	uchar c;

	while(n-- > 0){
		if(write(w, &b, 1) != 1 || read(r, &c, 1) != 1)
			sysfatal("pipe transfer: %r");
		if(c != b)
			sysfatal("pipe data mismatch");
	}
}

static void
heap(int n)
{
	void *p;

	while(n-- > 0){
		p = malloc(64);
		if(p == nil)
			sysfatal("malloc: %r");
		free(p);
	}
}

static void
worker(int what, int cpu, int fd)
{
	int p[2], n, i, j, pid, wake;
	uvlong start;
	uchar *mem, b;
	ulong x;
	Lock lk;

	mem = nil;
	n = test[what].n;
	wake = what == Wake;
	if(wake)
		what = Pipe;
	if(wire)
		wirecpu(cpu);
	if(what == Null && (fd = open("/dev/null", OWRITE)) < 0)
		sysfatal("null: %r");
	if(what == Own && (fd = open("/dev/zero", OREAD)) < 0)
		sysfatal("zero: %r");
	if(what == Time && uptime() < 0)
		sysfatal("uptime: %r");
	if(what == Heap)
		heap(1);	/* fault in the private heap before timing */
	if(what == Pages){
		mem = segattach(0, "memory", nil, Chunk*Page);
		if(mem == (void*)-1)
			sysfatal("memory: %r");
	}
	if((what == Loop || what == Pipe) && pipe(p) < 0)
		sysfatal("pipe: %r");
	if(what == Meet || what == Pipe){
		pid = rfork(RFPROC|RFFDG);
		if(pid < 0)
			sysfatal("rfork: %r");
		if(what == Meet)
			alarm(30000);	/* rendezvous cannot detect a dead peer */
		if(pid == 0){
			if(wake && wire)
				wirecpu(1);
			relay(what, n+wake, p);	/* wake has one untimed round trip */
		}
		if(what == Pipe)
			close(p[1]);
	}

	memset(&lk, 0, sizeof lk);
	x = 1;
	b = cpu;
	if(wake)
		transfer(p[0], p[0], b, 1);
	if(semrelease(&s->ready, 1) < 0)
		sysfatal("ready: %r");
	gate(&s->go, 10000);
	do
		cycles(&start);
	while(start < s->start);
	s->begin[cpu] = start;
	switch(what){
	case Cpu:
		for(i = 0; i < n; i++)
			x = x*1664525 + 1013904223;
		break;
	case Null:
		for(i = 0; i < n; i++)
			if(write(fd, &b, 1) != 1)
				sysfatal("null write: %r");
		break;
	case Time:
		for(i = 0; i < n; i++)
			if(uptime() < 0)
				sysfatal("uptime: %r");
		break;
	case Own:
	case Read0:
	case Read1:
		for(i = 0; i < n; i++)
			if(pread(fd, &b, 1, what == Read1) != 1 || b != 0)
				sysfatal("zero: %r");
		break;
	case Heap:
		heap(n);
		break;
	case Pages:
		for(i = 0; i < n; i += Chunk){
			for(j = 0; j < Chunk; j++)
				mem[j*Page] = b;
			if(segfree(mem, Chunk*Page) < 0)
				sysfatal("segfree: %r");
		}
		break;
	case Local:
		for(i = 0; i < n; i++){
			lock(&lk);
			x++;
			unlock(&lk);
		}
		break;
	case Shared:
		for(i = 0; i < n; i++){
			lock(&s->lk);
			s->count++;
			unlock(&s->lk);
		}
		break;
	case Meet:
		meet(n);
		break;
	case Loop:
	case Pipe:
		transfer(p[0], what == Pipe ? p[0] : p[1], b, n);
		break;
	}
	cycles(&s->end[cpu]);
	if(what == Local && x != n+1)
		sysfatal("private lock count");
	if(what == Cpu && x != 1276045825UL)	/* 40000000 steps from 1 */
		sysfatal("cpu result %lud", x);
	if(what == Meet || what == Pipe)
		collect();
	exits(nil);
}

static void
run(int t, int n)
{
	Stats a, b;
	uvlong end, late;
	int fd, i;

	if(t == Wake){
		if(wire && n < 2)
			sysfatal("wake needs two CPUs");
		n = 1;
	}
	fd = -1;
	if((t == Read0 || t == Read1) && (fd = open("/dev/zero", OREAD)) < 0)
		sysfatal("zero: %r");
	if(t == Time && uptime() < 0)	/* share libc's open /dev/bintime */
		sysfatal("uptime: %r");
	memset(s, 0, sizeof *s);
	for(i = 0; i < n; i++){
		switch(rfork(RFPROC|RFFDG|RFREND)){
		case -1:
			sysfatal("rfork: %r");
		case 0:
			worker(t, i, fd);
		}
	}
	if(fd >= 0)
		close(fd);
	for(i = 0; i < n; i++)
		gate(&s->ready, 5000);
	stats(&a);
	/* Allow 20 ms for dispatch. A shared clock fd serializes reads. */
	cycles(&s->start);
	s->start += _tos->cyclefreq/50;
	if(semrelease(&s->go, n) < 0)
		sysfatal("start: %r");
	for(i = 0; i < n; i++)
		collect();
	stats(&b);
	end = late = s->start;
	for(i = 0; i < n; i++){
		if(s->end[i] <= s->begin[i])
			sysfatal("clock");
		if(s->begin[i] > late)
			late = s->begin[i];
		if(s->end[i] > end)
			end = s->end[i];
	}
	if(t == Shared && s->count != n*test[t].n)
		sysfatal("lock count");
	print("%s %d %d %lld %lld %lud %lud\n", test[t].name, n,
		test[t].n, (vlong)((end-s->start)*1e9/_tos->cyclefreq),
		(vlong)((late-s->start)*1e9/_tos->cyclefreq), b.cs-a.cs, b.faults-a.faults);
}

void
main(int argc, char **argv)
{
	Stats st;
	int i, t, ncpu;

	ARGBEGIN{
	case 'u':
		wire = 0;
		break;
	default:
		sysfatal("usage: smpbench [-u] [test ...]");
	}ARGEND
	ncpu = stats(&st);
	if(_tos->cyclefreq == 0)
		sysfatal("no cycle clock");
	if(ncpu < 1)
		sysfatal("no CPUs");
	s = segattach(0, "shared", nil, sizeof *s);
	if(s == (void*)-1)
		sysfatal("segattach: %r");
	if(argc == 0)
		for(t = 0; t < Read0; t++)
			run(t, ncpu);
	for(i = 0; i < argc; i++){
		for(t = 0; t < nelem(test); t++)
			if(strcmp(argv[i], test[t].name) == 0)
				break;
		if(t == nelem(test))
			sysfatal("unknown test %s", argv[i]);
		run(t, ncpu);
	}
	exits(nil);
}
