/* Included by unit.c. A pipe stands in for the server. */
#include <fcall.h>

static uchar*
request9p(VIODev *v, int fd, Fcall *f)
{
	uchar msg[64], req[64], *b;
	int n;

	n = convS2M(f,msg,sizeof msg);
	assert(n > 0);
	b = viosubmit(v,0,msg,n,64);
	assert(read9pmsg(fd,req,sizeof req) == n);
	if(f->type == Tversion)
		PUT32(msg,7,65536);
	assert(memcmp(req,msg,n) == 0);
	return b;
}

static void
reply9p(int fd, Fcall *f)
{
	uchar msg[64];
	int n;

	n = convS2M(f,msg,sizeof msg);
	assert(n > 0 && write(fd,msg,n) == n);
}

static void
share(void)
{
	extern PCIDev *pcidevs;
	VIODev *v;
	VIOQueue *q;
	Region *reg;
	uchar msg[64], *a, *b, *c;
	char arg[64];
	int fd[2], n, srv;
	Fcall f;

	n = mkvio9p("bad") < 0 && mkvio9p(",bad") < 0 && mkvio9p("bad,") < 0;
	assert(n);
	assert(pipe(fd) == 0);
	snprint(arg,sizeof arg,"src,#d/%d",fd[0]);
	assert(mkvio9p(arg) == 0);
	close(fd[0]);
	srv = fd[1];
	v = pcidevs->bar[0].aux;
	v->pci->irqno = 255;
	q = v->qu;
	assert(v->pci->viddid == 0x10491af4 && vioreg(v,1,4,0,4) == 1);
	assert(vioreg(v,1,128,0,2) == 3 && vioreg(v,1,130,0,4) == 0x637273);
	reg = mkregion(0x80030000,0x80031000,REGRWX);
	reg->v = emalloc(BY2PG);
	reg->ve = (uchar*)reg->v+BY2PG;
	viosetup(v,reg);

	alarm(10000);
	memset(&f,0,sizeof f);
	f.type = Tversion;
	f.tag = NOTAG;
	f.version = VERSION9P;
	f.msize = 1024*1024;
	a = request9p(v,srv,&f);
	f.type = Rversion;
	f.msize = 65536;
	reply9p(srv,&f);
	viowait(q,1);
	assert(a[4] == Rversion && GET32(a,7) == f.msize);

	/* Complete the second request first. */
	f.type = Tclunk;
	f.tag = 5;
	f.fid = 7;
	a = request9p(v,srv,&f);
	f.tag = 6;
	b = request9p(v,srv,&f);
	f.type = Rerror;
	f.ename = "file does not exist: './missing'";
	reply9p(srv,&f);
	viowait(q,2);
	assert(a[0] == 0xff && convM2S(b,GET32(b,0),&f) != 0);
	assert(f.type == Rerror && f.tag == 6);
	n = strcmp(f.ename,"file does not exist");
	assert(n == 0);

	/* flush(5) allows a single reply to the last of several flushes. */
	f.type = Tflush;
	f.oldtag = 5;
	f.tag = 7;
	b = request9p(v,srv,&f);
	f.tag = 8;
	c = request9p(v,srv,&f);
	f.type = Rflush;
	reply9p(srv,&f);
	viowait(q,5);
	assert(GET32(q->used,20) == 2 && GET32(q->used,24) == 0);
	assert(a[0] == 0xff && b[4] == Rflush && GET16(b,5) == 7);
	assert(c[4] == Rflush && GET16(c,5) == 8);

	/* The original reply can also beat the flush. */
	f.type = Tclunk;
	f.tag = 5;
	a = request9p(v,srv,&f);
	f.type = Tflush;
	f.tag = 7;
	f.oldtag = 5;
	b = request9p(v,srv,&f);
	f.type = Rclunk;
	f.tag = 5;
	reply9p(srv,&f);
	f.type = Rflush;
	f.tag = 7;
	reply9p(srv,&f);
	viowait(q,7);
	assert(a[4] == Rclunk && b[4] == Rflush);

	/* A malformed frame must not reach the server. */
	f.type = Tclunk;
	f.tag = 5;
	n = convS2M(&f,msg,sizeof msg);
	a = viosubmit(v,0,msg,n-1,64);
	viowait(q,8);
	assert(a[4] == Rerror);
	request9p(v,srv,&f);
	vioreg(v,0,20,0,1);
	assert(q->livebuf == 0);
	viosetup(v,reg);
	f.tag = 6;
	a = request9p(v,srv,&f);
	f.type = Rclunk;
	f.tag = 5;
	reply9p(srv,&f);	/* old reply after reset */
	f.tag = 6;
	reply9p(srv,&f);
	viowait(q,1);
	assert(a[4] == Rclunk && GET16(a,5) == 6);

	/* Reuse the retired tag, then lose the server with a live request. */
	f.type = Tclunk;
	f.tag = 5;
	a = request9p(v,srv,&f);
	close(srv);
	viowait(q,2);
	assert(a[4] == Rerror && GET16(a,5) == 5);
	vioreg(v,0,20,0,1);
	alarm(0);
	assert(q->livebuf == 0);
	print("PASS: VirtIO 9P mount tag, framing, reordered replies, flush, reset and disconnect\n");
}
