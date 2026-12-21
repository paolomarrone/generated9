#include <u.h>
#include <libc.h>

static int count = 16;
static uchar data[32768], buf[32768];

static void
usage(void)
{
	fprint(2, "usage: 9pbench [-n count] dir [size ...]\n");
	exits("usage");
}

static int
number(char *s)
{
	char *end;
	long n;

	n = strtol(s, &end, 10);
	if(n <= 0 || *end != 0)
		usage();
	return n;
}

static void
report(char *op, int size, vlong start)
{
	vlong end;

	end = uptime();
	if(start < 0 || end <= start)
		sysfatal("uptime: %r");
	print("%s %d %lld\n", op, size, (end-start)/count);
}

static void
transfer(int fd, int size)
{
	int i;
	vlong t;

	if(pread(fd, buf, size, 0) != size)
		sysfatal("warmup: %r");
	t = uptime();
	for(i = 0; i < count; i++)
		if(pread(fd, buf, size, 0) != size)
			sysfatal("pread: %r");
	report("pread", size, t);
	if(memcmp(buf, data, size) != 0)
		sysfatal("bad read");

	data[size-1] ^= 0xff;
	t = uptime();
	for(i = 0; i < count; i++)
		if(pwrite(fd, data, size, 0) != size)
			sysfatal("pwrite: %r");
	report("pwrite", size, t);
	if(pread(fd, buf, size, 0) != size || memcmp(buf, data, size) != 0)
		sysfatal("bad write");
}

void
main(int argc, char **argv)
{
	char file[64];
	int fd, tmp, f, i;
	vlong t;

	ARGBEGIN{
	case 'n':
		count = number(EARGF(usage()));
		break;
	default:
		usage();
	}ARGEND
	if(argc < 1)
		usage();
	for(i = 1; i < argc; i++)
		if(number(argv[i]) > sizeof data)
			usage();
	if(chdir(argv[0]) < 0)
		sysfatal("chdir %s: %r", argv[0]);
	snprint(file, sizeof file, "bench.%d", getpid());
	tmp = create(file, OWRITE|OEXCL|ORCLOSE, 0600);
	if(tmp < 0)
		sysfatal("create %s: %r", file);
	for(i = 0; i < sizeof data; i++)
		data[i] = i ^ (i>>8);
	if(write(tmp, data, sizeof data) != sizeof data)
		sysfatal("write: %r");

	/* Reopen after setup so the client sees the server's new qid version. */
	fd = open(file, ORDWR);
	if(fd < 0)
		sysfatal("open: %r");
	print("%s count %d iounit %d\n", argv[0], count, iounit(fd));
	t = uptime();
	for(i = 0; i < count; i++)
		if(fstat(fd, buf, sizeof buf) < 0)
			sysfatal("fstat: %r");
	report("fstat", 0, t);

	t = uptime();
	for(i = 0; i < count; i++)
		if(stat(file, buf, sizeof buf) < 0)
			sysfatal("stat: %r");
	report("stat", 0, t);

	t = uptime();
	for(i = 0; i < count; i++){
		f = open(file, OREAD);
		if(f < 0 || close(f) < 0)
			sysfatal("open/close: %r");
	}
	report("open+close", 0, t);

	t = uptime();
	for(i = 0; i < count; i++){
		f = open(file, OREAD);
		if(f < 0 || read(f, buf, 64) != 64 || close(f) < 0)
			sysfatal("open/read/close: %r");
	}
	report("open+read+close", 64, t);
	if(memcmp(buf, data, 64) != 0)
		sysfatal("bad read");

	if(argc == 1){
		transfer(fd, 64);
		transfer(fd, 4096);
		transfer(fd, 8192);
		transfer(fd, sizeof data);
	}else
		for(i = 1; i < argc; i++)
			transfer(fd, number(argv[i]));
	if(close(fd) < 0 || close(tmp) < 0)
		sysfatal("close: %r");
	exits(nil);
}
