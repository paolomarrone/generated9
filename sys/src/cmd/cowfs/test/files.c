#include <u.h>
#include <libc.h>

static void
check(int ok, char *what)
{
	if(!ok)
		sysfatal("%s: %r", what);
}

static void
contents(int fd, char *s, int len)
{
	char buf[32];
	long n;

	n = pread(fd, buf, sizeof buf, 0);
	check(n >= 0, "read contents");
	if(n != len || memcmp(buf, s, len) != 0)
		sysfatal("wrong contents on fd %d (read %ld bytes, expected %d)", fd, n, len);
}

static uvlong
path(int fd)
{
	Dir *d;
	uvlong p;

	d = dirfstat(fd);
	check(d != nil, "stat open file");
	p = d->qid.path;
	free(d);
	return p;
}

/* fd 3 was opened in the source before cowfs was mounted. */
static void
sourcerename(void)
{
	Dir d;
	int fd;

	fd = open("base", ORDWR);
	check(fd >= 0, "open before source rename");
	nulldir(&d);
	d.name = "away";
	check(dirfwstat(3, &d) >= 0, "rename in source");
	check(pwrite(fd, "!", 1, 0) == 1, "write after source rename");
	check(access("base", AEXIST) < 0, "old name reappeared");
	contents(fd, "!ower", 5);
	contents(3, "lower", 5);
	d.name = "base";
	check(dirfwstat(3, &d) >= 0, "restore source name");
	close(fd);
}

void
main(int argc, char **argv)
{
	int a, b, c;
	uvlong id;
	Dir d, *st;

	check(argc == 2 && chdir(argv[1]) == 0, "chdir");
	sourcerename();
	a = open("base", OREAD);
	b = open("base", ORDWR);
	check(a >= 0 && b >= 0, "open original twice");
	id = path(a);
	contents(a, "lower", 5);
	st = dirfstat(b);
	check(st != nil, "stat original");
	nulldir(&d);
	d.mode = st->mode;
	d.mtime = st->mtime;
	free(st);
	check(dirfwstat(b, &d) >= 0, "repeat original metadata");
	d.mode |= DMEXCL;
	check(dirfwstat(b, &d) < 0, "make two open fids exclusive");
	check(pwrite(3, "live!", 5, 0) == 5, "write source");
	contents(a, "live!", 5);
	check(pwrite(b, "XX", 2, 1) == 2, "copy on write");
	contents(a, "lXXe!", 5);
	contents(3, "live!", 5);
	check(path(b) == id, "qid after copy");
	nulldir(&d);
	d.name = "sub";
	d.length = 0;
	check(dirfwstat(b, &d) < 0, "rename over existing directory");
	contents(b, "lXXe!", 5);
	d.name = "other";
	d.length = 2;
	d.mtime = 100;
	check(dirfwstat(b, &d) >= 0, "rename and truncate");
	check(access("base", AEXIST) < 0, "old name still visible");
	contents(a, "lX", 2);
	nulldir(&d);
	d.mode = 0600;
	check(dirfwstat(b, &d) >= 0, "chmod private file");
	st = dirfstat(a);
	check(st != nil && st->mtime == 100, "chmod changed content time");
	free(st);
	check(pwrite(b, "!", 1, 4) == 1, "extend");
	contents(a, "lX\0\0!", 5);
	check(remove("other") == 0, "remove open file");
	c = create("other", ORDWR, 0666);
	check(c >= 0 && path(c) != id, "recreate name");
	check(pwrite(b, "old", 3, 0) == 3, "write unlinked file");
	contents(a, "old\0!", 5);
	contents(c, "", 0);
	close(c);
	close(b);
	close(a);

	check(remove("sub") < 0, "remove nonempty directory");
	nulldir(&d);
	d.name = "moved";
	check(dirwstat("sub", &d) >= 0 && access("sub", AEXIST) < 0, "rename source directory");
	a = open("moved/file", OREAD|ORCLOSE);
	contents(a, "child\n", 6);
	close(a);
	check(access("moved/file", AEXIST) < 0 && remove("moved") == 0, "remove on close");
	a = create("sub", OREAD, DMDIR|0777);
	check(a >= 0 && access("sub/file", AEXIST) < 0, "recreate source directory");
	close(a);

	a = create("lock", ORDWR, DMEXCL|DMAPPEND|0666);
	check(a >= 0 && open("lock", OREAD) < 0, "exclusive open");
	check(pwrite(a, "ab", 2, 0) == 2 && pwrite(a, "c", 1, 0) == 1, "append");
	close(a);
	a = open("lock", ORDWR|OTRUNC);
	contents(a, "abc", 3);
	close(a);
	nulldir(&d);
	d.mode = 0444;
	check(dirwstat("lock", &d) >= 0 && open("lock", OWRITE) < 0, "write permission");
	exits(nil);
}
